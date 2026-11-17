#include <gyldan_log.h>

gyldan::log::LevelSet levels_from_other_translation_unit() {
    return gyldan::log::DefaultBuild::enabled_levels;
}
