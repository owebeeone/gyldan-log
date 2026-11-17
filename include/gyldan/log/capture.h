#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <concepts>
#include <cstddef>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace gyldan::log {

// Application specializations must return an owned, stable snapshot. Capturing
// an arbitrary copyable object is deliberately not assumed to be a deep copy.
template <class T> struct Capture;
template <class T> struct Render;

template <class T>
    requires(std::is_arithmetic_v<T> || std::is_enum_v<T>)
struct Capture<T> {
    using stored_type = T;

    static constexpr stored_type take(T value) noexcept {
        return value;
    }

    static constexpr std::size_t bytes(const T &) noexcept {
        return sizeof(T);
    }
};

template <> struct Capture<std::string> {
    using stored_type = std::string;

    static stored_type take(const std::string &value) {
        return value;
    }

    static stored_type take(std::string &&value) noexcept {
        return std::move(value);
    }

    static std::size_t bytes(const stored_type &value) noexcept {
        return value.size();
    }
};

template <> struct Capture<std::string_view> : Capture<std::string> {
    static stored_type take(std::string_view value) {
        return std::string{value};
    }
};

template <> struct Capture<const char *> : Capture<std::string> {
    static stored_type take(const char *value) {
        return value ? std::string{value} : std::string{"<null>"};
    }
};

template <> struct Capture<char *> : Capture<const char *> {};

template <std::size_t N> struct Capture<char[N]> : Capture<std::string> {
    static stored_type take(const char (&value)[N]) {
        return std::string{value, std::find(value, value + N, '\0')};
    }
};

template <std::size_t Extent> struct Capture<std::span<const std::byte, Extent>> {
    using stored_type = std::vector<std::byte>;

    static stored_type take(std::span<const std::byte, Extent> value) {
        return {value.begin(), value.end()};
    }

    static std::size_t bytes(const stored_type &value) noexcept {
        return value.size();
    }
};

template <std::size_t Extent>
struct Capture<std::span<std::byte, Extent>> : Capture<std::span<const std::byte, Extent>> {};

template <class T>
concept Capturable = requires(T &&value) {
    typename Capture<std::remove_cvref_t<T>>::stored_type;
    {
        Capture<std::remove_cvref_t<T>>::take(std::forward<T>(value))
    } -> std::same_as<typename Capture<std::remove_cvref_t<T>>::stored_type>;
};

template <class T>
concept Renderable = requires(std::string &output, const T &value) {
    { Render<T>::append(output, value) } -> std::same_as<void>;
};

template <class T>
    requires(std::integral<T> && !std::same_as<T, bool>)
struct Render<T> {
    static void append(std::string &output, T value) {
        constexpr std::size_t numeric_capacity = 128;
        std::array<char, numeric_capacity> buffer{};
        const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        if (result.ec != std::errc{}) {
            throw std::system_error(std::make_error_code(result.ec));
        }
        output.append(buffer.data(), result.ptr);
    }
};

template <> struct Render<bool> {
    static void append(std::string &output, bool value) {
        output += value ? "true" : "false";
    }
};

template <std::floating_point T> struct Render<T> {
    static void append(std::string &output, T value) {
        constexpr std::size_t numeric_capacity = 128;
        std::array<char, numeric_capacity> buffer{};
        const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        if (result.ec != std::errc{}) {
            throw std::system_error(std::make_error_code(result.ec));
        }
        output.append(buffer.data(), result.ptr);
    }
};

template <class T>
    requires std::is_enum_v<T>
struct Render<T> {
    static void append(std::string &output, T value) {
        Render<std::underlying_type_t<T>>::append(output,
                                                  static_cast<std::underlying_type_t<T>>(value));
    }
};

template <> struct Render<std::string> {
    static void append(std::string &output, const std::string &value) {
        output.append(value);
    }
};

template <> struct Render<std::vector<std::byte>> {
    static void append(std::string &output, const std::vector<std::byte> &value) {
        constexpr std::string_view digits = "0123456789abcdef";
        constexpr unsigned nibble_bits = 4;
        constexpr unsigned nibble_mask = 15;
        for (const auto byte : value) {
            const auto number = std::to_integer<unsigned>(byte);
            output.push_back(digits[number >> nibble_bits]);
            output.push_back(digits[number & nibble_mask]);
        }
    }
};

// The caller promises immutable contents through every alias. shared_ptr<const T>
// alone cannot establish that promise. Retention is explicit, never inferred.
template <class T> class Immutable {
    std::shared_ptr<const T> value_;

  public:
    explicit Immutable(std::shared_ptr<const T> value) : value_(std::move(value)) {
        if (!value_) {
            throw std::invalid_argument("cannot retain a null immutable value");
        }
    }

    const T &value() const noexcept {
        return *value_;
    }
};

template <class T> struct Capture<Immutable<T>> {
    using stored_type = Immutable<T>;

    static stored_type take(stored_type value) noexcept {
        return value;
    }

    static constexpr std::size_t bytes(const stored_type &) noexcept {
        return sizeof(stored_type);
    }
};

template <class T>
    requires Renderable<T>
struct Render<Immutable<T>> {
    static void append(std::string &output, const Immutable<T> &value) {
        Render<T>::append(output, value.value());
    }
};

} // namespace gyldan::log
