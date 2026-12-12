#include <termin/qopt/qopt.hpp>

#include <cmath>
#include <iostream>

using namespace termin::qopt;

int main() {
    const double h[] = {1, 0, 0, 1}, g[] = {-9, -3};
    const double a[] = {1, 1}, upper[] = {7, 6};
    double load = 12;
    double x[2]{}, lambda{}, mu[2]{};

    const auto H = ConstDenseMatrixView::row_major(h, 2, 2);
    const auto A = ConstDenseMatrixView::row_major(a, 1, 2);
    const EqualityQpProblemView free_load{H, {g, 2}, A, {&load, 1}};
    const ActiveSetQpProblemView limited{
        H, {g, 2}, A, {&load, 1}, ConstDenseMatrixView::row_major(nullptr, 0, 2), {}, {}, {upper, 2}
    };
    const ActiveSetQpSolutionView output{
        {x, 2}, {&lambda, 1}, {}, {}, {mu, 2}
    };

    auto report = [&](const QpSolveResult& r) {
        std::cout << qp_status_name(r.status) << " / " << qp_diagnostic_name(r.diagnostic)
                  << "   x = " << x[0] << " " << x[1] << '\n';
    };
    auto near = [](double a, double b) { return std::abs(a - b) < 1e-10; };

    auto result = solve_equality_qp(free_load, {{x, 2}, {&lambda, 1}});
    report(result);
    if (result.status != QpStatus::Optimal || !near(x[0], 9) || !near(x[1], 3)) {
        return 1;
    }

    result = solve_active_set_qp(limited, output);
    report(result);
    if (result.status != QpStatus::Optimal) {
        return 2;
    }
    std::cout << "lambda = " << lambda << "   mu = " << mu[0] << " " << mu[1] << '\n';
    if (!near(x[0], 7) || !near(x[1], 5) || !near(lambda, -2) ||
        !near(mu[0], 4) || !near(mu[1], 0)) {
        return 3;
    }

    const double left = x[0], right = x[1], reaction = lambda, first = mu[0], second = mu[1];
    load = 15;
    result = solve_active_set_qp(limited, output);
    report(result); // These are still the buffer contents from the previous load.
    if (result.status != QpStatus::Infeasible || x[0] != left || x[1] != right ||
        lambda != reaction || mu[0] != first || mu[1] != second) {
        return 4;
    }
}
