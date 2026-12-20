#include "guard_main.h"

#include <cstring>
#include <termin/render/mesh_renderer.hpp>
#include <tgfx/resources/tc_material_registry.h>

TEST_CASE("MeshRenderer persists the selected phase without changing the source material") {
    tc_material_init();
    {
        auto material = termin::TcMaterial::create("selected-phase-source", "selected-phase-source");
        auto edit = material.edit();
        REQUIRE(edit.add_phase(tc_shader_handle_invalid(), "shadow") != nullptr);
        auto* surface = edit.add_phase(tc_shader_handle_invalid(), "opaque");
        REQUIRE(surface != nullptr);
        REQUIRE(tc_phase_options_add(&surface->options, "opaque", 0, tc_render_state_opaque()));
        REQUIRE(tc_phase_options_add(&surface->options, "transparent", 1100, tc_render_state_transparent()));
        REQUIRE(edit.commit());

        termin::MeshRenderer renderer;
        renderer.set_material(material);
        renderer.set_override_material(true);
        auto unchanged = renderer.get_override_data();
        CHECK_FALSE(tc_value_dict_has(&unchanged, "phase_marks"));
        CHECK_FALSE(tc_value_dict_has(&unchanged, "phase_cull"));
        tc_value_free(&unchanged);
        auto local = renderer.get_overridden_material().edit();
        REQUIRE(local);
        REQUIRE(tc_material_phase_select_mark(local.get_phase(1), "transparent"));
        tc_material_phase_set_cull(local.get_phase(1), false);
        REQUIRE(local.commit());
        auto saved = renderer.get_override_data();
        auto* marks = tc_value_dict_get(&saved, "phase_marks");
        REQUIRE(marks && marks->type == TC_VALUE_LIST);
        REQUIRE_EQ(tc_value_list_size(marks), 2u);
        CHECK_EQ(std::strcmp(tc_value_list_get(marks, 0)->data.s, ""), 0);
        CHECK_EQ(std::strcmp(tc_value_list_get(marks, 1)->data.s, "transparent"), 0);

        termin::MeshRenderer restored;
        restored.set_material(material);
        restored.set_override_material(true);
        restored.set_override_data(&saved);
        tc_value_free(&saved);
        const auto read = restored.get_overridden_material().read();
        REQUIRE(read);
        CHECK_EQ(read->phases[0].phase, TC_PHASE_SHADOW);
        CHECK(read->phases[0].state.cull);
        const auto& glass = read->phases[1];
        CHECK(tc_material_phase_has_cull(&glass, false));
        CHECK_EQ(glass.phase, TC_PHASE_TRANSPARENT);
        CHECK_EQ(glass.priority, 1100);
        CHECK(glass.state.blend);
        CHECK_FALSE(glass.state.depth_write);
        auto invalid = tc_value_dict_new();
        auto invalid_marks = tc_value_list_new();
        tc_value_list_push(&invalid_marks, tc_value_string(""));
        tc_value_list_push(&invalid_marks, tc_value_string("shadow"));
        tc_value_dict_set(&invalid, "phase_marks", invalid_marks);
        restored.set_override_data(&invalid);
        tc_value_free(&invalid);
        const auto rejected = restored.get_overridden_material().read();
        CHECK_EQ(rejected->phases[1].phase, TC_PHASE_TRANSPARENT);
        CHECK(rejected->phases[1].state.blend);

        const auto base = material.read();
        CHECK_EQ(base->phases[1].phase, TC_PHASE_OPAQUE);
        CHECK(tc_material_phase_has_cull(&base->phases[1], true));
        CHECK_FALSE(base->phases[1].state.blend);
    }
    tc_material_shutdown();
}
