#include "glint.h"

#include <nanobind/nanobind.h>
#include <termin/geom/vec3.hpp>

namespace nb = nanobind;
using termin::Vec3;

NB_MODULE(harbor, m) {
    nb::module_::import_("termin.geombase");
    m.def("glint", [](const Vec3& eye, const Vec3& lamp, double level) {
        Vec3 point;
        if (!glint(eye, lamp, level, &point)) {
            throw nb::value_error("expected finite points above the water and finite total height");
        }
        return point;
    }, nb::arg("eye"), nb::arg("lamp"), nb::arg("level"));
}
