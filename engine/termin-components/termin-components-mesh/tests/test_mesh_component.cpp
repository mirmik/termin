#include "guard_main.h"

#include <cmath>
#include <limits>

#include <components/mesh_component.hpp>
#include <tcbase/tc_log.h>

namespace {

    int error_log_count = 0;

    void capture_log(tc_log_level level, const char*) {
        if (level == TC_LOG_ERROR) {
            ++error_log_count;
        }
    }

    struct LogCapture {
        LogCapture() {
            error_log_count = 0;
            tc_log_set_callback(capture_log);
        }

        ~LogCapture() {
            tc_log_set_callback(nullptr);
        }
    };

} // namespace

TEST_CASE("mesh offset Euler angles preserve multi-axis XYZ composition") {
    using namespace termin;

    MeshComponent component;
    component.mesh_offset_enabled = true;
    component.mesh_offset_position = {1.0, -2.0, 3.0};
    component.mesh_offset_euler = {90.0, 90.0, 0.0};
    component.mesh_offset_scale = {2.0, 3.0, 4.0};

    const Mat44f expected =
        Mat44f::compose(Vec3{1.0, -2.0, 3.0}, Quat{0.5, 0.5, -0.5, 0.5}, Vec3{2.0, 3.0, 4.0});
    const Mat44f actual = component.get_mesh_offset_matrix();

    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            CHECK(std::abs(actual(column, row) - expected(column, row)) <= 1.0e-6F);
        }
    }
}

TEST_CASE("mesh offset rejects serialized non-finite Euler values and exposes invalid public state") {
    using namespace termin;

    MeshComponent component;
    component.mesh_offset_enabled = true;
    component.mesh_offset_euler = {10.0, 20.0, 30.0};

    {
        LogCapture capture;
        component.set_mesh_offset_euler({std::numeric_limits<double>::infinity(), 0.0, 0.0});
        CHECK(error_log_count > 0);
    }
    CHECK(component.mesh_offset_euler.x == guard::Approx(10.0));
    CHECK(component.mesh_offset_euler.y == guard::Approx(20.0));
    CHECK(component.mesh_offset_euler.z == guard::Approx(30.0));

    component.mesh_offset_euler = {std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0};
    Mat44f invalid_matrix;
    {
        LogCapture capture;
        invalid_matrix = component.get_mesh_offset_matrix();
        CHECK(error_log_count > 0);
    }
    CHECK_FALSE(invalid_matrix.is_finite());
}

TEST_CASE("Morph blending uses local defaults, recomputes normals, and keeps previous frames immutable") {
    using namespace termin;
    const float vertices[] = {0, 0, 0, 0, 0, 1,  1, 0, 0, 0, 0, 1,  0, 1, 0, 0, 0, 1};
    const uint32_t indices[] = {0, 1, 2};
    const tc_vec3f positions[6] = {{2, 0, 0}, {}, {}, {0, -2, 0}, {}, {}};
    const tc_vec3f normals[6] = {{2, 0, 0}, {}, {}, {0, 1, 0}, {}, {}};
    const float weights[] = {0.5f, 0};
    const auto layout = tc_vertex_layout_pos_normal();
    TcMeshCreateInfo info;
    info.data = {vertices, 3, indices, 3, &layout};
    info.data.morph_target_count = 2;
    info.data.morph_positions = positions;
    info.data.morph_normals = normals;
    info.data.morph_weights = weights;
    auto mesh = TcMesh::from_interleaved(info);
    const auto source = mesh.read();
    REQUIRE(source);
    MeshComponent left, right;
    left.set_mesh(mesh);
    right.set_mesh(mesh);
    right.set_morph_weights({0, -1});
    const auto rest = left.morphed_geometry(*source);
    const auto other = right.morphed_geometry(*source);
    REQUIRE(rest && other);
    CHECK_FALSE(tc_mesh_handle_eq(rest->handle, other->handle));
    CHECK_EQ(static_cast<const float*>(rest->vertices)[0], 1.f);
    CHECK_EQ(static_cast<const float*>(other->vertices)[1], 2.f);
    const float animated[] = {1, 2};
    REQUIRE(left.set_animated_morph_weights(animated, 2));
    const auto frame = left.morphed_geometry(*source);
    REQUIRE(frame);
    const auto* v = static_cast<const float*>(frame->vertices);
    CHECK_EQ(v[0], 2.f);
    CHECK_EQ(v[1], -4.f);
    CHECK(std::abs(v[3] - 2.f / 3.f) < 1.e-6f);
    CHECK(std::abs(v[4] - 2.f / 3.f) < 1.e-6f);
    CHECK(std::abs(v[5] - 1.f / 3.f) < 1.e-6f);
    auto repeated = left.morphed_geometry(*source);
    CHECK_EQ(frame.get(), repeated.get());
    left.reset_animated_morph_weights();
    const auto reset = left.morphed_geometry(*source);
    REQUIRE(reset);
    CHECK_EQ(static_cast<const float*>(reset->vertices)[0], 1.f);
    CHECK_EQ(static_cast<const float*>(rest->vertices)[1], 0.f);
    CHECK_EQ(static_cast<const float*>(source->vertices)[0], 0.f);
    CHECK_EQ(v[1], -4.f);
}

GUARD_TEST_MAIN();
