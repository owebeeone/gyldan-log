#pragma once

#include <exception>
#include <source_location>
#include <type_traits>

#include "detail/call_target.h"
#include "types.h"

// Ordinary C++ guards keep disabled payloads type-checked. The level must be a
// constant expression. The logger is evaluated once, after the build guard.
#define GYLDAN_LOG(logger_expression, level_expression, event_expression, ...)                     \
    do {                                                                                           \
        constexpr ::gyldan::log::Level gyldan_log_detail_level_ = (level_expression);              \
        static_assert(gyldan_log_detail_level_ >= ::gyldan::log::Level::trace &&                   \
                          gyldan_log_detail_level_ < ::gyldan::log::Level::off,                    \
                      "logging severity must be trace through critical");                          \
        using gyldan_log_detail_logger_type_ = ::std::remove_cvref_t<decltype(logger_expression)>; \
        constexpr bool gyldan_log_detail_built_ =                                                  \
            gyldan_log_detail_logger_type_::build_levels.contains(gyldan_log_detail_level_);       \
        if (gyldan_log_detail_built_) {                                                            \
            auto &&gyldan_log_detail_logger_ = (logger_expression);                                \
            auto &&gyldan_log_detail_target_ =                                                     \
                ::gyldan::log::detail::call_target(gyldan_log_detail_logger_);                     \
            if (gyldan_log_detail_target_.enabled(gyldan_log_detail_level_)) {                     \
                const auto gyldan_log_detail_source_ = ::std::source_location::current();          \
                try {                                                                              \
                    gyldan_log_detail_target_.submit(                                              \
                        gyldan_log_detail_level_, gyldan_log_detail_source_,                       \
                        (event_expression)__VA_OPT__(, ) __VA_ARGS__);                             \
                } catch (...) {                                                                    \
                    gyldan_log_detail_target_.capture_failed(::std::current_exception(),           \
                                                             gyldan_log_detail_source_);           \
                }                                                                                  \
            }                                                                                      \
        }                                                                                          \
    } while (false)

#define GYLDAN_LOG_TRACE(logger, event, ...)                                                       \
    GYLDAN_LOG(logger, ::gyldan::log::Level::trace, event __VA_OPT__(, ) __VA_ARGS__)
#define GYLDAN_LOG_DEBUG(logger, event, ...)                                                       \
    GYLDAN_LOG(logger, ::gyldan::log::Level::debug, event __VA_OPT__(, ) __VA_ARGS__)
#define GYLDAN_LOG_INFO(logger, event, ...)                                                        \
    GYLDAN_LOG(logger, ::gyldan::log::Level::info, event __VA_OPT__(, ) __VA_ARGS__)
#define GYLDAN_LOG_WARNING(logger, event, ...)                                                     \
    GYLDAN_LOG(logger, ::gyldan::log::Level::warning, event __VA_OPT__(, ) __VA_ARGS__)
#define GYLDAN_LOG_ERROR(logger, event, ...)                                                       \
    GYLDAN_LOG(logger, ::gyldan::log::Level::error, event __VA_OPT__(, ) __VA_ARGS__)
#define GYLDAN_LOG_CRITICAL(logger, event, ...)                                                    \
    GYLDAN_LOG(logger, ::gyldan::log::Level::critical, event __VA_OPT__(, ) __VA_ARGS__)
