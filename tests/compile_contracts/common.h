#pragma once
#include <gyldan_log.h>
namespace gl = gyldan::log;

struct Disabled {
    static constexpr auto enabled_levels = gl::LevelSet{};
};

using Handle = gl::Logger<Disabled>;
