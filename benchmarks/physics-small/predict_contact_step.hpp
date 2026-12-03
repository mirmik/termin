// Optional MuJoCo 3.15 fixed-step contact experiment.
#pragma once
#include "predict_contact_sweep.hpp"

#include <functional>

namespace predict_contact {

    class Step {
    public:
        explicit Step(const mjModel* model);
        // Called after free acceleration, before mj_fwdConstraint. Requires the current
        // configuration's full mass factor, collision result and constraint Jacobian.
        void prepare(mjData* data);
        int hit_count() const;
        double fraction(int i) const;
        void advance(mjData* data);

    private:
        const mjModel* model_;
        Sweep sweep_;
        std::vector<double> end_velocity_;
        std::vector<double> normal_velocity_;
        std::vector<double> fractions_;
        std::vector<std::array<int, 2>> previous_pairs_, next_pairs_;
        std::vector<int> arrival_indices_;
        const mjData* previous_data_ = nullptr;
        double next_time_ = 0;
    };

    struct ContactForce {
        int geom1, geom2;
        double world[3]; // Force on geom2.
    };

    struct Phase {
        double start, duration;
        int first_force, force_count;
        int grouped_hits; // Predicted arrivals at the end of this phase.
    };

    class CompliantStep {
    public:
        static constexpr int max_splits = 4;

        // The benchmark advances this model serially. Its timestep is borrowed
        // for the phases and restored before returning to the caller.
        explicit CompliantStep(mjModel* model);
        // prepare reproduces the backend's ordinary step through free acceleration.
        void advance(mjData* data, const std::function<void()>& prepare);
        void advance(mjData* data);
        void set_recording(bool enabled) { record_ = enabled; }
        const std::vector<Phase>& phases() const { return phases_; }
        const std::vector<ContactForce>& forces() const { return forces_; }
        const std::vector<double>& poses() const { return poses_; }
        bool exhausted() const { return exhausted_; }

    private:
        void record_phase(const mjData* data, double start, double duration, int grouped_hits);

        mjModel* model_;
        Sweep sweep_;
        std::vector<double> end_velocity_;
        std::vector<Phase> phases_;
        std::vector<ContactForce> forces_;
        std::vector<double> poses_;
        bool record_ = false;
        bool exhausted_ = false;
    };

} // namespace predict_contact
