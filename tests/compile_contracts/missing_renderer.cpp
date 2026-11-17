#include "common.h"

struct MissingRenderer {};

namespace gyldan::log {
template <> struct Capture<MissingRenderer> {
    using stored_type = MissingRenderer;

    static stored_type take(MissingRenderer value) {
        return value;
    }

    static std::size_t bytes(const stored_type &) noexcept {
        return sizeof(stored_type);
    }
};
} // namespace gyldan::log

void sample(Handle &logger) {
    GYLDAN_LOG_DEBUG(logger, "checked.disabled", "unsupported", MissingRenderer{});
}

int main() {}
