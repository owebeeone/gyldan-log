#include "common.h"

void sample(Handle &logger) {
    GYLDAN_LOG_DEBUG(logger, "checked.disabled", "number", 7, "text", "hello");
}

int main() {}
