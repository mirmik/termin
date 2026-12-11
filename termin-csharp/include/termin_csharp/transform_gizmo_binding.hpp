#pragma once

#include <memory>
#include <string>
#include <termin/geom/quat.hpp>
#include <termin/geom/vec3.hpp>

namespace termin {
    class RenderPipeline;
    struct TransformGizmoState;

    class TransformGizmoBinding {
    public:
        TransformGizmoBinding();
        ~TransformGizmoBinding();

        bool attach(RenderPipeline& pipeline, const std::string& input, const std::string& output);
        void detach();
        void set_target(const Vec3& pivot, const Quat& rotation, bool floor);
        void clear_target();
        Vec3 pivot() const;
        Quat rotation() const;
        bool pointer_move(double x, double y);
        bool pointer_down(double x, double y);
        void pointer_leave();
        void release();
        void cancel();

    private:
        std::shared_ptr<TransformGizmoState> state_;
    };
}
