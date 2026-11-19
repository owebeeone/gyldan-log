#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include "detail/call_target.h"
#include "detail/record.h"
#include "reporters.h"
#include "record_builder.h"

namespace gyldan::log {

namespace detail {
template <EventReporter ReporterType> class State {
    Settings settings_;
    ReporterType reporter_;
    mutable std::mutex categories_mutex_;
    std::map<std::string, std::shared_ptr<Category>, std::less<>> categories_;
    std::mutex queue_mutex_;
    std::condition_variable ready_;
    std::condition_variable drained_;

    struct Queued {
        std::unique_ptr<Record> record;
        std::size_t charge;
    };

    std::deque<Queued> queue_;
    std::size_t queued_bytes_{};
    std::size_t in_flight_{};
    std::atomic<bool> accepting_{true};
    std::mutex dispatch_mutex_;
    mutable std::mutex failure_mutex_;
    std::optional<Failure> failure_;
    std::atomic<std::size_t> accepted_{};
    std::atomic<std::size_t> delivered_{};
    std::atomic<std::size_t> dropped_{};
    std::atomic<std::size_t> failed_{};

    void finish() {
        std::lock_guard held(queue_mutex_);
        --in_flight_;
        if (queue_.empty() && in_flight_ == 0) {
            drained_.notify_all();
        }
    }

    void deliver(const Record &record) noexcept {
        FailureKind stage = FailureKind::rendering;
        try {
            std::lock_guard held(dispatch_mutex_);
            const auto event = record.render();
            stage = FailureKind::reporting;
            reporter_.report(event);
            delivered_.fetch_add(1, std::memory_order_relaxed);
        } catch (...) {
            fail(stage, std::current_exception(), record.source());
        }
    }

  public:
    State(Settings settings, ReporterType reporter)
        : settings_(settings), reporter_(std::move(reporter)) {}

    bool accepting() const noexcept {
        return accepting_.load(std::memory_order_acquire);
    }

    Delivery delivery() const noexcept {
        return settings_.delivery;
    }

    std::shared_ptr<Category> category(std::string_view name) {
        if (name.empty()) {
            throw std::invalid_argument("logging category must be nonempty");
        }
        std::lock_guard held(categories_mutex_);
        if (const auto found = categories_.find(name); found != categories_.end()) {
            return found->second;
        }
        auto result = std::make_shared<Category>(std::string{name}, settings_.default_threshold);
        categories_.emplace(result->name, result);
        return result;
    }

    void fail(FailureKind kind, std::exception_ptr cause, std::source_location source) noexcept {
        failed_.fetch_add(1, std::memory_order_relaxed);
        try {
            std::lock_guard held(failure_mutex_);
            failure_ = Failure{kind, std::move(cause), source};
        } catch (...) {
            // The failure counter remains observable even if storing evidence fails.
        }
    }

    void submit(std::unique_ptr<Record> record) {
        const auto charge = record->charge();
        {
            std::lock_guard held(queue_mutex_);
            if (!accepting()) {
                return;
            }
            if (settings_.delivery == Delivery::background) {
                const auto capacity = settings_.queue_capacity.value();
                if (charge > capacity || queued_bytes_ > capacity - charge) {
                    dropped_.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                queue_.push_back(Queued{std::move(record), charge});
                queued_bytes_ += charge;
                accepted_.fetch_add(1, std::memory_order_relaxed);
                ready_.notify_one();
                return;
            }
            ++in_flight_;
            accepted_.fetch_add(1, std::memory_order_relaxed);
        }
        deliver(*record);
        finish();
    }

    void run() {
        for (;;) {
            std::unique_ptr<Record> record;
            {
                std::unique_lock held(queue_mutex_);
                ready_.wait(held, [&] { return !accepting() || !queue_.empty(); });
                if (queue_.empty()) {
                    return;
                }
                record = std::move(queue_.front().record);
                queued_bytes_ -= queue_.front().charge;
                queue_.pop_front();
                ++in_flight_;
            }
            deliver(*record);
            finish();
        }
    }

    void close() {
        std::lock_guard held(queue_mutex_);
        accepting_.store(false, std::memory_order_release);
        ready_.notify_all();
    }

    void wait_drained() {
        std::unique_lock held(queue_mutex_);
        drained_.wait(held, [&] { return queue_.empty() && in_flight_ == 0; });
    }

    void flush_reporter() noexcept {
        try {
            std::lock_guard held(dispatch_mutex_);
            reporter_.flush();
        } catch (...) {
            fail(FailureKind::flushing, std::current_exception(), std::source_location::current());
        }
    }

    Statistics statistics() const noexcept {
        return {EventCount{accepted_.load(std::memory_order_relaxed)},
                EventCount{delivered_.load(std::memory_order_relaxed)},
                EventCount{dropped_.load(std::memory_order_relaxed)},
                EventCount{failed_.load(std::memory_order_relaxed)}};
    }

    std::optional<Failure> last_failure() const {
        std::lock_guard held(failure_mutex_);
        return failure_;
    }
};
} // namespace detail

template <class Build, EventReporter ReporterType> class Runtime;

template <class Build = DefaultBuild, EventReporter ReporterType = TextReporter> class Logger {
    friend class Runtime<Build, ReporterType>;
    std::shared_ptr<detail::State<ReporterType>> state_;
    std::shared_ptr<detail::Category> category_;

    Logger(std::shared_ptr<detail::State<ReporterType>> state,
           std::shared_ptr<detail::Category> category)
        : state_(std::move(state)), category_(std::move(category)) {}

    friend Logger pin_log_route(detail::PinLogRoute<Logger>, const Logger &logger) noexcept {
        return logger;
    }

  public:
    static constexpr auto build_levels = Build::enabled_levels;

    bool enabled(Level level) const noexcept {
        return build_levels.contains(level) && state_->accepting() &&
               level >= category_->threshold.load(std::memory_order_relaxed);
    }

    void set_threshold(Level level) const {
        if (level < Level::trace || level > Level::off) {
            throw std::invalid_argument("invalid logging threshold");
        }
        category_->threshold.store(level, std::memory_order_relaxed);
    }

    Level threshold() const noexcept {
        return category_->threshold.load(std::memory_order_relaxed);
    }

    template <class... Args>
    void submit(Level level, std::source_location source, std::string_view event,
                Args &&...arguments) const {
        state_->submit(
            detail::make_record(category_, level, source, event, std::forward<Args>(arguments)...));
    }

    template <class Describe, class... Args>
    void submit_described(Level level, std::source_location source, std::string_view event,
                          const Describe &describe, Args &&...arguments) const {
        RecordBuilder fields;
        std::invoke(describe, fields);
        fields.add(std::forward<Args>(arguments)...);
        fields.validate();
        state_->submit(std::make_unique<detail::DescribedRecord>(
            category_, level, source, detail::capture_name(event), std::move(fields)));
    }

    void capture_failed(std::exception_ptr cause, std::source_location source) const noexcept {
        state_->fail(FailureKind::capture, std::move(cause), source);
    }

    void submit_fields(Level level, std::source_location source, std::string_view event,
                       RecordBuilder fields) const {
        fields.validate();
        state_->submit(std::make_unique<detail::DescribedRecord>(
            category_, level, source, detail::capture_name(event), std::move(fields)));
    }
};

template <class Build = DefaultBuild, EventReporter ReporterType = TextReporter> class Runtime {
    std::shared_ptr<detail::State<ReporterType>> state_;
    std::jthread worker_;
    std::mutex stop_mutex_;
    bool stopped_{};

  public:
    using logger_type = Logger<Build, ReporterType>;

    explicit Runtime(Settings settings, ReporterType reporter)
        : state_(std::make_shared<detail::State<ReporterType>>(settings, std::move(reporter))) {
        if (settings.default_threshold < Level::trace || settings.default_threshold > Level::off) {
            throw std::invalid_argument("invalid logging threshold");
        }
        if (settings.delivery == Delivery::background) {
            worker_ = std::jthread{[state = state_] { state->run(); }};
        }
    }

    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;

    ~Runtime() {
        stop_and_drain();
    }

    logger_type logger(std::string_view category) {
        return logger_type{state_, state_->category(category)};
    }

    void set_threshold(std::string_view category, Level level) {
        logger(category).set_threshold(level);
    }

    // Producers should be joined first. Admission closes atomically under the
    // queue mutex; accepted records drain, and surviving logger handles disable.
    // Reporters must not invoke lifecycle operations on their own runtime.
    void stop_and_drain() {
        std::lock_guard held(stop_mutex_);
        if (stopped_) {
            return;
        }
        state_->close();
        if (worker_.joinable()) {
            worker_.join();
        }
        state_->wait_drained();
        state_->flush_reporter();
        stopped_ = true;
    }

    Statistics statistics() const noexcept {
        return state_->statistics();
    }

    std::optional<Failure> last_failure() const {
        return state_->last_failure();
    }
};

template <EventReporter ReporterType>
Runtime(Settings, ReporterType) -> Runtime<DefaultBuild, ReporterType>;

} // namespace gyldan::log
