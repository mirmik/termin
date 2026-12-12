#include <termin/physics_qopt/contact_friction.hpp>

#include <cmath>
#include <iomanip>
#include <iostream>
#include <numbers>

using namespace termin::physics_qopt;

int main() {
    using M = ConstDenseMatrixView;
    const double mass[] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const double normal[] = {0, 0, 1}, tangents[] = {1, 0, 0, 0, 1, 0};
    const std::size_t row[] = {0};
    const double minimum = 0, support = 1, mu = 0.5;
    const auto n = M::row_major(normal, 1, 3);
    std::cout << std::setprecision(16);
    for (std::size_t sides : {4U, 6U, 8U, 12U}) {
        for (int degree = 0; degree <= 90; ++degree) {
            const double angle = degree * std::numbers::pi / 180;
            for (int speed = 0; speed <= 65; ++speed) {
                const double incoming[] = {-speed * 0.01 * std::cos(angle),
                                           -speed * 0.01 * std::sin(angle), 0};
                double v[3]{}, impulse[2]{}, load{}, work{};
                const auto result = solve_contact_friction(
                    {M::row_major(mass, 3, 3), M::row_major(nullptr, 0, 3), {incoming, 3},
                     n, {&minimum, 1}, n, row, M::row_major(tangents, 2, 3),
                     {&support, 1}, {&mu, 1}},
                    {{v, 3}, {impulse, 2}, {&load, 1}, {&work, 1}},
                    {.cone_facets = sides});
                if (result.status != QpStatus::Optimal) {
                    std::cerr << "Failure at " << sides << ' ' << degree << ' ' << speed
                              << ": " << qp_diagnostic_name(result.diagnostic) << '\n';
                    return 1;
                }
                std::cout << sides << ' ' << degree << ' ' << speed << ' '
                          << impulse[0] << ' ' << impulse[1] << ' ' << std::hypot(v[0], v[1])
                          << ' ' << load << ' ' << work << '\n';
            }
        }
    }
}
