#pragma once

#include <type_traits>

namespace gyldan::log::detail {

// An opt-in binding for reconfigurable loggers. Other logger-like objects
// continue to receive the calls through their existing interface.
template <class Logger> struct PinLogRoute {};

template <class Logger> decltype(auto) call_target(Logger &logger) {
    using RouteTag = PinLogRoute<std::remove_cv_t<Logger>>;
    if constexpr (requires { pin_log_route(RouteTag{}, logger); }) {
        return pin_log_route(RouteTag{}, logger);
    } else {
        return (logger);
    }
}

} // namespace gyldan::log::detail
