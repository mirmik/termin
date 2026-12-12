#include "glint.h"

#include <stdio.h>
#include <tcbase/tc_version.h>

int main(void) {
    const tc_vec3 eye = tc_vec3_new(-3.46, 6.50, 5.13);
    const tc_vec3 lamp = tc_vec3_new(1.05, 0.95, 1.45);
    tc_vec3 point;
    if (!glint(eye, lamp, -0.60, &point)) {
        fputs("No reflection\n", stderr);
        return 1;
    }
    printf("Core %s  (%.9f, %.9f, %.9f)\n", tc_version(), point.x, point.y, point.z);
    if (fabs(point.x + 0.138367609) > 1e-9 || fabs(point.y - 2.412403599) > 1e-9
        || point.z != -0.60) {
        fputs("Unexpected coordinates\n", stderr);
        return 2;
    }
    const tc_vec3 saved = point;
    if (glint(eye, lamp, lamp.z, &point) || point.x != saved.x
        || point.y != saved.y || point.z != saved.z) {
        fputs("Point on the water did not preserve the output\n", stderr);
        return 3;
    }
    return 0;
}
