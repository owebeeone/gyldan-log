#include "common.h"

struct Unknown {};

void sample(Handle &logger) {
    GYLDAN_LOG_DEBUG(logger, "checked.disabled", "unsupported", Unknown{});
}

int main() {}
