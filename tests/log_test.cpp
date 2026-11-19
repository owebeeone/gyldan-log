#include <gyldan_log.h>
#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <latch>
#include <mutex>
#include <sstream>
#include <vector>

namespace gl = gyldan::log;

namespace {
class ChannelProbe final : public gl::Destination {
    std::string_view allowed_category_;

  public:
    mutable std::string observed;
    mutable std::vector<gl::RenderedField> observed_fields;
    mutable unsigned capture_failures = 0;

    explicit ChannelProbe(std::string_view allowed_category = {})
        : allowed_category_(allowed_category) {}

    bool enabled(std::string_view category, gl::Level) const noexcept override {
        return allowed_category_.empty() || category == allowed_category_;
    }

    void submit(std::string_view category, gl::Level, std::source_location, std::string_view event,
                gl::RecordBuilder fields) const override {
        fields.validate();
        observed_fields.clear();
        fields.append_to(observed_fields);
        observed = std::string(category) + ":" + std::string(event);
        if (!observed_fields.empty()) {
            observed += ":" + observed_fields.front().value;
        }
    }

    void capture_failed(std::exception_ptr, std::source_location) const noexcept override {
        ++capture_failures;
    }
};

struct DescribeOwner {
    std::weak_ptr<const unsigned> owner;
    const char *key;

    DescribeOwner(std::weak_ptr<const unsigned> state, const char *field)
        : owner(std::move(state)), key(field) {}

    DescribeOwner(DescribeOwner &&) = default;
    DescribeOwner &operator=(DescribeOwner &&) = default;

    void operator()(gl::RecordBuilder &fields) const {
        const auto retained = owner.lock();
        ASSERT_TRUE(retained);
        fields.add(key, *retained);
    }
};

class CustomLogger : public gl::Channel {
  public:
    unsigned submissions = 0;
    unsigned failures = 0;

    CustomLogger() = default;
    CustomLogger(const CustomLogger &) = delete;
    CustomLogger &operator=(const CustomLogger &) = delete;

    bool enabled(gl::Level) noexcept {
        return true;
    }

    void submit(gl::Level, std::source_location, std::string_view) {
        ++submissions;
    }

    void capture_failed(std::exception_ptr, std::source_location) noexcept {
        ++failures;
    }
};
} // namespace

TEST(Channel, RetainedCategoriesObserveConnectionAndDisconnectionLazily) {
    auto root = gl::Channel::create();
    auto retained = root.category("files");
    unsigned evaluated = 0;
    GYLDAN_LOG_ERROR(retained, "off", "value", ++evaluated);
    EXPECT_EQ(evaluated, 0u);
    auto destination = std::make_shared<ChannelProbe>();
    root.connect(destination);
    GYLDAN_LOG_ERROR(retained, "on", "value", ++evaluated);
    EXPECT_EQ(destination->observed, "files:on:1");
    root.connect({});
    GYLDAN_LOG_ERROR(retained, "off", "value", ++evaluated);
    EXPECT_EQ(evaluated, 1u);
}

TEST(Channel, DescriptionIsCalledOnlyByEnabledProducerAndStaysOutsideRouteLock) {
    auto root = gl::Channel::create();
    auto destination = std::make_shared<ChannelProbe>();
    unsigned described = 0;
    const auto producer = std::this_thread::get_id();
    auto logger = root.category("mapped").described([&](gl::RecordBuilder &fields) {
        EXPECT_EQ(std::this_thread::get_id(), producer);
        ++described;
        root.connect({}); // Re-entry proves the route mutex is no longer held.
        fields.add("handle", "owned-id");
    });
    GYLDAN_LOG_ERROR(logger, "disabled");
    EXPECT_EQ(described, 0u);
    root.connect(destination);
    GYLDAN_LOG_ERROR(logger, "enabled");
    EXPECT_EQ(described, 1u);
    EXPECT_EQ(destination->observed, "mapped:enabled:owned-id");
    EXPECT_FALSE(logger.enabled(gl::Level::error));
}

TEST(Channel, RebindingDuringEventRetainsOriginalCategoryAndDescription) {
    auto original = std::make_shared<ChannelProbe>("mapped");
    auto replacement = std::make_shared<ChannelProbe>("files");
    auto logger = gl::Channel::create().category("mapped").described(
        [](gl::RecordBuilder &fields) { fields.add("handle", "old"); });
    auto other = gl::Channel::create().category("files").described(
        [](gl::RecordBuilder &fields) { fields.add("handle", "new"); });
    logger.connect(original);
    other.connect(replacement);
    auto rebind = [&]() -> std::string_view {
        logger = other;
        return "first";
    };

    GYLDAN_LOG_ERROR(logger, rebind());
    EXPECT_EQ(original->observed, "mapped:first:old");
    EXPECT_TRUE(replacement->observed.empty());

    GYLDAN_LOG_ERROR(logger, "second");
    EXPECT_EQ(replacement->observed, "files:second:new");
}

TEST(Channel, DescriptionFailureStaysWithOriginallySelectedDestination) {
    for (const bool reconnect : {false, true}) {
        SCOPED_TRACE(reconnect);
        auto root = gl::Channel::create();
        auto original = std::make_shared<ChannelProbe>();
        auto replacement = std::make_shared<ChannelProbe>();
        root.connect(original);
        auto logger = root.described([&](gl::RecordBuilder &fields) {
            fields.add("partial", 1);
            root.connect(reconnect ? replacement : nullptr);
            throw std::runtime_error("description failed");
        });

        GYLDAN_LOG_ERROR(logger, "description.failed");

        EXPECT_EQ(original->capture_failures, 1u);
        EXPECT_EQ(replacement->capture_failures, 0u);
        EXPECT_TRUE(original->observed.empty());
        EXPECT_TRUE(replacement->observed.empty());
    }
}

TEST(Channel, EventAndFieldExpressionFailuresStayWithOriginallySelectedDestination) {
    for (const bool reconnect : {false, true}) {
        for (const bool event_expression : {false, true}) {
            SCOPED_TRACE(reconnect);
            SCOPED_TRACE(event_expression);
            auto root = gl::Channel::create();
            auto original = std::make_shared<ChannelProbe>();
            auto replacement = std::make_shared<ChannelProbe>();
            root.connect(original);
            auto logger = root.category("mapped");
            auto throw_after_switching = [&]() -> std::string_view {
                root.connect(reconnect ? replacement : nullptr);
                throw std::runtime_error("argument failed");
            };

            if (event_expression) {
                GYLDAN_LOG_ERROR(logger, throw_after_switching(), "value", 1);
            } else {
                GYLDAN_LOG_ERROR(logger, "failed", "value", throw_after_switching());
            }

            EXPECT_EQ(original->capture_failures, 1u);
            EXPECT_EQ(replacement->capture_failures, 0u);
            EXPECT_TRUE(original->observed.empty());
            EXPECT_TRUE(replacement->observed.empty());
        }
    }
}

TEST(Channel, ComposedContextPinsRouteBeforeEvaluatingArguments) {
    auto root = gl::Channel::create();
    auto original = std::make_shared<ChannelProbe>();
    auto replacement = std::make_shared<ChannelProbe>();
    auto owner = std::make_shared<unsigned>(42);
    root.connect(original);
    unsigned described = 0;
    auto inner = gl::with_context(root.category("mapped"), owner, [&](gl::RecordBuilder &fields) {
        ++described;
        fields.add("owner", *owner);
    });
    auto logger = gl::with_context(std::move(inner), owner,
                                   [](gl::RecordBuilder &fields) { fields.add("outer", true); });
    auto switch_route = [&]() -> unsigned {
        root.connect(replacement);
        return 7;
    };
    auto throw_after_switching = [&]() -> unsigned {
        root.connect(original);
        throw std::runtime_error("argument failed");
    };

    GYLDAN_LOG_ERROR(logger, "first", "value", switch_route());
    EXPECT_EQ(original->observed, "mapped:first:42");
    EXPECT_TRUE(replacement->observed.empty());
    GYLDAN_LOG_ERROR(logger, "failed", "value", throw_after_switching());
    EXPECT_EQ(described, 1u);
    EXPECT_EQ(original->capture_failures, 0u);
    EXPECT_EQ(replacement->capture_failures, 1u);
    EXPECT_TRUE(replacement->observed.empty());
}

TEST(Channel, RebindingComposedLoggerDuringFieldRetainsOriginalOwners) {
    auto original = std::make_shared<ChannelProbe>("mapped");
    auto replacement = std::make_shared<ChannelProbe>("files");
    std::weak_ptr<const unsigned> old_inner;
    std::weak_ptr<const unsigned> old_outer;
    auto bind = [](gl::Channel channel, unsigned value, std::weak_ptr<const unsigned> &inner_owner,
                   std::weak_ptr<const unsigned> &outer_owner) {
        auto inner = std::make_shared<const unsigned>(value);
        auto outer = std::make_shared<const unsigned>(value + 1);
        inner_owner = inner;
        outer_owner = outer;
        auto nested = gl::with_context(std::move(channel), std::move(inner),
                                       DescribeOwner{inner_owner, "inner"});
        return gl::with_context(std::move(nested), std::move(outer),
                                DescribeOwner{outer_owner, "outer"});
    };
    auto root = gl::Channel::create().category("mapped");
    auto other = gl::Channel::create().category("files");
    root.connect(original);
    other.connect(replacement);
    auto logger = bind(root, 42, old_inner, old_outer);
    std::weak_ptr<const unsigned> new_inner;
    std::weak_ptr<const unsigned> new_outer;
    auto next = bind(other, 7, new_inner, new_outer);

    auto rebind = [&] {
        logger = std::move(next);
        EXPECT_FALSE(old_inner.expired());
        EXPECT_FALSE(old_outer.expired());
        return 99;
    };
    GYLDAN_LOG_ERROR(logger, "first", "value", rebind());
    EXPECT_EQ(original->observed, "mapped:first:42");
    ASSERT_EQ(original->observed_fields.size(), 3u);
    EXPECT_EQ(original->observed_fields[1].value, "43");
    EXPECT_EQ(original->observed_fields[2].value, "99");
    EXPECT_TRUE(old_inner.expired());
    EXPECT_TRUE(old_outer.expired());
    EXPECT_TRUE(replacement->observed.empty());

    GYLDAN_LOG_ERROR(logger, "second");
    EXPECT_EQ(replacement->observed, "files:second:7");
    ASSERT_EQ(replacement->observed_fields.size(), 2u);
    EXPECT_EQ(replacement->observed_fields[1].value, "8");
}

TEST(Macros, CustomNoncopyableLoggerKeepsTheExistingInterface) {
    CustomLogger logger;
    unsigned calls = 0;
    auto select = [&]() -> CustomLogger & {
        ++calls;
        return logger;
    };
    auto fail = []() -> std::string_view { throw std::runtime_error("event failed"); };

    GYLDAN_LOG_ERROR(select(), "success");
    GYLDAN_LOG_ERROR(select(), fail());

    EXPECT_EQ(calls, 2u);
    EXPECT_EQ(logger.submissions, 1u);
    EXPECT_EQ(logger.failures, 1u);
}

struct Probe {
    int value;
    std::shared_ptr<std::atomic<int>> rendered;
};

struct CaptureThrows {
    std::shared_ptr<std::atomic<bool>> fail;
};

struct RenderThrows {
    std::shared_ptr<std::atomic<bool>> fail;
};

namespace gyldan::log {
template <> struct Capture<Probe> {
    using stored_type = Probe;

    static Probe take(const Probe &value) {
        return value;
    }

    static std::size_t bytes(const Probe &) noexcept {
        return sizeof(Probe);
    }
};

template <> struct Render<Probe> {
    static void append(std::string &out, const Probe &value) {
        value.rendered->fetch_add(1);
        Render<int>::append(out, value.value);
    }
};

template <> struct Capture<CaptureThrows> {
    using stored_type = int;

    static int take(const CaptureThrows &value) {
        if (value.fail->load()) {
            throw std::bad_alloc{};
        }
        return 1;
    }

    static std::size_t bytes(const int &) noexcept {
        return sizeof(int);
    }
};

template <> struct Capture<RenderThrows> {
    using stored_type = RenderThrows;

    static RenderThrows take(RenderThrows value) {
        return value;
    }

    static std::size_t bytes(const RenderThrows &) noexcept {
        return sizeof(RenderThrows);
    }
};

template <> struct Render<RenderThrows> {
    static void append(std::string &out, const RenderThrows &value) {
        if (value.fail->load()) {
            throw std::runtime_error("render failed");
        }
        out.append("rendered");
    }
};
} // namespace gyldan::log

namespace {
struct Observed {
    std::string category;
    std::string event;
    gl::Level level;
    std::source_location source;
    std::thread::id producer;
    std::thread::id reporter;
    std::vector<gl::RenderedField> fields;
};

struct Records {
    std::mutex mutex;
    std::vector<Observed> events;
    std::atomic<int> flushes{};
};

struct RecordingReporter {
    std::shared_ptr<Records> records = std::make_shared<Records>();

    void report(const gl::RenderedEvent &event) {
        std::lock_guard held(records->mutex);
        records->events.push_back({std::string{event.metadata.category},
                                   std::string{event.metadata.event}, event.metadata.level,
                                   event.metadata.source, event.metadata.thread,
                                   std::this_thread::get_id(), event.fields});
    }

    void flush() {
        records->flushes.fetch_add(1);
    }
};

struct Gate {
    std::latch entered{1};
    std::latch release{1};
    std::atomic<bool> first{true};
};

struct BlockingReporter {
    RecordingReporter output;
    std::shared_ptr<Gate> gate = std::make_shared<Gate>();

    void report(const gl::RenderedEvent &event) {
        if (gate->first.exchange(false)) {
            gate->entered.count_down();
            gate->release.wait();
        }
        output.report(event);
    }

    void flush() {
        output.flush();
    }
};

struct FailingReporter {
    void report(const gl::RenderedEvent &) {
        throw std::runtime_error("report failed");
    }

    void flush() {
        throw std::runtime_error("flush failed");
    }
};

struct InfoBuild {
    static constexpr auto enabled_levels = gl::LevelSet::of(gl::Level::info, gl::Level::error);
};

gl::Settings synchronous() {
    return {.default_threshold = gl::Level::trace, .delivery = gl::Delivery::synchronous};
}

TEST(Logging, BuildDisabledDoesNotEvaluateLoggerOrArguments) {
    RecordingReporter reporter;
    gl::Runtime<InfoBuild, RecordingReporter> runtime{synchronous(), reporter};
    auto logger = runtime.logger("mapped");
    int logger_calls = 0;
    int values = 0;
    const auto select = [&]() -> auto & {
        ++logger_calls;
        return logger;
    };
    GYLDAN_LOG_DEBUG(select(), "debug.disabled", "value", ++values);
    EXPECT_EQ(logger_calls, 0);
    EXPECT_EQ(values, 0);
    EXPECT_EQ(runtime.statistics().accepted.value(), 0U);
}

TEST(Logging, RuntimeDisabledSkipsEventAndValues) {
    RecordingReporter reporter;
    gl::Runtime runtime{synchronous(), reporter};
    auto logger = runtime.logger("mapped");
    logger.set_threshold(gl::Level::off);
    int calls = 0;
    const auto event_name = [&] {
        ++calls;
        return "unexpected";
    };
    GYLDAN_LOG_ERROR(logger, event_name(), "value", ++calls);
    EXPECT_EQ(calls, 0);
    EXPECT_TRUE(reporter.records->events.empty());
}

TEST(Logging, NamedAndConstantLevelFormsAndEmptyFields) {
    RecordingReporter reporter;
    gl::Runtime runtime{synchronous(), reporter};
    auto logger = runtime.logger("levels");
    GYLDAN_LOG_TRACE(logger, "trace");
    GYLDAN_LOG_DEBUG(logger, "debug");
    GYLDAN_LOG_INFO(logger, "info");
    GYLDAN_LOG_WARNING(logger, "warning");
    GYLDAN_LOG_ERROR(logger, "error");
    GYLDAN_LOG_CRITICAL(logger, "critical");
    constexpr auto level = gl::Level::warning;
    GYLDAN_LOG(logger, level, "explicit", "number", 5);
    ASSERT_EQ(reporter.records->events.size(), 7U);
    EXPECT_EQ(reporter.records->events.back().level, level);
    EXPECT_EQ(reporter.records->events.back().fields.front().value, "5");
}

TEST(Logging, SourceLocationIsTheCallingSite) {
    RecordingReporter reporter;
    gl::Runtime runtime{synchronous(), reporter};
    auto logger = runtime.logger("mapped");
    const auto expected_line = std::source_location::current().line() + 1;
    GYLDAN_LOG_ERROR(logger, "file.failed", "code", 5);
    ASSERT_EQ(reporter.records->events.size(), 1U);
    const auto &event = reporter.records->events.front();
    EXPECT_EQ(event.source.line(), expected_line);
    EXPECT_EQ(std::filesystem::path{event.source.file_name()}.filename(), "log_test.cpp");
    EXPECT_NE(std::string{event.source.function_name()}.find("TestBody"), std::string::npos);
    EXPECT_EQ(event.producer, std::this_thread::get_id());
}

TEST(Logging, HandlesShareAtomicCategorySettingsAndCategoriesStayIndependent) {
    RecordingReporter reporter;
    gl::Runtime runtime{synchronous(), reporter};
    auto mapped = runtime.logger("mapped");
    auto another = runtime.logger("mapped");
    auto journal = runtime.logger("journal");
    runtime.set_threshold("mapped", gl::Level::error);
    EXPECT_EQ(another.threshold(), gl::Level::error);
    EXPECT_EQ(journal.threshold(), gl::Level::trace);
    GYLDAN_LOG_WARNING(mapped, "hidden");
    GYLDAN_LOG_INFO(journal, "visible");
    ASSERT_EQ(reporter.records->events.size(), 1U);
    EXPECT_EQ(reporter.records->events.front().category, "journal");
}

TEST(Logging, BackgroundCapturesBorrowedBytesAndRendersOnWorker) {
    BlockingReporter reporter;
    gl::Runtime runtime{gl::Settings{.default_threshold = gl::Level::trace}, reporter};
    auto logger = runtime.logger("ownership");
    GYLDAN_LOG_INFO(logger, "hold.worker");
    reporter.gate->entered.wait();
    const auto renders = std::make_shared<std::atomic<int>>(0);
    {
        std::string text{"a\0b", 3};
        std::array bytes{std::byte{0}, std::byte{255}};
        GYLDAN_LOG_DEBUG(logger, "owned.snapshot", "text", std::string_view{text}, "bytes",
                         std::span{bytes}, "probe", Probe{17, renders});
        text.assign("changed");
        bytes.fill(std::byte{1});
    }
    EXPECT_EQ(renders->load(), 0);
    reporter.gate->release.count_down();
    runtime.stop_and_drain();
    ASSERT_EQ(reporter.output.records->events.size(), 2U);
    const auto &event = reporter.output.records->events.back();
    EXPECT_EQ(event.fields[0].value, (std::string{"a\0b", 3}));
    EXPECT_EQ(event.fields[1].value, "00ff");
    EXPECT_EQ(event.fields[2].value, "17");
    EXPECT_EQ(renders->load(), 1);
    EXPECT_NE(event.producer, event.reporter);
}

TEST(Logging, ImmutableOwnershipSurvivesUntilDeliveryAndThenReleases) {
    BlockingReporter reporter;
    gl::Runtime runtime{gl::Settings{.default_threshold = gl::Level::trace}, reporter};
    auto logger = runtime.logger("owners");
    GYLDAN_LOG_INFO(logger, "hold.worker");
    reporter.gate->entered.wait();
    std::weak_ptr<const std::string> observed;
    {
        const auto value = std::make_shared<const std::string>("retained");
        observed = value;
        GYLDAN_LOG_INFO(logger, "retained.value", "value", gl::Immutable<std::string>{value});
    }
    EXPECT_FALSE(observed.expired());
    reporter.gate->release.count_down();
    runtime.stop_and_drain();
    EXPECT_TRUE(observed.expired());
    EXPECT_EQ(reporter.output.records->events.back().fields.front().value, "retained");
}

TEST(Logging, ConcurrentProducersDeliverCompleteRecords) {
    RecordingReporter reporter;
    gl::Runtime runtime{gl::Settings{.default_threshold = gl::Level::trace,
                                     .queue_capacity = gl::QueueBytes{4 * 1024 * 1024}},
                        reporter};
    auto logger = runtime.logger("concurrent");
    constexpr int thread_count = 4;
    constexpr int events_per_thread = 100;
    std::vector<std::jthread> threads;
    for (int thread = 0; thread < thread_count; ++thread) {
        threads.emplace_back([logger, thread] {
            for (int sequence = 0; sequence < events_per_thread; ++sequence) {
                GYLDAN_LOG_INFO(logger, "worker.progress", "worker", thread, "sequence", sequence);
            }
        });
    }
    threads.clear();
    runtime.stop_and_drain();
    EXPECT_EQ(runtime.statistics().accepted.value(), thread_count * events_per_thread);
    EXPECT_EQ(runtime.statistics().accepted, runtime.statistics().delivered);
    EXPECT_EQ(runtime.statistics().failed.value(), 0U);
    EXPECT_EQ(runtime.statistics().dropped.value(), 0U);
    ASSERT_EQ(reporter.records->events.size(), thread_count * events_per_thread);
    for (const auto &event : reporter.records->events) {
        EXPECT_EQ(event.fields.size(), 2U);
    }
}

TEST(Logging, QueueOverflowIsCountedAndDoesNotWaitForReporter) {
    BlockingReporter reporter;
    gl::Runtime runtime{
        gl::Settings{.default_threshold = gl::Level::trace, .queue_capacity = gl::QueueBytes{1024}},
        reporter};
    auto logger = runtime.logger("overflow");
    GYLDAN_LOG_INFO(logger, "hold.worker");
    reporter.gate->entered.wait();
    for (int i = 0; i < 20; ++i) {
        GYLDAN_LOG_INFO(logger, "queued", "value", i);
    }
    EXPECT_GT(runtime.statistics().dropped.value(), 0U);
    EXPECT_EQ(runtime.statistics().accepted.value() + runtime.statistics().dropped.value(), 21U);
    reporter.gate->release.count_down();
    runtime.stop_and_drain();
    EXPECT_EQ(runtime.statistics().delivered, runtime.statistics().accepted);
}

TEST(Logging, PayloadExpressionAndCaptureFailuresDoNotEscape) {
    RecordingReporter reporter;
    gl::Runtime runtime{synchronous(), reporter};
    auto logger = runtime.logger("failure");
    const auto fail = std::make_shared<std::atomic<bool>>(true);
    const auto broken_value = [&]() -> int {
        if (fail->load()) {
            throw std::runtime_error("value failed");
        }
        return 1;
    };
    EXPECT_NO_THROW(GYLDAN_LOG_ERROR(logger, "expression.failed", "value", broken_value()));
    EXPECT_NO_THROW(GYLDAN_LOG_ERROR(logger, "capture.failed", "value", CaptureThrows{fail}));
    EXPECT_EQ(runtime.statistics().failed.value(), 2U);
    EXPECT_EQ(runtime.last_failure()->kind, gl::FailureKind::capture);
    EXPECT_TRUE(reporter.records->events.empty());
}

TEST(Logging, RenderingFailureIsRetainedAndWorkerContinues) {
    RecordingReporter reporter;
    gl::Runtime runtime{gl::Settings{.default_threshold = gl::Level::trace}, reporter};
    auto logger = runtime.logger("failure");
    const auto fail = std::make_shared<std::atomic<bool>>(true);
    GYLDAN_LOG_ERROR(logger, "render.failed", "value", RenderThrows{fail});
    GYLDAN_LOG_INFO(logger, "still.running", "value", 7);
    runtime.stop_and_drain();
    EXPECT_EQ(runtime.statistics().failed.value(), 1U);
    EXPECT_EQ(runtime.last_failure()->kind, gl::FailureKind::rendering);
    ASSERT_EQ(reporter.records->events.size(), 1U);
    EXPECT_EQ(reporter.records->events.front().event, "still.running");
}

TEST(Logging, FanoutContinuesAfterReporterFailureAndReportsFlushFailure) {
    RecordingReporter good;
    gl::FanoutReporter reporter{FailingReporter{}, good};
    gl::Runtime runtime{synchronous(), reporter};
    auto logger = runtime.logger("fanout");
    EXPECT_NO_THROW(GYLDAN_LOG_ERROR(logger, "reported.to.second", "value", 3));
    EXPECT_EQ(good.records->events.size(), 1U);
    EXPECT_EQ(runtime.last_failure()->kind, gl::FailureKind::reporting);
    runtime.stop_and_drain();
    EXPECT_EQ(runtime.last_failure()->kind, gl::FailureKind::flushing);
    EXPECT_EQ(runtime.statistics().failed.value(), 2U);
    EXPECT_EQ(good.records->flushes.load(), 1);
}

TEST(Logging, DuplicateNamesAreRejectedWithoutPublishingPartialRecord) {
    RecordingReporter reporter;
    gl::Runtime runtime{synchronous(), reporter};
    auto logger = runtime.logger("names");
    GYLDAN_LOG_ERROR(logger, "duplicate", "file", 1, "file", 2);
    EXPECT_EQ(runtime.statistics().failed.value(), 1U);
    EXPECT_TRUE(reporter.records->events.empty());
}

TEST(Logging, ShutdownIsIdempotentAndSurvivingHandlesDisable) {
    RecordingReporter reporter;
    using Runtime = gl::Runtime<gl::DefaultBuild, RecordingReporter>;
    std::optional<Runtime::logger_type> survivor;
    {
        Runtime runtime{synchronous(), reporter};
        survivor.emplace(runtime.logger("lifetime"));
        GYLDAN_LOG_INFO(*survivor, "before.close");
        runtime.stop_and_drain();
        runtime.stop_and_drain();
    }
    int calls = 0;
    GYLDAN_LOG_ERROR(*survivor, "after.close", "value", ++calls);
    EXPECT_EQ(calls, 0);
    EXPECT_EQ(reporter.records->events.size(), 1U);
    EXPECT_EQ(reporter.records->flushes.load(), 1);
}

TEST(Logging, JsonEscapesControlBytesAndSeparatesApplicationFields) {
    std::ostringstream output;
    gl::Runtime runtime{synchronous(), gl::JsonReporter{gl::StreamSink{output}}};
    auto logger = runtime.logger("json");
    GYLDAN_LOG_INFO(logger, "escaped", "event", std::string{"a\0b\n\"", 5});
    runtime.stop_and_drain();
    EXPECT_NE(output.str().find("\"fields\":{\"event\":\"a\\u0000b\\n\\\"\"}"), std::string::npos);
    EXPECT_NE(output.str().find("\"event\":\"escaped\""), std::string::npos);
}

TEST(Logging, FailedStreamIsObservable) {
    std::ostringstream output;
    output.setstate(std::ios::badbit);
    gl::Runtime runtime{synchronous(), gl::TextReporter{gl::StreamSink{output}}};
    auto logger = runtime.logger("stream");
    EXPECT_NO_THROW(GYLDAN_LOG_ERROR(logger, "write.failed"));
    EXPECT_EQ(runtime.last_failure()->kind, gl::FailureKind::reporting);
}

struct DescribedOwner {
    std::string database = "database-A";
    std::string handle = "handle-A";
    std::thread::id producer = std::this_thread::get_id();
    mutable std::atomic<int> calls{};
    mutable std::atomic<bool> correct_thread{true};
    std::atomic<bool> fail{};

    auto log_context() const {
        return [this](auto &entry) {
            calls.fetch_add(1);
            if (std::this_thread::get_id() != producer) {
                correct_thread.store(false);
            }
            entry.add("database", std::string_view{database});
            if (fail.load()) {
                throw std::runtime_error("description failed");
            }
            entry.add("handle", std::string_view{handle});
        };
    }
};

TEST(ContextLogging, DisabledCallsNeverDescribeOrEvaluateFields) {
    RecordingReporter reporter;
    gl::Runtime<InfoBuild, RecordingReporter> runtime{synchronous(), reporter};
    auto owner = std::make_shared<DescribedOwner>();
    auto logger = gl::with_context(runtime.logger("files"), owner);
    int values = 0;
    GYLDAN_LOG_DEBUG(logger, "build.disabled", "value", ++values);
    logger.set_threshold(gl::Level::off);
    GYLDAN_LOG_ERROR(logger, "runtime.disabled", "value", ++values);
    EXPECT_EQ(owner->calls.load(), 0);
    EXPECT_EQ(values, 0);
}

TEST(ContextLogging, RebindingRuntimeLoggerKeepsTheOriginalRoute) {
    RecordingReporter original;
    RecordingReporter replacement;
    gl::Runtime first{synchronous(), original};
    gl::Runtime second{synchronous(), replacement};
    auto plain = first.logger("mapped");
    auto next = second.logger("files");
    next.set_threshold(gl::Level::off);
    auto rebind_event = [&]() -> std::string_view {
        plain = next;
        return "first.plain";
    };
    GYLDAN_LOG_ERROR(plain, rebind_event());

    auto owner = std::make_shared<DescribedOwner>();
    std::weak_ptr<DescribedOwner> old_owner = owner;
    auto bound = gl::with_context(first.logger("mapped"), std::move(owner));
    auto next_owner = std::make_shared<DescribedOwner>();
    next_owner->handle = "handle-B";
    auto rebind_field = [&] {
        bound = gl::with_context(next, next_owner);
        EXPECT_FALSE(old_owner.expired());
        return 42;
    };
    GYLDAN_LOG_ERROR(bound, "first.bound", "value", rebind_field());

    GYLDAN_LOG_ERROR(plain, "disabled.plain");
    GYLDAN_LOG_ERROR(bound, "disabled.bound");
    EXPECT_TRUE(old_owner.expired());
    EXPECT_TRUE(replacement.records->events.empty());
    ASSERT_EQ(original.records->events.size(), 2u);
    const auto &first_plain = original.records->events[0];
    const auto &first_bound = original.records->events[1];
    EXPECT_EQ(first_plain.category, "mapped");
    EXPECT_EQ(first_plain.event, "first.plain");
    EXPECT_EQ(first_bound.category, "mapped");
    EXPECT_EQ(first_bound.event, "first.bound");
    ASSERT_EQ(first_bound.fields.size(), 3u);
    EXPECT_EQ(first_bound.fields[1].value, "handle-A");
    EXPECT_EQ(first_bound.fields[2].value, "42");

    next.set_threshold(gl::Level::error);
    GYLDAN_LOG_ERROR(plain, "next.plain");
    GYLDAN_LOG_ERROR(bound, "next.bound");
    EXPECT_EQ(original.records->events.size(), 2u);
    ASSERT_EQ(replacement.records->events.size(), 2u);
    const auto &next_plain = replacement.records->events[0];
    const auto &next_bound = replacement.records->events[1];
    EXPECT_EQ(next_plain.category, "files");
    EXPECT_EQ(next_plain.event, "next.plain");
    EXPECT_EQ(next_bound.category, "files");
    EXPECT_EQ(next_bound.event, "next.bound");
    ASSERT_EQ(next_bound.fields.size(), 2u);
    EXPECT_EQ(next_bound.fields[1].value, "handle-B");
}

TEST(ContextLogging, DescriptionRunsOnProducerAndOwnedFieldsOutliveOwner) {
    BlockingReporter reporter;
    gl::Runtime runtime{gl::Settings{.default_threshold = gl::Level::trace}, reporter};
    auto base = runtime.logger("files");
    GYLDAN_LOG_INFO(base, "hold.worker");
    reporter.gate->entered.wait();
    std::weak_ptr<DescribedOwner> weak;
    std::uint_least32_t expected_line{};
    {
        auto owner = std::make_shared<DescribedOwner>();
        weak = owner;
        auto logger = gl::with_context(base, owner);
        owner.reset();
        EXPECT_FALSE(weak.expired());
        expected_line = std::source_location::current().line() + 1;
        GYLDAN_LOG_ERROR(logger, "described", "value", 42);
        const auto held = weak.lock();
        EXPECT_EQ(held->calls.load(), 1);
        EXPECT_TRUE(held->correct_thread.load());
        held->database = "changed";
        held->handle = "changed";
    }
    EXPECT_TRUE(weak.expired());
    reporter.gate->release.count_down();
    runtime.stop_and_drain();
    ASSERT_EQ(reporter.output.records->events.size(), 2U);
    const auto &event = reporter.output.records->events.back();
    EXPECT_EQ(event.source.line(), expected_line);
    ASSERT_EQ(event.fields.size(), 3U);
    EXPECT_EQ(event.fields[0].value, "database-A");
    EXPECT_EQ(event.fields[1].value, "handle-A");
    EXPECT_EQ(event.fields[2].value, "42");
    EXPECT_NE(event.producer, event.reporter);
}

TEST(ContextLogging, DescriptionFailureNeverPublishesPartialRecord) {
    RecordingReporter reporter;
    gl::Runtime runtime{synchronous(), reporter};
    auto owner = std::make_shared<DescribedOwner>();
    owner->fail.store(true);
    auto logger = gl::with_context(runtime.logger("files"), owner);
    EXPECT_NO_THROW(GYLDAN_LOG_ERROR(logger, "description.failed", "value", 1));
    EXPECT_TRUE(reporter.records->events.empty());
    EXPECT_EQ(runtime.statistics().failed.value(), 1U);
    EXPECT_EQ(runtime.last_failure()->kind, gl::FailureKind::capture);
}

TEST(ContextLogging, ContextAndStatementNamesMustNotCollide) {
    RecordingReporter reporter;
    gl::Runtime runtime{synchronous(), reporter};
    auto owner = std::make_shared<DescribedOwner>();
    auto logger = gl::with_context(runtime.logger("files"), owner);
    GYLDAN_LOG_ERROR(logger, "duplicate", "handle", "contradictory");
    EXPECT_EQ(runtime.statistics().failed.value(), 1U);
    EXPECT_TRUE(reporter.records->events.empty());
}

TEST(ContextLogging, CopiedHandleFacadeCanProvideItsOwnDescription) {
    struct Handle {
        std::shared_ptr<DescribedOwner> state;

        auto log_context() const {
            return state->log_context();
        }
    };

    RecordingReporter reporter;
    gl::Runtime runtime{synchronous(), reporter};
    const auto owner = std::make_shared<DescribedOwner>();
    auto logger = gl::with_context(runtime.logger("files"), Handle{owner});
    GYLDAN_LOG_INFO(logger, "handle.facade");
    ASSERT_EQ(reporter.records->events.size(), 1U);
    EXPECT_EQ(reporter.records->events.front().fields.size(), 2U);
    EXPECT_EQ(owner->calls.load(), 1);
}

TEST(ContextLogging, ContextsComposeAndDescriptionCanBeExplicit) {
    RecordingReporter reporter;
    gl::Runtime runtime{synchronous(), reporter};
    auto owner = std::make_shared<DescribedOwner>();
    auto base = gl::with_context(runtime.logger("files"), owner);
    const auto operation = std::make_shared<const std::string>("sync");
    auto logger = gl::with_context(base, operation, [state = operation.get()](auto &entry) {
        entry.add("operation", *state);
    });
    auto copied = logger;
    GYLDAN_LOG_INFO(copied, "composed", "offset", 5);
    ASSERT_EQ(reporter.records->events.size(), 1U);
    const auto &fields = reporter.records->events.front().fields;
    ASSERT_EQ(fields.size(), 4U);
    EXPECT_EQ(fields[2].value, "sync");
    EXPECT_EQ(fields[3].value, "5");
    EXPECT_EQ(owner->calls.load(), 1);
}

TEST(ContextLogging, NullOwnerIsRefusedAndClosedRuntimeSkipsDescription) {
    RecordingReporter reporter;
    gl::Runtime runtime{synchronous(), reporter};
    auto base = runtime.logger("files");
    EXPECT_THROW(gl::with_context(base, std::shared_ptr<DescribedOwner>{}), std::invalid_argument);
    auto owner = std::make_shared<DescribedOwner>();
    auto logger = gl::with_context(base, owner);
    runtime.stop_and_drain();
    GYLDAN_LOG_ERROR(logger, "after.close");
    EXPECT_EQ(owner->calls.load(), 0);
}

TEST(ContextLogging, ContextValuesAreFormattedOnlyByDeliveryWorker) {
    BlockingReporter reporter;
    gl::Runtime runtime{gl::Settings{.default_threshold = gl::Level::trace}, reporter};
    auto base = runtime.logger("files");
    GYLDAN_LOG_INFO(base, "hold.worker");
    reporter.gate->entered.wait();
    const auto renders = std::make_shared<std::atomic<int>>(0);
    auto owner = std::make_shared<Probe>(Probe{77, renders});
    auto logger = gl::with_context(
        base, owner, [state = owner.get()](auto &entry) { entry.add("probe", *state); });
    GYLDAN_LOG_INFO(logger, "deferred.context");
    EXPECT_EQ(renders->load(), 0);
    reporter.gate->release.count_down();
    runtime.stop_and_drain();
    EXPECT_EQ(renders->load(), 1);
    EXPECT_EQ(reporter.output.records->events.back().fields.front().value, "77");
}

TEST(ContextLogging, SharedBoundLoggerSupportsConcurrentProducers) {
    RecordingReporter reporter;
    gl::Runtime runtime{gl::Settings{.default_threshold = gl::Level::trace,
                                     .queue_capacity = gl::QueueBytes{4 * 1024 * 1024}},
                        reporter};
    const auto owner = std::make_shared<DescribedOwner>();
    auto logger = gl::with_context(runtime.logger("files"), owner);
    std::vector<std::jthread> producers;
    for (int worker = 0; worker < 4; ++worker) {
        producers.emplace_back([logger, worker] {
            for (int i = 0; i < 50; ++i) {
                GYLDAN_LOG_INFO(logger, "bound.concurrent", "worker", worker);
            }
        });
    }
    producers.clear();
    runtime.stop_and_drain();
    EXPECT_EQ(owner->calls.load(), 200);
    EXPECT_EQ(runtime.statistics().delivered.value(), 200U);
    EXPECT_EQ(runtime.statistics().failed.value(), 0U);
    EXPECT_EQ(runtime.statistics().dropped.value(), 0U);
}
} // namespace
