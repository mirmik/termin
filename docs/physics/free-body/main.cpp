#include <termin/physics_world/backend.hpp>
#include <termin/physics_world_qopt/register.hpp>
#include <cstdio>

int main() {
    using namespace termin;
    using namespace termin::physics_world;
    if (!physics_world_qopt::register_backend()) {
        std::fprintf(stderr, "Cannot register termin.qopt\n");
        return 1;
    }
    auto world = acquire_world_backend(physics_world_qopt::backend_id);
    if (!world || !world->configure({})) {
        std::fprintf(stderr, "Cannot create world\n");
        return 1;
    }
    BodyState initial;
    initial.pose.lin = {0, 0, 3};
    auto id = world->add_body(SpatialInertia3{}, initial, {0, 0, -10}, "Weight");
    if (!id || !world->finalize(nullptr) || !world->set_contacts({}, {}) || !world->step(0.1)) {
        std::fprintf(stderr, "Cannot advance free body\n");
        return 1;
    }
    const auto state = world->body_state(id);
    std::printf("%zu %.3f %.3f\n", id.value, state.pose.lin.z, state.velocity_local.lin.z);
}
