#pragma once

#include <array>
#include <atomic>
#include <limits>
#include <memory>
#include <tuple>
#include <utility>

#include "../capture.h"
#include "../types.h"

namespace gyldan::log::detail {

struct Category {
    std::string name;
    std::atomic<Level> threshold;

    Category(std::string text, Level level) : name(std::move(text)), threshold(level) {}
};

inline std::size_t charged_sum(std::size_t left, std::size_t right) noexcept {
    constexpr auto limit = std::numeric_limits<std::size_t>::max();
    return right > limit - left ? limit : left + right;
}

template <class Name> std::string capture_name(Name &&value) {
    static_assert(std::convertible_to<Name, std::string_view>,
                  "logging field names must be strings");
    if constexpr (std::is_pointer_v<std::remove_cvref_t<Name>>) {
        if (value == nullptr) {
            throw std::invalid_argument("logging name is null");
        }
    }
    const std::string_view view{std::forward<Name>(value)};
    if (view.empty()) {
        throw std::invalid_argument("logging names must be nonempty");
    }
    return std::string{view};
}

template <class Policy> struct OwnedField {
    std::string name;
    typename Policy::stored_type value;

    std::size_t charge() const {
        return charged_sum(name.size(), Policy::bytes(value));
    }

    RenderedField render() const {
        std::string rendered;
        Render<typename Policy::stored_type>::append(rendered, value);
        return {name, std::move(rendered)};
    }
};

template <class Name, class Value> auto capture_field(Name &&name, Value &&value) {
    static_assert(Capturable<Value>, "logging value needs an owned Capture<T> policy");
    using Policy = Capture<std::remove_cvref_t<Value>>;
    static_assert(std::is_nothrow_destructible_v<typename Policy::stored_type>,
                  "logging snapshots need nonthrowing destruction");
    static_assert(Renderable<typename Policy::stored_type>,
                  "logging captured value needs a Render<T> policy");
    return OwnedField<Policy>{capture_name(std::forward<Name>(name)),
                              Policy::take(std::forward<Value>(value))};
}

template <class Tuple, std::size_t... I>
auto capture_fields(Tuple &&inputs, std::index_sequence<I...>) {
    auto result = std::tuple{capture_field(std::get<I * 2>(std::forward<Tuple>(inputs)),
                                           std::get<I * 2 + 1>(std::forward<Tuple>(inputs)))...};
    std::apply(
        [](const auto &...field) {
            const std::array<std::string_view, sizeof...(field)> names{field.name...};
            for (std::size_t i = 0; i < names.size(); ++i) {
                for (std::size_t j = 0; j < i; ++j) {
                    if (names[i] == names[j]) {
                        throw std::invalid_argument("duplicate logging field name");
                    }
                }
            }
        },
        result);
    return result;
}

// One type-erasure boundary for heterogeneous owned records in the queue. These
// are ordinary C++ objects: construction/destruction preserves strings and owners.
class Record {
    std::shared_ptr<Category> category_;
    std::string event_;
    Level level_;
    std::chrono::system_clock::time_point timestamp_ = std::chrono::system_clock::now();
    std::thread::id thread_ = std::this_thread::get_id();
    std::source_location source_;

  protected:
    Metadata metadata() const noexcept {
        return {category_->name, event_, level_, timestamp_, thread_, source_};
    }

    std::size_t name_bytes() const noexcept {
        return event_.size();
    }

  public:
    Record(std::shared_ptr<Category> category, Level level, std::source_location source,
           std::string event)
        : category_(std::move(category)), event_(std::move(event)), level_(level), source_(source) {
    }

    virtual ~Record() = default;
    Record(const Record &) = delete;
    Record &operator=(const Record &) = delete;
    virtual RenderedEvent render() const = 0;
    virtual std::size_t charge() const = 0;

    std::source_location source() const noexcept {
        return source_;
    }
};

template <class Fields> class TypedRecord final : public Record {
    Fields fields_;

  public:
    TypedRecord(std::shared_ptr<Category> category, Level level, std::source_location source,
                std::string event, Fields fields)
        : Record(std::move(category), level, source, std::move(event)), fields_(std::move(fields)) {
    }

    RenderedEvent render() const override {
        RenderedEvent result{metadata(), {}};
        result.fields.reserve(std::tuple_size_v<Fields>);
        std::apply([&](const auto &...field) { (result.fields.push_back(field.render()), ...); },
                   fields_);
        return result;
    }

    std::size_t charge() const override {
        auto result = charged_sum(sizeof(*this), name_bytes());
        std::apply(
            [&](const auto &...field) { ((result = charged_sum(result, field.charge())), ...); },
            fields_);
        return result;
    }
};

template <class... Args>
auto make_record(std::shared_ptr<Category> category, Level level, std::source_location source,
                 std::string_view event, Args &&...arguments) {
    static_assert(sizeof...(Args) % 2 == 0, "logging arguments must alternate name and value");
    auto fields = capture_fields(std::forward_as_tuple(std::forward<Args>(arguments)...),
                                 std::make_index_sequence<sizeof...(Args) / 2>{});
    return std::make_unique<TypedRecord<decltype(fields)>>(std::move(category), level, source,
                                                           capture_name(event), std::move(fields));
}

} // namespace gyldan::log::detail
