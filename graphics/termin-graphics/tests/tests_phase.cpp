#include "guard_main.h"

#include <tgfx/resources/tc_phase.h>
#include <tgfx/resources/tc_material_registry.h>

#include <array>
#include <cstring>
#include <string>

TEST_CASE("builtin phases have stable low bits") {
    CHECK_EQ(tc_phase_find("opaque"), TC_PHASE_OPAQUE);
    CHECK_EQ(tc_phase_find("transparent"), TC_PHASE_TRANSPARENT);
    CHECK_EQ(tc_phase_find("normal"), TC_PHASE_NORMAL);
    CHECK_EQ(tc_phase_find("depth"), TC_PHASE_DEPTH);
    CHECK_EQ(tc_phase_find("id"), TC_PHASE_ID);
    CHECK_EQ(tc_phase_find("shadow"), TC_PHASE_SHADOW);
    CHECK(tc_phase_find("pick") == TC_PHASE_NONE);
}

TEST_CASE("project phase registration is stable until reset") {
    tc_phase_clear_project_registry();
    REQUIRE(tc_phase_set_project_name(0, "gameplay_overlay"));
    const tc_phase_mask first = tc_phase_find("gameplay_overlay");
    CHECK_EQ(first, UINT64_C(1) << TC_PHASE_INDEX_USER_FIRST);
    REQUIRE(tc_phase_name(first));
    CHECK(std::strcmp(tc_phase_name(first), "gameplay_overlay") == 0);

    tc_phase_clear_project_registry();
    CHECK_EQ(tc_phase_find("gameplay_overlay"), TC_PHASE_NONE);
}

TEST_CASE("project phase registry rejects ambiguous assignments") {
    tc_phase_clear_project_registry();
    CHECK_FALSE(tc_phase_set_project_name(TC_PHASE_PROJECT_CAPACITY, "outside"));
    CHECK_FALSE(tc_phase_set_project_name(0, "opaque"));
    REQUIRE(tc_phase_set_project_name(1, "overlay"));
    CHECK_FALSE(tc_phase_set_project_name(2, "overlay"));
    tc_phase_clear_project_registry();
}

TEST_CASE("project phase names must fit unchanged into every material") {
    tc_phase_clear_project_registry();
    const std::string mark = "pier." + std::string(26, 'a');
    const auto bit = UINT64_C(1) << 63;
    REQUIRE(tc_phase_set_project_name(47, mark.c_str()));
    tc_material material{};
    const auto shader = tc_shader_handle_invalid();
    auto* phase = tc_material_add_phase(&material, shader, mark.c_str(), 0);
    REQUIRE(phase);
    CHECK_EQ(phase->phase, bit);
    CHECK_EQ(std::string(phase->phase_mark), mark);

    std::array<const char*, TC_PHASE_PROJECT_CAPACITY> names{};
    names[0] = "new";
    for (const auto& longer : {mark + "b", mark + "c"}) {
        CHECK_FALSE(tc_phase_set_project_name(47, longer.c_str()));
        names[47] = longer.c_str();
        CHECK_FALSE(tc_phase_replace_project_names(names.data(), names.size()));
        CHECK_EQ(tc_phase_find("new"), TC_PHASE_NONE);
        CHECK_EQ(tc_phase_find(mark.c_str()), bit);
        CHECK_EQ(tc_phase_find(longer.c_str()), TC_PHASE_NONE);
        CHECK_FALSE(tc_material_add_phase(&material, shader, longer.c_str(), 0));
        CHECK_EQ(material.phase_count, 1u);
        CHECK_FALSE(tc_material_phase_select_mark(phase, longer.c_str()));
        CHECK_EQ(phase->phase, bit);
        CHECK_EQ(std::string(phase->phase_mark), mark);
    }
    tc_phase_clear_project_registry();
}
