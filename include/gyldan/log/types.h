#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <exception>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace gyldan::log {

enum class Level { trace, debug, info, warning, error, critical, off };

constexpr std::string_view name(Level level) noexcept {
    switch (level) {
    case Level::trace:
        return "trace";
    case Level::debug:
        return "debug";
    case Level::info:
        return "info";
    case Level::warning:
        return "warning";
    case Level::error:
        return "error";
    case Level::critical:
        return "critical";
    case Level::off:
        return "off";
    }
    return "invalid";
}

class LevelSet {
    std::array<bool, static_cast<std::size_t>(Level::off)> values_{};

  public:
    template <class... Levels> static constexpr LevelSet of(Levels... levels) noexcept {
        LevelSet result;
        (result.include(levels), ...);
        return result;
    }

    static constexpr LevelSet all() noexcept {
        return of(Level::trace, Level::debug, Level::info, Level::warning, Level::error,
                  Level::critical);
    }

    constexpr bool contains(Level level) const noexcept {
        const auto index = static_cast<std::size_t>(level);
        return index < values_.size() && values_[index];
    }

  private:
    constexpr void include(Level level) noexcept {
        const auto index = static_cast<std::size_t>(level);
        if (index < values_.size()) {
            values_[index] = true;
        }
    }
};

struct DefaultBuild {
    static constexpr auto enabled_levels = LevelSet::all();
};

class QueueBytes {
    std::size_t value_;

  public:
    explicit constexpr QueueBytes(std::size_t value) : value_(value) {
        if (value == 0) {
            throw std::invalid_argument("logging queue capacity must be positive");
        }
    }

    constexpr std::size_t value() const noexcept {
        return value_;
    }
};

class EventCount {
    std::size_t value_{};

  public:
    explicit constexpr EventCount(std::size_t value = 0) noexcept : value_(value) {}

    constexpr std::size_t value() const noexcept {
        return value_;
    }

    friend constexpr bool operator==(EventCount, EventCount) = default;
};

enum class Delivery { synchronous, background };
enum class WhenFull { drop_and_count };

struct Settings {
    Level default_threshold = Level::warning;
    Delivery delivery = Delivery::background;
    QueueBytes queue_capacity{256 * 1024};
    WhenFull when_full = WhenFull::drop_and_count;
};

enum class FailureKind { capture, rendering, reporting, flushing };

struct Failure {
    FailureKind kind;
    std::exception_ptr cause;
    std::source_location source;
};

struct Statistics {
    EventCount accepted;
    EventCount delivered;
    EventCount dropped;
    EventCount failed;
};

struct Metadata {
    std::string_view category;
    std::string_view event;
    Level level;
    std::chrono::system_clock::time_point timestamp;
    std::thread::id thread;
    std::source_location source;
};

struct RenderedField {
    std::string name;
    std::string value;
};

// Views refer to the owned event and are valid only during reporter.report().
struct RenderedEvent {
    Metadata metadata;
    std::vector<RenderedField> fields;
};

} // namespace gyldan::log
