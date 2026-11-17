#pragma once

#include <memory>
#include <set>
#include <utility>
#include <vector>

#include "detail/record.h"

namespace gyldan::log {
namespace detail {
class FieldBatch {
  public:
    virtual ~FieldBatch() = default;
    virtual void append(std::vector<RenderedField> &output) const = 0;
    virtual std::size_t charge() const = 0;
    virtual void names(std::vector<std::string_view> &output) const = 0;
};

template <class Fields> class TypedFieldBatch final : public FieldBatch {
    Fields fields_;

  public:
    explicit TypedFieldBatch(Fields fields) : fields_(std::move(fields)) {}

    void append(std::vector<RenderedField> &output) const override {
        std::apply([&](const auto &...field) { (output.push_back(field.render()), ...); }, fields_);
    }

    std::size_t charge() const override {
        auto result = sizeof(*this);
        std::apply(
            [&](const auto &...field) { ((result = charged_sum(result, field.charge())), ...); },
            fields_);
        return result;
    }

    void names(std::vector<std::string_view> &output) const override {
        std::apply([&](const auto &...field) { (output.push_back(field.name), ...); }, fields_);
    }
};
} // namespace detail

// Producer-local builder. add() owns its values immediately; neither this
// builder nor a reference to it may escape the description callback.
class RecordBuilder {
    std::vector<std::unique_ptr<detail::FieldBatch>> batches_;

  public:
    RecordBuilder() = default;
    RecordBuilder(RecordBuilder &&) noexcept = default;
    RecordBuilder &operator=(RecordBuilder &&) noexcept = default;
    RecordBuilder(const RecordBuilder &) = delete;
    RecordBuilder &operator=(const RecordBuilder &) = delete;

    template <class... Args> void add(Args &&...arguments) {
        static_assert(sizeof...(Args) % 2 == 0, "logging arguments must alternate name and value");
        auto fields =
            detail::capture_fields(std::forward_as_tuple(std::forward<Args>(arguments)...),
                                   std::make_index_sequence<sizeof...(Args) / 2>{});
        batches_.push_back(
            std::make_unique<detail::TypedFieldBatch<decltype(fields)>>(std::move(fields)));
    }

    void validate() const {
        std::vector<std::string_view> names;
        for (const auto &batch : batches_) {
            batch->names(names);
        }
        std::set<std::string_view> seen;
        for (const auto name : names) {
            if (!seen.insert(name).second) {
                throw std::invalid_argument("duplicate logging field name");
            }
        }
    }

    void append_to(std::vector<RenderedField> &output) const {
        for (const auto &batch : batches_) {
            batch->append(output);
        }
    }

    std::size_t charge() const {
        auto result = sizeof(*this);
        for (const auto &batch : batches_) {
            result = detail::charged_sum(result, sizeof(batch));
            result = detail::charged_sum(result, batch->charge());
        }
        return result;
    }
};

namespace detail {
class DescribedRecord final : public Record {
    RecordBuilder fields_;

  public:
    DescribedRecord(std::shared_ptr<Category> category, Level level, std::source_location source,
                    std::string event, RecordBuilder fields)
        : Record(std::move(category), level, source, std::move(event)), fields_(std::move(fields)) {
    }

    RenderedEvent render() const override {
        RenderedEvent result{metadata(), {}};
        fields_.append_to(result.fields);
        return result;
    }

    std::size_t charge() const override {
        return charged_sum(charged_sum(sizeof(*this), name_bytes()), fields_.charge());
    }
};
} // namespace detail
} // namespace gyldan::log
