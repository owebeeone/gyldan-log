#pragma once

#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

#include "detail/call_target.h"
#include "record_builder.h"

namespace gyldan::log {
namespace detail {
template <class Owner, class Describe> struct ContextBinding {
    Owner owner;
    Describe describe;
};
} // namespace detail

// Keep this bound view outside Owner. Owner may store/provide a non-owning
// description callback; it must not store a bound view owning itself.
template <class Inner, class Owner, class Describe> class ContextLogger {
    template <class, class, class> friend class ContextLogger;

    using Binding = detail::ContextBinding<Owner, Describe>;
    using InnerRouteTag = detail::PinLogRoute<std::remove_cv_t<Inner>>;

    Inner inner_;
    std::shared_ptr<const Binding> binding_;

    ContextLogger(Inner inner, std::shared_ptr<const Binding> binding) noexcept
        : inner_(std::move(inner)), binding_(std::move(binding)) {}

    auto pinned_call() const noexcept {
        auto target = pin_log_route(InnerRouteTag{}, inner_);
        return ContextLogger<decltype(target), Owner, Describe>{std::move(target), binding_};
    }

    friend auto pin_log_route(detail::PinLogRoute<ContextLogger>,
                              const ContextLogger &logger) noexcept
        requires requires { pin_log_route(InnerRouteTag{}, logger.inner_); }
    {
        return logger.pinned_call();
    }

  public:
    static constexpr auto build_levels = Inner::build_levels;

    ContextLogger(Inner inner, Owner owner, Describe describe)
        : inner_(std::move(inner)),
          binding_(std::make_shared<const Binding>(std::move(owner), std::move(describe))) {
        static_assert(std::invocable<const Describe &, RecordBuilder &>,
                      "logging description must accept RecordBuilder& through a const callback");
    }

    bool enabled(Level level) const noexcept {
        return inner_.enabled(level);
    }

    Level threshold() const noexcept {
        return inner_.threshold();
    }

    void set_threshold(Level level) const {
        inner_.set_threshold(level);
    }

    void capture_failed(std::exception_ptr cause, std::source_location source) const noexcept {
        inner_.capture_failed(std::move(cause), source);
    }

    template <class... Args>
    void submit(Level level, std::source_location source, std::string_view event,
                Args &&...arguments) const {
        const auto binding = binding_;
        inner_.submit_described(level, source, event, binding->describe,
                                std::forward<Args>(arguments)...);
    }

    template <class Next, class... Args>
    void submit_described(Level level, std::source_location source, std::string_view event,
                          const Next &next, Args &&...arguments) const {
        const auto binding = binding_;
        const auto combined = [&](RecordBuilder &entry) {
            std::invoke(binding->describe, entry);
            std::invoke(next, entry);
        };
        inner_.submit_described(level, source, event, combined, std::forward<Args>(arguments)...);
    }
};

// Explicit pin + callback: the object's callback may borrow the pinned state.
template <class Inner, class Owner, class Describe>
auto with_context(Inner inner, std::shared_ptr<Owner> owner, Describe describe) {
    if (!owner) {
        throw std::invalid_argument("logging context owner must be present");
    }
    return ContextLogger<Inner, std::shared_ptr<Owner>, Describe>{
        std::move(inner), std::move(owner), std::move(describe)};
}

// Object-provided callback. Retain the owner before obtaining its description.
template <class Inner, class Owner> auto with_context(Inner inner, std::shared_ptr<Owner> owner) {
    if (!owner) {
        throw std::invalid_argument("logging context owner must be present");
    }
    auto describe = owner->log_context();
    return with_context(std::move(inner), std::move(owner), std::move(describe));
}

// Handle facades already retaining shared ownership can supply log_context()
// directly. A raw pointer or borrowed reference wrapper cannot select this form.
template <class Inner, class Owner>
    requires(!std::is_pointer_v<Owner> && requires(const Owner &owner) { owner.log_context(); })
auto with_context(Inner inner, Owner owner) {
    auto describe = owner.log_context();
    return ContextLogger<Inner, Owner, decltype(describe)>{std::move(inner), std::move(owner),
                                                           std::move(describe)};
}

} // namespace gyldan::log
