#pragma once
#include <memory>
#include <mutex>
#include <string>
#include "detail/call_target.h"
#include "runtime.h"

namespace gyldan::log {
// One erasure boundary for dependency-owned, reconfigurable logging routes.
// A default channel is disabled and has no allocation or worker.
class Destination {
  public:
    virtual ~Destination() = default;
    virtual bool enabled(std::string_view category, Level level) const noexcept = 0;
    virtual void submit(std::string_view category, Level level, std::source_location source,
                        std::string_view event, RecordBuilder fields) const = 0;
    virtual void capture_failed(std::exception_ptr, std::source_location) const noexcept = 0;
};

class Channel {
    struct Route {
        std::mutex mutex;
        std::shared_ptr<const Destination> output;
    };

    std::shared_ptr<Route> route_;

    std::shared_ptr<const Destination> snapshot() const noexcept {
        if (!route_) {
            return {};
        }
        try {
            std::lock_guard held(route_->mutex);
            return route_->output; // Acquire ownership before releasing the mutex.
        } catch (...) {
            return {};
        }
    }

    std::shared_ptr<const std::string> category_;

    struct Description {
        virtual ~Description() = default;
        virtual void add(RecordBuilder &) const = 0;
    };

    template <class Describe> struct TypedDescription final : Description {
        Describe callback;

        explicit TypedDescription(Describe describe) : callback(std::move(describe)) {}

        void add(RecordBuilder &fields) const override {
            std::invoke(callback, fields);
        }
    };

    std::shared_ptr<const Description> description_;

    struct PinnedCall {
        static constexpr auto build_levels = DefaultBuild::enabled_levels;

        std::shared_ptr<const Destination> output;
        std::shared_ptr<const std::string> category;
        std::shared_ptr<const Description> description;

        std::string_view category_name() const noexcept {
            return category ? std::string_view{*category} : std::string_view{};
        }

        bool enabled(Level level) const noexcept {
            return output && output->enabled(category_name(), level);
        }

        template <class... Args>
        void submit(Level level, std::source_location source, std::string_view event,
                    Args &&...arguments) const {
            submit_described(
                level, source, event, [](RecordBuilder &) {}, std::forward<Args>(arguments)...);
        }

        template <class Describe, class... Args>
        void submit_described(Level level, std::source_location source, std::string_view event,
                              const Describe &describe, Args &&...arguments) const {
            RecordBuilder fields;
            if (description) {
                description->add(fields);
            }
            std::invoke(describe, fields);
            fields.add(std::forward<Args>(arguments)...);
            output->submit(category_name(), level, source, event, std::move(fields));
        }

        void capture_failed(std::exception_ptr cause, std::source_location source) const noexcept {
            if (output) {
                output->capture_failed(std::move(cause), source);
            }
        }
    };

    PinnedCall pinned_call() const noexcept {
        auto output = snapshot();
        if (!output) {
            return {};
        }
        return {std::move(output), category_, description_};
    }

    friend auto pin_log_route(detail::PinLogRoute<Channel>, const Channel &channel) noexcept {
        return channel.pinned_call();
    }

  public:
    static constexpr auto build_levels = PinnedCall::build_levels;
    Channel() = default;

    static Channel create() {
        Channel result;
        result.route_ = std::make_shared<Route>();
        return result;
    }

    Channel category(std::string_view name) const {
        auto result = *this;
        result.category_ = std::make_shared<const std::string>(name);
        return result;
    }

    template <class Describe> Channel described(Describe describe) const {
        static_assert(std::invocable<const Describe &, RecordBuilder &>);
        auto result = *this;
        // Rebinding a folder during recovery replaces its unit description.
        // Explicit nested composition remains available through with_context.
        result.description_ = std::make_shared<TypedDescription<Describe>>(std::move(describe));
        return result;
    }

    void connect(std::shared_ptr<const Destination> output) const {
        if (route_) {
            std::lock_guard held(route_->mutex);
            output.swap(route_->output);
        }
        // The old destination's final release happens after unlocking.
    }

    bool enabled(Level level) const noexcept {
        return build_levels.contains(level) && pinned_call().enabled(level);
    }

    template <class... Args>
    void submit(Level level, std::source_location source, std::string_view event,
                Args &&...arguments) const {
        submit_described(
            level, source, event, [](RecordBuilder &) {}, std::forward<Args>(arguments)...);
    }

    template <class Describe, class... Args>
    void submit_described(Level level, std::source_location source, std::string_view event,
                          const Describe &describe, Args &&...arguments) const {
        const auto target = pinned_call();
        if (!target.enabled(level)) {
            return;
        }
        try {
            target.submit_described(level, source, event, describe,
                                    std::forward<Args>(arguments)...);
        } catch (...) {
            target.capture_failed(std::current_exception(), source);
        }
    }

    void capture_failed(std::exception_ptr cause, std::source_location source) const noexcept {
        pinned_call().capture_failed(std::move(cause), source);
    }
};
} // namespace gyldan::log
