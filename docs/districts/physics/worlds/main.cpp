#include <termin/physics_world/backend.hpp>
#include <termin/physics_world_qopt/register.hpp>

#include <iostream>

int main() {
    namespace world = termin::physics_world;
    namespace qopt = termin::physics_world_qopt;
    if (!qopt::register_backend()) {
        std::cerr << "Cannot register " << qopt::backend_id << '\n';
        return 1;
    }
    const auto a = world::acquire_world_backend(qopt::backend_id);
    const auto b = world::acquire_world_backend(qopt::backend_id);
    if (!a || !b || a == b) {
        std::cerr << "Expected two independent worlds\n";
        return 2;
    }
    std::cout << qopt::backend_id << " scene contacts: " << std::boolalpha
              << a->uses_scene_contacts() << ' ' << b->uses_scene_contacts() << '\n';
}
