#pragma once

#include <termin/entity/entity.hpp>
#include <termin/geom/vec3.hpp>

namespace termin {
    class ColliderComponent;

    namespace physics_fem::test {
        void register_test_component_types();
        ColliderComponent* add_sphere_collider(Entity parent, const char* name, Vec3 local_position);
    }
}
