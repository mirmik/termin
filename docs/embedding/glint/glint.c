#include "glint.h"

bool glint(tc_vec3 eye, tc_vec3 lamp, double level, tc_vec3* point) {
    if (!point || !tc_vec3_is_finite(eye) || !tc_vec3_is_finite(lamp)
        || !isfinite(level) || eye.z <= level || lamp.z <= level) {
        return false;
    }
    const double a = eye.z - level;
    const double b = lamp.z - level;
    if (!isfinite(a + b)) {
        return false;
    }

    tc_vec3 p = tc_vec3_lerp(eye, lamp, a / (a + b));
    p.z = level;
    *point = p;
    return true;
}
