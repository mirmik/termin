#include <iostream>
#include <termin/runtime/runtime_package.hpp>
#include <termin/entity/entity.hpp>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: harbor <package directory>\n";
        return 2;
    }

    auto package = termin::runtime::load_runtime_package(argv[1]);
    if (package.ok) {
        for (const auto& item : package.scenes) {
            std::cout << (item.identity == package.entry_scene_identity ? "* " : "  ")
                      << item.identity << "  " << item.scene.entity_count() << '\n';
        }
        auto lamp = package.scene.find_entity_by_name("Beacon5");
        std::cout << "Beacon5: " << (lamp.valid() ? "present" : "absent") << '\n';
    } else {
        std::cerr << package.message << '\n';
    }

    const int status = package.ok ? 0 : 1;
    package.destroy();
    termin::bootstrap::shutdown_runtime();
    return status;
}
