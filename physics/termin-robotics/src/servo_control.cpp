#include <termin/robotics/servo_control.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <termin/qopt/equality_qp.hpp>

namespace termin::robotics {
    namespace {
        using qopt::ConstDenseMatrixView;
        using qopt::DenseMatrixView;

        bool solve_mass(const std::vector<double>& mass, const std::vector<double>& gradients,
                        std::size_t n, std::size_t columns, std::vector<double>& response) {
            response.resize(n * columns);
            const auto result = qopt::solve_homogeneous_equality_qp_batch(
                ConstDenseMatrixView::row_major(mass.data(), n, n),
                ConstDenseMatrixView::row_major(nullptr, 0, n),
                ConstDenseMatrixView::row_major(gradients.data(), n, columns),
                DenseMatrixView::row_major(response.data(), n, columns),
                DenseMatrixView::row_major(nullptr, 0, columns));
            if (result.status != qopt::QpStatus::Optimal) {
                std::fprintf(stderr, "[termin-robotics] servo acceleration solve failed: %s\n",
                             qopt::qp_diagnostic_name(result.diagnostic).data());
                return false;
            }
            return true;
        }

        // If a limit binds, clipping the unconstrained result would give the
        // wrong acceleration on every coupled joint. Solve for bounded efforts
        // t together. With D = h Kd / 2 and a = a_fixed + H t, the box QP
        // gradient H t + a_fixed + (t - u) / D gives exactly the conditions
        // t = clamp(u - D a). H is the motor block of the inverse mass matrix.
        bool bounded_acceleration(const std::vector<double>& mass, const std::vector<double>& bias,
                                  std::span<const ServoChannel3D> channels, double half_step,
                                  std::vector<double>& acceleration) {
            const std::size_t n = bias.size();
            std::vector<ServoChannel3D> controlled;
            std::vector<double> fixed = bias;
            for (const auto& channel : channels) {
                if (channel.velocity_gain > 0 && channel.effort_limit > 0) {
                    controlled.push_back(channel);
                } else {
                    fixed[channel.dof_index] -= std::clamp(channel.effort, -channel.effort_limit, channel.effort_limit);
                }
            }

            const std::size_t m = controlled.size();
            const std::size_t cols = m + 1;
            std::vector<double> gradients(n * cols), response;
            for (std::size_t i = 0; i < n; ++i) {
                gradients[i * cols] = fixed[i];
            }
            for (std::size_t j = 0; j < m; ++j) {
                gradients[controlled[j].dof_index * cols + j + 1] = -1.0;
            }
            if (!solve_mass(mass, gradients, n, cols, response)) {
                return false;
            }

            std::vector<double> hessian(m * m), gradient(m), lower(m), upper(m);
            for (std::size_t i = 0; i < m; ++i) {
                const auto& channel = controlled[i];
                const std::size_t row = channel.dof_index * cols;
                const double inverse_damping = 1.0 / (half_step * channel.velocity_gain);
                std::copy_n(response.data() + row + 1, m, hessian.data() + i * m);
                hessian[i * m + i] += inverse_damping;
                gradient[i] = response[row] - channel.effort * inverse_damping;
                lower[i] = -channel.effort_limit;
                upper[i] = channel.effort_limit;
            }

            std::vector<double> efforts(m), lower_dual(m), upper_dual(m);
            const auto result = qopt::solve_active_set_qp(
                {.hessian = ConstDenseMatrixView::row_major(hessian.data(), m, m),
                 .gradient = {gradient.data(), m, 1},
                 .equalities = ConstDenseMatrixView::row_major(nullptr, 0, m),
                 .inequalities = ConstDenseMatrixView::row_major(nullptr, 0, m),
                 .lower_bounds = {lower.data(), m, 1},
                 .upper_bounds = {upper.data(), m, 1}},
                {.primal = {efforts.data(), m, 1},
                 .lower_bound_dual = {lower_dual.data(), m, 1},
                 .upper_bound_dual = {upper_dual.data(), m, 1}});
            if (result.status != qopt::QpStatus::Optimal) {
                std::fprintf(stderr, "[termin-robotics] bounded servo solve failed: %s\n",
                             qopt::qp_diagnostic_name(result.diagnostic).data());
                return false;
            }
            for (std::size_t i = 0; i < n; ++i) {
                acceleration[i] = response[i * cols];
                for (std::size_t j = 0; j < m; ++j) {
                    acceleration[i] += response[i * cols + j + 1] * efforts[j];
                }
            }
            return true;
        }
    } // namespace

    bool predict_servo_efforts(const Articulation3D& articulation, Vec3 gravity_world, double time_step,
                               std::span<const ServoChannel3D> channels, std::vector<double>& commands,
                               std::span<const ServoObservation3D> previous) {
        const std::size_t n = articulation.dof_count();
        if (!std::isfinite(time_step) || time_step <= 0.0 || !gravity_world.is_finite() ||
            (!previous.empty() && previous.size() != channels.size())) {
            std::fprintf(stderr, "[termin-robotics] invalid servo step, gravity or observation count\n");
            return false;
        }
        for (const auto& observation : previous) {
            if (!std::isfinite(observation.applied_effort) || !std::isfinite(observation.acceleration)) {
                std::fprintf(stderr, "[termin-robotics] invalid servo observation\n");
                return false;
            }
        }
        bool predict = false;
        std::vector<bool> used(n);
        for (const auto& channel : channels) {
            if (channel.dof_index >= n || used[channel.dof_index] ||
                (articulation.has_floating_base() && channel.dof_index < 6) ||
                !std::isfinite(channel.effort) || !std::isfinite(channel.effort_limit) || channel.effort_limit < 0 ||
                !std::isfinite(channel.velocity_gain) || channel.velocity_gain < 0) {
                std::fprintf(stderr, "[termin-robotics] invalid servo channel %zu\n", channel.dof_index);
                return false;
            }
            used[channel.dof_index] = true;
            predict |= channel.velocity_gain > 0.0 && channel.effort_limit > 0.0;
        }
        commands.resize(channels.size());
        if (!predict) {
            for (std::size_t i = 0; i < channels.size(); ++i) {
                commands[i] = channels[i].effort;
            }
            return true;
        }

        std::vector<double> mass, bias(n), acceleration(n);
        if (!articulation.mass_matrix(mass)) {
            std::fprintf(stderr, "[termin-robotics] failed to compute servo inertia\n");
            return false;
        }
        if (previous.empty()) {
            if (!articulation.inverse_dynamics(articulation.generalized_velocity(), acceleration, gravity_world, bias)) {
                std::fprintf(stderr, "[termin-robotics] failed to compute initial servo bias\n");
                return false;
            }
        } else {
            // Estimate acceleration as a_prev + inv(M) (t - t_prev). Only
            // controlled rows of a_prev are observed by velocity feedback.
            // Unobserved rows can be set to zero before multiplication by M.
            for (std::size_t j = 0; j < channels.size(); ++j) {
                const auto dof = channels[j].dof_index;
                bias[dof] += previous[j].applied_effort;
                if (channels[j].velocity_gain > 0) {
                    for (std::size_t i = 0; i < n; ++i) {
                        bias[i] -= mass[i * n + dof] * previous[j].acceleration;
                    }
                }
            }
        }

        // Free channels satisfy (M + D) a = u - bias. This is the common
        // case and takes one positive-definite solve, including the free base.
        const double half_step = time_step * 0.5;
        auto damped_mass = mass;
        auto gradient = bias;
        for (const auto& channel : channels) {
            const std::size_t i = channel.dof_index;
            if (channel.velocity_gain > 0 && channel.effort_limit > 0) {
                damped_mass[i * n + i] += half_step * channel.velocity_gain;
                gradient[i] -= channel.effort;
            } else {
                gradient[i] -= std::clamp(channel.effort, -channel.effort_limit, channel.effort_limit);
            }
        }
        if (!solve_mass(damped_mass, gradient, n, 1, acceleration)) {
            return false;
        }
        const auto command = [&](const ServoChannel3D& channel) {
            return channel.effort - half_step * channel.velocity_gain * acceleration[channel.dof_index];
        };
        const bool saturated = std::any_of(channels.begin(), channels.end(), [&](const ServoChannel3D& channel) {
            return channel.velocity_gain > 0 && channel.effort_limit > 0 &&
                   std::abs(command(channel)) > channel.effort_limit;
        });
        if (saturated && !bounded_acceleration(mass, bias, channels, half_step, acceleration)) {
            return false;
        }
        std::transform(channels.begin(), channels.end(), commands.begin(), command);
        if (!std::all_of(commands.begin(), commands.end(), [](double value) { return std::isfinite(value); })) {
            std::fprintf(stderr, "[termin-robotics] non-finite servo command\n");
            return false;
        }
        return true;
    }
} // namespace termin::robotics
