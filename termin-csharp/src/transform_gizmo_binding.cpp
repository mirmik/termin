#include <termin_csharp/transform_gizmo_binding.hpp>

#include <cmath>
#include <render/tc_pipeline.h>
#include <tcbase/tc_log.hpp>
#include <termin/camera/screen_ray.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/render_pipeline.hpp>
#include <termin/render/solid_primitive_renderer.hpp>
#include <termin/render/transform_gizmo.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>

namespace termin {
    namespace {
        class PoseTarget final : public TransformGizmoTarget {
        public:
            Vec3 pivot;
            Quat rotation;
            bool floor = false;

            bool valid() const override { return true; }
            Vec3 global_position() const override { return pivot; }
            Quat global_orientation() const override { return rotation; }
            GeneralPose3 local_pose_for_undo() const override { return {rotation, pivot, {1, 1, 1}}; }
            void set_global_position(const Vec3& value) override {
                pivot = {value.x, value.y, floor ? pivot.z : value.z};
            }
            void set_global_orientation(const Quat& value) override { rotation = value; }
        };

        constexpr unsigned element_bit(TransformElement element) {
            return 1u << static_cast<unsigned>(element);
        }

        constexpr unsigned floor_elements = element_bit(TransformElement::TRANSLATE_X) |
                                            element_bit(TransformElement::TRANSLATE_Y) |
                                            element_bit(TransformElement::TRANSLATE_XY) |
                                            element_bit(TransformElement::ROTATE_Z);
        constexpr unsigned free_elements = (element_bit(TransformElement::ROTATE_Z) << 1) - 1;
    }

    struct TransformGizmoState {
        std::shared_ptr<PoseTarget> target = std::make_shared<PoseTarget>();
        TransformGizmo gizmo;
        std::optional<RenderCamera> camera;
        std::optional<GizmoCollider> active;
        std::optional<int> hovered;
        tc_pipeline_handle pipeline = TC_PIPELINE_HANDLE_INVALID;
        tc_pass* pass = nullptr;

        std::optional<Ray3> screen_ray(double x, double y) const {
            if (!camera)
                return std::nullopt;
            Ray3 ray;
            ScreenRayError error{};
            if (!try_unproject_screen_ray(camera->projection, camera->view, {x, y}, {0, 0, 1, 1}, ray, &error)) {
                tc::Log::error("[TransformGizmo] could not unproject pointer: %s", screen_ray_error_message(error));
                return std::nullopt;
            }
            return ray;
        }

        void set_hover(std::optional<int> id) {
            if (id == hovered)
                return;
            if (hovered)
                gizmo.on_hover_exit(*hovered);
            hovered = id;
            if (hovered)
                gizmo.on_hover_enter(*hovered);
        }
    };

    namespace {
        class TransformGizmoPass final : public CxxFramePass {
        public:
            TransformGizmoPass(const std::shared_ptr<TransformGizmoState>& state,
                               const std::string& input, const std::string& output)
                : state_(state), input_(input), output_(output) {
                set_pass_name("TransformGizmo");
            }

            ~TransformGizmoPass() override {
                if (auto state = state_.lock()) {
                    state->pass = nullptr;
                    state->camera.reset();
                }
            }

            std::set<const char*> compute_reads() const override { return {input_.c_str()}; }
            std::set<const char*> compute_writes() const override { return {output_.c_str()}; }
            std::vector<std::pair<std::string, std::string>> get_inplace_aliases() const override {
                return {{input_, output_}};
            }

            void execute(ExecuteContext& ctx) override {
                auto state = state_.lock();
                if (!state)
                    return;
                state->camera.reset();
                if (!state->gizmo.visible)
                    return;
                const auto* camera = ctx.view.primary_view();
                const auto color = ctx.tex2_writes.find(output_);
                const auto depth = ctx.tex2_depth_writes.find(output_);
                if (!ctx.ctx2 || !camera || color == ctx.tex2_writes.end() || !color->second ||
                    depth == ctx.tex2_depth_writes.end() || !depth->second) {
                    tc::Log::error("[TransformGizmo] render pass requires a camera, color and depth on '%s'",
                                   output_.c_str());
                    return;
                }

                const auto pivot = state->target->pivot;
                const auto clip = (camera->projection * camera->view).transform_homogeneous(
                    {pivot.x, pivot.y, pivot.z, 1.0});
                const double vertical_scale = std::hypot(camera->projection(0, 1), camera->projection(1, 1),
                                                         camera->projection(2, 1));
                if (!clip.is_finite() || clip.w <= 0.0 || clip.z < 0.0 || clip.z > clip.w ||
                    !std::isfinite(vertical_scale) || vertical_scale <= 0.0)
                    return;

                const auto desc = ctx.ctx2->device().texture_desc(color->second);
                state->gizmo.set_screen_scale(static_cast<float>(0.2 * clip.w / vertical_scale));
                state->camera = *camera;
                ctx.ctx2->begin_pass(color->second, depth->second, nullptr, 1.0f, true);
                ctx.ctx2->set_viewport(0, 0, desc.width, desc.height);
                ctx.ctx2->set_polygon_mode(tgfx::PolygonMode::Fill);
                const auto view = camera->view.to_float();
                const auto projection = camera->projection.to_float();
                renderer_.begin(ctx.ctx2, view, projection, true, false);
                state->gizmo.draw_solid(&renderer_, ctx.ctx2, view, projection);
                renderer_.end();
                renderer_.begin(ctx.ctx2, view, projection, true, true);
                state->gizmo.draw_transparent_solid(&renderer_, ctx.ctx2, view, projection);
                renderer_.end();
                ctx.ctx2->set_blend(false);
                ctx.ctx2->end_pass();
            }

        private:
            std::weak_ptr<TransformGizmoState> state_;
            std::string input_;
            std::string output_;
            SolidPrimitiveRenderer renderer_;
        };
    }

    TransformGizmoBinding::TransformGizmoBinding() : state_(std::make_shared<TransformGizmoState>()) {
        state_->gizmo.set_orientation_mode("world");
    }

    TransformGizmoBinding::~TransformGizmoBinding() = default;

    bool TransformGizmoBinding::attach(RenderPipeline& pipeline, const std::string& input, const std::string& output) {
        if (state_->pass || input.empty() || output.empty() || input == output) {
            tc::Log::error("[TransformGizmo] attachment requires distinct color resource names and a fresh gizmo");
            return false;
        }
        const auto handle = pipeline.handle();
        auto pass = std::make_unique<TransformGizmoPass>(state_, input, output);
        auto* raw = pass->tc_pass_ptr();
        if (!tc_pipeline_adopt_pass(handle, raw, raw->deleter))
            return false;
        state_->pipeline = handle;
        state_->pass = raw;
        pass.release();
        return true;
    }

    void TransformGizmoBinding::detach() {
        clear_target();
        tc_pipeline_remove_pass(state_->pipeline, state_->pass);
    }

    void TransformGizmoBinding::set_target(const Vec3& pivot, const Quat& rotation, bool floor) {
        cancel();
        state_->camera.reset();
        state_->target->pivot = pivot;
        state_->target->rotation = rotation;
        state_->target->floor = floor;
        state_->gizmo.set_enabled_elements(floor ? floor_elements : free_elements);
        state_->gizmo.set_target(state_->target);
    }

    void TransformGizmoBinding::clear_target() {
        cancel();
        state_->camera.reset();
        state_->gizmo.clear_target();
    }

    Vec3 TransformGizmoBinding::pivot() const { return state_->target->pivot; }
    Quat TransformGizmoBinding::rotation() const { return state_->target->rotation; }

    bool TransformGizmoBinding::pointer_move(double x, double y) {
        const auto ray = state_->screen_ray(x, y);
        if (state_->active) {
            if (ray) {
                const auto hit = project_gizmo_drag(ray->origin.to_float(), ray->direction.to_float(),
                                                   state_->active->constraint);
                if (hit)
                    state_->gizmo.on_drag(state_->active->id, *hit, {});
            }
            return true;
        }
        if (ray && x >= 0 && x <= 1 && y >= 0 && y <= 1) {
            const auto hit = pick_gizmo_collider(state_->gizmo.get_colliders(), ray->origin.to_float(),
                                                 ray->direction.to_float());
            if (hit) {
                state_->set_hover(hit->collider.id);
                return true;
            }
        }
        pointer_leave();
        return false;
    }

    bool TransformGizmoBinding::pointer_down(double x, double y) {
        if (state_->active || x < 0 || x > 1 || y < 0 || y > 1)
            return false;
        const auto ray = state_->screen_ray(x, y);
        if (!ray)
            return false;
        const auto origin = ray->origin.to_float();
        const auto direction = ray->direction.to_float();
        const auto hit = pick_gizmo_collider(state_->gizmo.get_colliders(), origin, direction);
        if (!hit)
            return false;
        const auto start = project_gizmo_drag(origin, direction, hit->collider.constraint);
        if (!start)
            return false;
        state_->active = hit->collider;
        state_->gizmo.on_click(hit->collider.id, &*start);
        return true;
    }

    void TransformGizmoBinding::pointer_leave() { state_->set_hover(std::nullopt); }

    void TransformGizmoBinding::release() {
        if (state_->active) {
            state_->gizmo.on_release(state_->active->id);
            state_->active.reset();
        }
        pointer_leave();
    }

    void TransformGizmoBinding::cancel() {
        if (state_->active) {
            state_->gizmo.on_cancel(state_->active->id);
            state_->active.reset();
        }
        pointer_leave();
    }
}
