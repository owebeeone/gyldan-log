#pragma once

#include <concepts>
#include <exception>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

#include "capture.h"
#include "types.h"

namespace gyldan::log {

namespace detail {
inline void quoted(std::string &output, std::string_view text) {
    constexpr std::string_view hex = "0123456789abcdef";
    constexpr unsigned control_limit = 32;
    constexpr unsigned nibble_bits = 4;
    constexpr unsigned nibble_mask = 15;
    output.push_back('"');
    for (const char character : text) {
        const auto byte = static_cast<unsigned char>(character);
        switch (character) {
        case '"':
            output.append("\\\"");
            break;
        case '\\':
            output.append("\\\\");
            break;
        case '\n':
            output.append("\\n");
            break;
        case '\r':
            output.append("\\r");
            break;
        case '\t':
            output.append("\\t");
            break;
        default:
            if (byte < control_limit) {
                output.append("\\u00");
                output.push_back(hex[byte >> nibble_bits]);
                output.push_back(hex[byte & nibble_mask]);
            } else {
                output.push_back(character);
            }
            break;
        }
    }
    output.push_back('"');
}

inline std::string thread_text(std::thread::id thread) {
    std::ostringstream output;
    output << thread;
    return output.str();
}

inline auto epoch_micros(const Metadata &metadata) {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               metadata.timestamp.time_since_epoch())
        .count();
}
} // namespace detail

struct TextFormatter {
    std::string format(const RenderedEvent &event) const {
        std::string output;
        output.append(name(event.metadata.level));
        output.push_back(' ');
        detail::quoted(output, event.metadata.category);
        output.push_back(' ');
        detail::quoted(output, event.metadata.event);
        output.append(" timestamp_us=");
        Render<decltype(detail::epoch_micros(event.metadata))>::append(
            output, detail::epoch_micros(event.metadata));
        output.append(" thread=");
        output.append(detail::thread_text(event.metadata.thread));
        output.append(" source=");
        detail::quoted(output, event.metadata.source.file_name());
        output.push_back(':');
        Render<decltype(event.metadata.source.line())>::append(output,
                                                               event.metadata.source.line());
        output.append(" function=");
        detail::quoted(output, event.metadata.source.function_name());
        for (const auto &field : event.fields) {
            output.push_back(' ');
            detail::quoted(output, field.name);
            output.push_back('=');
            detail::quoted(output, field.value);
        }
        output.push_back('\n');
        return output;
    }
};

// Application fields have their own object, avoiding collisions with metadata.
// Values are rendered strings, including numbers; this is not a typed wire format.
struct JsonFormatter {
    std::string format(const RenderedEvent &event) const {
        std::string output{"{\"level\":"};
        detail::quoted(output, name(event.metadata.level));
        output.append(",\"category\":");
        detail::quoted(output, event.metadata.category);
        output.append(",\"event\":");
        detail::quoted(output, event.metadata.event);
        output.append(",\"timestamp_us\":");
        Render<decltype(detail::epoch_micros(event.metadata))>::append(
            output, detail::epoch_micros(event.metadata));
        output.append(",\"thread\":");
        detail::quoted(output, detail::thread_text(event.metadata.thread));
        output.append(",\"file\":");
        detail::quoted(output, event.metadata.source.file_name());
        output.append(",\"line\":");
        Render<decltype(event.metadata.source.line())>::append(output,
                                                               event.metadata.source.line());
        output.append(",\"function\":");
        detail::quoted(output, event.metadata.source.function_name());
        output.append(",\"fields\":{");
        bool first = true;
        for (const auto &field : event.fields) {
            if (!first) {
                output.push_back(',');
            }
            first = false;
            detail::quoted(output, field.name);
            output.push_back(':');
            detail::quoted(output, field.value);
        }
        output.append("}}\n");
        return output;
    }
};

class StreamSink {
    std::ostream *output_;

  public:
    explicit StreamSink(std::ostream &output) noexcept : output_(&output) {}

    void write(std::string_view text) {
        output_->write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!*output_) {
            throw std::runtime_error("logging stream write failed");
        }
    }

    void flush() {
        output_->flush();
        if (!*output_) {
            throw std::runtime_error("logging stream flush failed");
        }
    }
};

template <class Sink, class Formatter = TextFormatter> class Reporter {
    Sink sink_;
    Formatter formatter_;

  public:
    explicit Reporter(Sink sink, Formatter formatter = {})
        : sink_(std::move(sink)), formatter_(std::move(formatter)) {}

    void report(const RenderedEvent &event) {
        sink_.write(formatter_.format(event));
    }

    void flush() {
        sink_.flush();
    }
};

using TextReporter = Reporter<StreamSink, TextFormatter>;
using JsonReporter = Reporter<StreamSink, JsonFormatter>;

template <class... Reporters> class FanoutReporter {
    std::tuple<Reporters...> reporters_;

    template <class Operation> void each(Operation operation) {
        std::exception_ptr failure;
        std::apply(
            [&](auto &...reporter) {
                const auto invoke = [&](auto &selected) {
                    try {
                        operation(selected);
                    } catch (...) {
                        failure = std::current_exception();
                    }
                };
                (invoke(reporter), ...);
            },
            reporters_);
        if (failure) {
            std::rethrow_exception(failure);
        }
    }

  public:
    explicit FanoutReporter(Reporters... reporters) : reporters_(std::move(reporters)...) {}

    void report(const RenderedEvent &event) {
        each([&](auto &reporter) { reporter.report(event); });
    }

    void flush() {
        each([](auto &reporter) { reporter.flush(); });
    }
};

template <class T>
concept EventReporter = requires(T &reporter, const RenderedEvent &event) {
    { reporter.report(event) } -> std::same_as<void>;
    { reporter.flush() } -> std::same_as<void>;
};

} // namespace gyldan::log
