#include "common.h"

void sample(Handle &logger, gl::Level level) {
    GYLDAN_LOG(logger, level, "requires.constant", "number", 7);
}

int main() {}
