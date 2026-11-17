#include "common.h"

struct Owner {
    auto log_context() const {
        return [](auto &entry) { entry.add("missing.value"); };
    }
};

void sample(Handle &base) {
    auto logger = gl::with_context(base, std::make_shared<Owner>());
    GYLDAN_LOG_DEBUG(logger, "checked.disabled", "valid", 7);
}

int main() {}
