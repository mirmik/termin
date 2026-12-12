#include <Python.h>
#include <termin/python_host/python_host.hpp>

#include <filesystem>
#include <iostream>

namespace host = termin::python_host;
namespace fs = std::filesystem;

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: port_host <SDK root> <directory containing harbor>\n";
        return 2;
    }
    host::Config config;
    config.host_name = "Port";
    config.home = fs::absolute(argv[1]);
#ifdef _WIN32
    config.home /= "python";
#endif
    config.argv = {argv[0], fs::absolute(argv[2]).string()};
    const host::InitResult result = host::initialize(config);
    if (!result.ok) {
        if (!result.exit_requested) {
            std::cerr << result.error << '\n';
        }
        return result.exit_code;
    }

    std::cout << host::runtime_abi().describe() << std::endl;
    const int status = PyRun_SimpleString(R"PY(
import sys
sys.path.insert(0, sys.argv[1])
import harbor
from termin.geombase import Vec3
eye = Vec3(-3.46, 6.50, 5.13)
lamp = Vec3(1.05, 0.95, 1.45)
p = harbor.glint(eye, lamp, -0.60)
assert type(p) is Vec3
assert abs(p.x + 0.138367609) < 1e-9 and abs(p.y - 2.412403599) < 1e-9
assert p.z == -0.60
print(f"Port  ({p.x:.9f}, {p.y:.9f}, {p.z:.9f})")
)PY");
    const int closed = host::finalize();
    if (closed != 0) {
        std::cerr << "Python finalization failed with code " << closed << '\n';
    }
    return status == 0 && closed == 0 ? 0 : 1;
}
