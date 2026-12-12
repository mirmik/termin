#ifndef PORT_GLINT_H
#define PORT_GLINT_H

#include <geom/tc_vec3.h>

#ifdef __cplusplus
extern "C" {
#endif

// Both points must be above the same horizontal plane.
// On failure the output is left untouched.
bool glint(tc_vec3 eye, tc_vec3 lamp, double level, tc_vec3* point);

#ifdef __cplusplus
}
#endif

#endif
