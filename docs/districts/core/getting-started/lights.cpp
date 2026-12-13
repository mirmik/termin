// Sweep the two projections, three focus planes and every drag in the article.
#include <termin/camera/orbit_camera.hpp>

#include <array>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <stdexcept>

int main() try {
    using namespace termin;
    const Rect2 view{0.0, 0.0, 800.0, 400.0};
    const std::array<Vec3, 3> lights{{{0, 5, 1}, {0, 10, 4}, {0, 20, 12}}};
    std::cout << "ortho,depth,dx,eye_x,buoy_x,buoy_y,boat_x,boat_y,tower_x,tower_y\n"
              << std::setprecision(17);
    for (bool ortho : {false, true}) {
        for (const Vec3& light : lights) {
            OrbitCamera camera;
            camera.azimuth = camera.elevation = 0;
            camera.target = {0, light.y, 4};
            camera.distance = light.y;
            camera.fov_y = std::numbers::pi / 2;
            camera.projection_type = ortho ? CameraProjection::Orthographic : CameraProjection::Perspective;
            camera.ortho_size = 10;
            const auto initial = camera.try_project_world_point(light, view);
            if (!initial)
                throw std::runtime_error("Cannot project initial point");
            const auto drag = camera.begin_pan(initial->screen, view);
            if (!drag || (drag->grabbed_point() - light).norm() > 1e-8)
                throw std::runtime_error("Focus plane did not pass through the light");
            for (int dx = -80; dx <= 80; ++dx) {
                if (!camera.pan(*drag, {initial->screen.x + dx, initial->screen.y}))
                    throw std::runtime_error("Cannot pan");
                std::cout << ortho << ',' << light.y << ',' << dx << ',' << camera.eye().x;
                for (const auto& point : lights) {
                    const auto p = camera.try_project_world_point(point, view);
                    if (!p)
                        throw std::runtime_error("Cannot project light");
                    std::cout << ',' << p->screen.x << ',' << p->screen.y;
                }
                std::cout << '\n';
            }
        }
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << "lights: " << error.what() << '\n';
    return 1;
}
