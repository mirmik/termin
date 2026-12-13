#include <fstream>
#include <iostream>

#include <tcbase/trent/json.h>
#include <termin/bootstrap/bootstrap.hpp>
#include <termin/entity/entity.hpp>
#include <termin/entity/unknown_component.hpp>
#include <termin/tc_scene.hpp>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: gate <output.json>\n";
        return 2;
    }
    termin::bootstrap::bootstrap_runtime();
    auto scene = termin::TcSceneRef::create("Gate");
    if (!scene.valid()) {
        std::cerr << "Cannot create Gate\n";
        termin::bootstrap::shutdown_runtime();
        return 1;
    }

    const auto data = nos::json::parse(R"({
        "entities": [{
            "name": "Door",
            "uuid": "8ae219aa-a6d8-4239-8aa5-fae2a18198ea",
            "components": [{"type": "TweenManagerComponent", "source_id": "door-slide", "data": {}}]
        }]
    })");
    scene.load_from_data(data);
    auto door = scene.find_entity_by_name("Door");
    int status = 0;
    if (!door.valid()) {
        std::cerr << "Cannot find Door\n";
        status = 2;
    } else if (auto* unknown = door.get_component_by_type_name("UnknownComponent")) {
        auto* placeholder = static_cast<termin::UnknownComponent*>(
            termin::CxxComponent::from_tc(unknown));
        std::cout << "UnknownComponent: " << placeholder->original_type << '\n';
    } else if (door.get_component_by_type_name("TweenManagerComponent")) {
        std::cout << "TweenManagerComponent\n";
    } else {
        std::cerr << "No manager or placeholder\n";
        status = 3;
    }
    if (status == 0) {
        std::ofstream output(argv[1]);
        output << scene.to_json_string() << '\n';
        output.close();
        if (!output) {
            std::cerr << "Cannot write " << argv[1] << '\n';
            status = 4;
        }
    }
    scene.destroy();
    termin::bootstrap::shutdown_runtime();
    return status;
}
