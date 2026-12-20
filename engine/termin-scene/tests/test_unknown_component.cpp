#include <iostream>
#include <string>
#include <vector>

#include <inspect/tc_runtime_type_registry.h>
#include <tc_inspect_cpp.hpp>
#include <termin/entity/component.hpp>
#include <termin/entity/component_registry.hpp>
#include <termin/entity/entity.hpp>
#include <termin/entity/unknown_component.hpp>
#include <termin/entity/unknown_component_ops.hpp>
#include <termin/tc_scene.hpp>

#define TEST_ASSERT(cond, msg)                                                                                         \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::cerr << "FAIL: " << msg << " (line " << __LINE__ << ")\n";                                            \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (0)

namespace {

    class ReloadableComponent : public termin::CxxComponent {
    public:
        ReloadableComponent()
            : termin::CxxComponent("ReloadableComponent") {}

        int value = 0;
    };

    class SecondaryComponent : public termin::CxxComponent {
    public:
        SecondaryComponent()
            : termin::CxxComponent("SecondaryComponent") {}

        int amount = 0;
    };

    class RequiredBaseComponent : public termin::CxxComponent {
    public:
        RequiredBaseComponent()
            : RequiredBaseComponent("RequiredBaseComponent") {}

    protected:
        explicit RequiredBaseComponent(const char* type_name)
            : termin::CxxComponent(type_name) {}
    };

    class RequiredDerivedComponent : public RequiredBaseComponent {
    public:
        RequiredDerivedComponent()
            : RequiredBaseComponent("RequiredDerivedComponent") {}
    };

    class NeedsBaseComponent : public termin::CxxComponent {
    public:
        NeedsBaseComponent()
            : termin::CxxComponent("NeedsBaseComponent") {}

        void on_added_to_entity() override {
            auto* required = entity().get_component_by_type_name("RequiredBaseComponent");
            if (required)
                requirement_at_attach = tc_component_get_source_id(required);
        }

        std::string requirement_at_attach;
    };

    class CycleAComponent : public termin::CxxComponent {
    public:
        CycleAComponent()
            : termin::CxxComponent("CycleAComponent") {}
    };

    class CycleBComponent : public termin::CxxComponent {
    public:
        CycleBComponent()
            : termin::CxxComponent("CycleBComponent") {}
    };

    class OwnerScopedComponent : public termin::CxxComponent {
    public:
        OwnerScopedComponent()
            : termin::CxxComponent("OwnerScopedComponent") {}

        int value = 0;
    };

    constexpr const char* kTestComponentOwner = "termin-scene-test";

    bool register_reloadable_component() {
        auto descriptor = termin::ComponentTypeDescriptorBuilder::native<ReloadableComponent>(
            "ReloadableComponent", kTestComponentOwner, "CxxComponent");
        (void)descriptor.inspect().add<ReloadableComponent, int>(
            &ReloadableComponent::value, tc::InspectFieldSpec{"ReloadableComponent", "value", "Value", "int"});
        return descriptor.commit();
    }

    bool register_test_component_types() {
        if (!register_reloadable_component())
            return false;

        auto secondary = termin::ComponentTypeDescriptorBuilder::native<SecondaryComponent>(
            "SecondaryComponent", kTestComponentOwner, "CxxComponent");
        (void)secondary.inspect().add<SecondaryComponent, int>(
            &SecondaryComponent::amount, tc::InspectFieldSpec{"SecondaryComponent", "amount", "Amount", "int"});
        if (!secondary.commit())
            return false;

        auto required_base = termin::ComponentTypeDescriptorBuilder::native<RequiredBaseComponent>(
            "RequiredBaseComponent", kTestComponentOwner, "CxxComponent");
        if (!required_base.commit())
            return false;

        auto required_derived = termin::ComponentTypeDescriptorBuilder::native<RequiredDerivedComponent>(
            "RequiredDerivedComponent", kTestComponentOwner, "RequiredBaseComponent");
        if (!required_derived.commit())
            return false;

        auto needs_base = termin::ComponentTypeDescriptorBuilder::native<NeedsBaseComponent>(
            "NeedsBaseComponent", kTestComponentOwner, "CxxComponent");
        needs_base.require("RequiredBaseComponent");
        if (!needs_base.commit())
            return false;

        auto cycle_a = termin::ComponentTypeDescriptorBuilder::native<CycleAComponent>(
            "CycleAComponent", kTestComponentOwner, "CxxComponent");
        cycle_a.require("CycleBComponent");
        if (!cycle_a.commit())
            return false;

        auto cycle_b = termin::ComponentTypeDescriptorBuilder::native<CycleBComponent>(
            "CycleBComponent", kTestComponentOwner, "CxxComponent");
        cycle_b.require("CycleAComponent");
        return cycle_b.commit();
    }

    template <typename T> T* create_registered_component(const char* type_name) {
        tc_component* component = tc_component_registry_create(type_name);
        if (component == nullptr) {
            return nullptr;
        }

        return dynamic_cast<T*>(termin::CxxComponent::from_tc(component));
    }

    void reregister_reloadable_component() {
        (void)register_reloadable_component();
    }

    bool register_owner_scoped_component(const char* owner) {
        auto descriptor = termin::ComponentTypeDescriptorBuilder::native<OwnerScopedComponent>(
            "OwnerScopedComponent", owner, "CxxComponent");
        (void)descriptor.inspect().add<OwnerScopedComponent, int>(
            &OwnerScopedComponent::value, tc::InspectFieldSpec{"OwnerScopedComponent", "value", "Value", "int"});
        return descriptor.commit();
    }

    bool prepare_component_unload_for_test(const char* type_name, void*, void*) {
        if (!type_name) {
            return false;
        }

        termin::UnknownComponentDegradationPlan plan;
        std::string error;
        if (!termin::prepare_registered_components_to_unknown({type_name}, plan, &error)) {
            return false;
        }
        return plan.commit(&error) && tc_component_registry_instance_count(type_name) == 0;
    }

    int test_module_owner_registration_cleanup() {
        std::cout << "Testing module-owned component and inspect cleanup...\n";

        constexpr const char* module_id = "owner_cleanup_test";
        auto& components = termin::ComponentRegistry::instance();
        auto& inspect = tc::InspectRegistry::instance();

        components.unregister("OwnerScopedComponent");
        tc_runtime_type_registry_unregister_type("OwnerScopedComponent");
        TEST_ASSERT(register_owner_scoped_component(module_id), "owned component descriptor committed");

        TEST_ASSERT(components.owner_of("OwnerScopedComponent") == module_id, "component owner captured");
        TEST_ASSERT(inspect.owner_of("OwnerScopedComponent") == module_id, "inspect owner captured");
        TEST_ASSERT(components.has("OwnerScopedComponent"), "owned component registered");
        TEST_ASSERT(inspect.find_field("OwnerScopedComponent", "value") != nullptr, "owned inspect field registered");

        TEST_ASSERT(tc_runtime_type_registry_unregister_owner(module_id) == 1, "runtime owner cleanup count");
        TEST_ASSERT(!components.has("OwnerScopedComponent"), "owned component unregistered");
        TEST_ASSERT(inspect.find_field("OwnerScopedComponent", "value") == nullptr, "owned inspect field removed");
        TEST_ASSERT(tc_runtime_type_registry_unregister_owner(module_id) == 0, "runtime owner cleanup idempotent");

        constexpr const char* standalone_owner = "standalone_owner_cleanup_test";
        auto standalone = termin::ComponentTypeDescriptorBuilder::native<OwnerScopedComponent>("OwnerScopedComponent",
                                                                                               standalone_owner);
        TEST_ASSERT(standalone.commit(), "standalone descriptor committed");
        TEST_ASSERT(components.owner_of("OwnerScopedComponent") == standalone_owner,
                    "standalone component has explicit owner");
        TEST_ASSERT(components.unregister_owner(module_id) == 0, "unrelated owner cleanup does not remove component");
        TEST_ASSERT(components.has("OwnerScopedComponent"), "explicitly owned component survives unrelated cleanup");
        TEST_ASSERT(components.unregister_owner(standalone_owner) == 1, "standalone owner cleanup removes component");

        std::cout << "  Module owner cleanup: PASS\n";
        return 0;
    }

    int test_module_owner_cleanup_prepares_live_components() {
        std::cout << "Testing module owner cleanup prepares live components...\n";

        constexpr const char* module_id = "owner_prepare_unload_test";
        auto& components = termin::ComponentRegistry::instance();
        auto& inspect = tc::InspectRegistry::instance();

        components.unregister("OwnerScopedComponent");
        tc_runtime_type_registry_unregister_type("OwnerScopedComponent");
        TEST_ASSERT(register_owner_scoped_component(module_id), "owned component descriptor committed");

        termin::TcSceneRef scene = termin::TcSceneRef::create("owner_prepare_unload");
        termin::Entity entity = scene.create_entity("entity");
        tc_component* component = tc_component_registry_create("OwnerScopedComponent");
        TEST_ASSERT(component != nullptr, "owned component instance created");
        auto* owner_scoped = dynamic_cast<OwnerScopedComponent*>(termin::CxxComponent::from_tc(component));
        TEST_ASSERT(owner_scoped != nullptr, "owned component instance cast succeeds");
        owner_scoped->value = 77;
        entity.add_component_ptr(component);
        TEST_ASSERT(tc_component_registry_instance_count("OwnerScopedComponent") == 1,
                    "owned component live instance linked");

        tc_component_registry_set_prepare_unload_callback(prepare_component_unload_for_test, nullptr);
        const size_t removed = tc_runtime_type_registry_unregister_owner_with_context(module_id, nullptr);
        tc_component_registry_set_prepare_unload_callback(nullptr, nullptr);

        TEST_ASSERT(removed == 1, "runtime owner cleanup removed prepared type");
        TEST_ASSERT(!components.has("OwnerScopedComponent"), "owned component registration removed after prepare");
        TEST_ASSERT(inspect.find_field("OwnerScopedComponent", "value") == nullptr,
                    "owned inspect field removed after prepare");
        TEST_ASSERT(tc_component_registry_instance_count("OwnerScopedComponent") == 0,
                    "owned component live instance unlinked by prepare");
        TEST_ASSERT(entity.get_component_by_type_name("OwnerScopedComponent") == nullptr,
                    "original component removed from entity");

        tc_component* unknown_tc = entity.get_component_by_type_name("UnknownComponent");
        TEST_ASSERT(unknown_tc != nullptr, "UnknownComponent created by prepare");
        auto* unknown = static_cast<termin::UnknownComponent*>(termin::CxxComponent::from_tc(unknown_tc));
        TEST_ASSERT(unknown != nullptr, "UnknownComponent cast succeeds");
        TEST_ASSERT(unknown->original_type == "OwnerScopedComponent", "UnknownComponent preserves original type");
        tc_value* stored_value = tc_value_dict_get(&unknown->original_data, "value");
        TEST_ASSERT(stored_value != nullptr, "UnknownComponent stores owned value");
        TEST_ASSERT(stored_value->type == TC_VALUE_INT, "UnknownComponent value is int");
        TEST_ASSERT(stored_value->data.i == 77, "UnknownComponent value preserved");

        scene.destroy();
        std::cout << "  Module owner cleanup prepare: PASS\n";
        return 0;
    }

    int test_registered_component_degradation_uses_runtime_instance_lists() {
        std::cout << "Testing registered-instance UnknownComponent degradation...\n";

        termin::TcSceneRef first = termin::TcSceneRef::create("registered_first");
        termin::TcSceneRef second = termin::TcSceneRef::create("registered_second");
        termin::Entity first_entity = first.create_entity("first");
        termin::Entity second_entity = second.create_entity("second");

        auto* first_component = create_registered_component<ReloadableComponent>("ReloadableComponent");
        auto* second_component = create_registered_component<ReloadableComponent>("ReloadableComponent");
        TEST_ASSERT(first_component && second_component, "registered-list components created");
        first_component->value = 17;
        second_component->value = 29;
        first_entity.add_component(first_component);
        second_entity.add_component(second_component);
        TEST_ASSERT(tc_component_registry_instance_count("ReloadableComponent") == 2, "both runtime instances linked");

        termin::UnknownComponentDegradationPlan plan;
        std::string error;
        TEST_ASSERT(termin::prepare_registered_components_to_unknown({"ReloadableComponent"}, plan, &error),
                    "registered-list component batch prepared");
        TEST_ASSERT(plan.size() == 2, "plan includes instances from both scenes without scene inventory");
        TEST_ASSERT(plan.commit(&error), "registered-list component batch committed");
        TEST_ASSERT(tc_component_registry_instance_count("ReloadableComponent") == 0,
                    "runtime component list is empty after commit");
        TEST_ASSERT(first_entity.get_component_by_type_name("UnknownComponent") != nullptr,
                    "first scene component degraded");
        TEST_ASSERT(second_entity.get_component_by_type_name("UnknownComponent") != nullptr,
                    "second scene component degraded");

        const termin::UnknownComponentStats upgraded =
            termin::upgrade_registered_unknown_components({"ReloadableComponent"});
        TEST_ASSERT(upgraded.upgraded == 2 && upgraded.failed == 0, "registered-list upgrade restores both scenes");
        auto* restored_first = static_cast<ReloadableComponent*>(
            termin::CxxComponent::from_tc(first_entity.get_component_by_type_name("ReloadableComponent")));
        auto* restored_second = static_cast<ReloadableComponent*>(
            termin::CxxComponent::from_tc(second_entity.get_component_by_type_name("ReloadableComponent")));
        TEST_ASSERT(restored_first != nullptr && restored_first->value == 17,
                    "first registered-list component payload restored");
        TEST_ASSERT(restored_second != nullptr && restored_second->value == 29,
                    "second registered-list component payload restored");
        TEST_ASSERT(first_entity.get_component_by_type_name("UnknownComponent") == nullptr,
                    "first registered-list placeholder removed");
        TEST_ASSERT(second_entity.get_component_by_type_name("UnknownComponent") == nullptr,
                    "second registered-list placeholder removed");

        first.destroy();
        second.destroy();
        std::cout << "  Registered-instance degradation: PASS\n";
        return 0;
    }

    int test_cpp_inspect_registry_roundtrip() {
        std::cout << "Testing InspectRegistry roundtrip for test components...\n";

        auto& reg = tc::InspectRegistry::instance();
        TEST_ASSERT(reg.all_fields_count("ReloadableComponent") == 5,
                    "ReloadableComponent own and inherited fields registered");
        TEST_ASSERT(reg.find_field("ReloadableComponent", "value") != nullptr,
                    "ReloadableComponent.value field registered");
        TEST_ASSERT(reg.find_field("ReloadableComponent", "update_priority") != nullptr,
                    "ReloadableComponent inherits update priority");
        TEST_ASSERT(reg.find_field("ReloadableComponent", "fixed_update_priority") != nullptr,
                    "ReloadableComponent inherits fixed-update priority");

        ReloadableComponent component;
        component.value = 321;

        tc_value serialized = reg.serialize_all(&component, "ReloadableComponent");
        TEST_ASSERT(serialized.type == TC_VALUE_DICT, "registry serialize returns dict");

        tc_value* value = tc_value_dict_get(&serialized, "value");
        TEST_ASSERT(value != nullptr, "serialized value present");
        TEST_ASSERT(value->type == TC_VALUE_INT, "serialized value is int");
        TEST_ASSERT(value->data.i == 321, "serialized value matches");

        tc_value update = tc_value_dict_new();
        tc_value_dict_set(&update, "value", tc_value_int(654));
        reg.deserialize_all(&component, "ReloadableComponent", &update, nullptr);
        TEST_ASSERT(component.value == 654, "registry deserialize restores value");

        tc_value_free(&update);
        tc_value_free(&serialized);

        std::cout << "  InspectRegistry roundtrip: PASS\n";
        return 0;
    }

    int test_degrade_upgrade_roundtrip() {
        std::cout << "Testing UnknownComponent degrade/upgrade roundtrip...\n";

        termin::TcSceneRef scene = termin::TcSceneRef::create("roundtrip");
        termin::Entity entity = scene.create_entity("entity");

        auto* component = new ReloadableComponent();
        TEST_ASSERT(component != nullptr, "reloadable component created manually");
        TEST_ASSERT(component->type_name() != nullptr, "manual component has declared type entry");
        size_t before_count = tc_component_registry_instance_count("ReloadableComponent");
        component->value = 123;
        entity.add_component(component);
        const std::string source_id = component->source_id();
        TEST_ASSERT(!source_id.empty(), "attached component receives source identity");
        TEST_ASSERT(component->type_name() != nullptr, "type entry linked on add");
        TEST_ASSERT(tc_component_registry_instance_count("ReloadableComponent") == before_count + 1,
                    "manual component instance is linked on add");

        termin::UnknownComponentStats degraded = termin::degrade_components_to_unknown(scene, {"ReloadableComponent"});

        TEST_ASSERT(degraded.degraded == 1, "one component degraded");
        TEST_ASSERT(entity.get_component_by_type_name("ReloadableComponent") == nullptr, "original component removed");
        TEST_ASSERT(tc_component_registry_instance_count("ReloadableComponent") == before_count,
                    "original component instance is unlinked after degrade");

        tc_component* unknown_tc = entity.get_component_by_type_name("UnknownComponent");
        TEST_ASSERT(unknown_tc != nullptr, "unknown component created");

        auto* unknown = static_cast<termin::UnknownComponent*>(termin::CxxComponent::from_tc(unknown_tc));
        TEST_ASSERT(unknown != nullptr, "unknown component cast succeeds");
        TEST_ASSERT(unknown->original_type == "ReloadableComponent", "original type preserved");
        TEST_ASSERT(unknown->source_id() == source_id, "source identity preserved on degrade");

        TEST_ASSERT(unknown->original_data.type == TC_VALUE_DICT, "original data stored as dict");
        tc_value* stored_value = tc_value_dict_get(&unknown->original_data, "value");
        TEST_ASSERT(stored_value != nullptr, "stored value exists");
        TEST_ASSERT(stored_value->type == TC_VALUE_INT, "stored value is int");
        TEST_ASSERT(stored_value->data.i == 123, "stored value matches");

        const auto branch = entity.serialize_hierarchy();
        const auto snapshot = scene.serialize();
        for (const auto* record : {&branch, &snapshot["entities"].as_list().at(0)}) {
            const auto& saved = (*record)["components"].as_list().at(0);
            TEST_ASSERT(saved["type"].as_string() == "ReloadableComponent", "save original type during reload");
            TEST_ASSERT(saved["source_id"].as_string() == source_id, "save original identity during reload");
            TEST_ASSERT(saved["data"]["value"].as_numer() == 123, "save original data during reload");
        }

        termin::UnknownComponentStats upgraded = termin::upgrade_unknown_components(scene);
        TEST_ASSERT(upgraded.upgraded == 1, "one component upgraded");
        TEST_ASSERT(entity.get_component_by_type_name("UnknownComponent") == nullptr, "unknown component removed");

        auto* restored = dynamic_cast<ReloadableComponent*>(entity.get_component<ReloadableComponent>());
        TEST_ASSERT(restored != nullptr, "reloadable component restored");
        TEST_ASSERT(restored->value == 123, "restored value matches");
        TEST_ASSERT(restored->source_id() == source_id, "source identity preserved on upgrade");

        tc_value restored_data = restored->serialize_data();
        TEST_ASSERT(!tc_value_dict_has(&restored_data, "display_name"), "serialized data contains no instance name");
        tc_value_free(&restored_data);

        scene.destroy();
        std::cout << "  UnknownComponent roundtrip: PASS\n";
        return 0;
    }

    int test_degrade_filtering() {
        std::cout << "Testing UnknownComponent degrade filtering...\n";

        termin::TcSceneRef scene = termin::TcSceneRef::create("filtering");
        termin::Entity entity = scene.create_entity("entity");

        auto* reloadable = create_registered_component<ReloadableComponent>("ReloadableComponent");
        TEST_ASSERT(reloadable != nullptr, "reloadable component created from registry");
        reloadable->value = 10;
        entity.add_component(reloadable);

        auto* secondary = create_registered_component<SecondaryComponent>("SecondaryComponent");
        TEST_ASSERT(secondary != nullptr, "secondary component created from registry");
        secondary->amount = 77;
        entity.add_component(secondary);

        termin::UnknownComponentStats degraded = termin::degrade_components_to_unknown(scene, {"ReloadableComponent"});

        TEST_ASSERT(degraded.degraded == 1, "only one component degraded");
        TEST_ASSERT(entity.get_component_by_type_name("ReloadableComponent") == nullptr, "target component degraded");
        TEST_ASSERT(entity.get_component_by_type_name("UnknownComponent") != nullptr, "unknown component present");

        auto* secondary_after = dynamic_cast<SecondaryComponent*>(entity.get_component<SecondaryComponent>());
        TEST_ASSERT(secondary_after != nullptr, "secondary component still present");
        TEST_ASSERT(secondary_after->amount == 77, "secondary component data preserved");

        termin::UnknownComponentStats upgraded = termin::upgrade_unknown_components(scene, {"ReloadableComponent"});

        TEST_ASSERT(upgraded.upgraded == 1, "filtered upgrade restored one component");
        TEST_ASSERT(entity.get_component_by_type_name("UnknownComponent") == nullptr,
                    "unknown component removed after upgrade");

        auto* reloadable_after = dynamic_cast<ReloadableComponent*>(entity.get_component<ReloadableComponent>());
        TEST_ASSERT(reloadable_after != nullptr, "reloadable component restored");
        TEST_ASSERT(reloadable_after->value == 10, "reloadable component data preserved");

        scene.destroy();
        std::cout << "  UnknownComponent filtering: PASS\n";
        return 0;
    }

    int test_upgrade_requires_registered_type() {
        std::cout << "Testing UnknownComponent upgrade after unregister/register...\n";

        termin::TcSceneRef scene = termin::TcSceneRef::create("reregister");
        termin::Entity entity = scene.create_entity("entity");

        auto* component = create_registered_component<ReloadableComponent>("ReloadableComponent");
        TEST_ASSERT(component != nullptr, "reloadable component created from registry");
        component->value = 456;
        entity.add_component(component);

        termin::UnknownComponentStats degraded = termin::degrade_components_to_unknown(scene, {"ReloadableComponent"});
        TEST_ASSERT(degraded.degraded == 1, "component degraded before unregister");

        termin::ComponentRegistry::instance().unregister("ReloadableComponent");

        termin::UnknownComponentStats failed_upgrade =
            termin::upgrade_unknown_components(scene, {"ReloadableComponent"});
        TEST_ASSERT(failed_upgrade.upgraded == 0, "upgrade blocked while type is unregistered");
        TEST_ASSERT(entity.get_component_by_type_name("UnknownComponent") != nullptr,
                    "unknown component remains after blocked upgrade");

        reregister_reloadable_component();

        termin::UnknownComponentStats upgraded = termin::upgrade_unknown_components(scene, {"ReloadableComponent"});
        TEST_ASSERT(upgraded.upgraded == 1, "upgrade succeeds after re-register");

        auto* restored = dynamic_cast<ReloadableComponent*>(entity.get_component<ReloadableComponent>());
        TEST_ASSERT(restored != nullptr, "reloadable component restored after re-register");
        TEST_ASSERT(restored->value == 456, "restored value preserved after re-register");

        scene.destroy();
        std::cout << "  UnknownComponent unregister/register: PASS\n";
        return 0;
    }

    int test_auto_add_required_component() {
        std::cout << "Testing automatic required component creation...\n";

        termin::TcSceneRef scene = termin::TcSceneRef::create("requirements");
        termin::Entity entity = scene.create_entity("entity");

        auto* needs = create_registered_component<NeedsBaseComponent>("NeedsBaseComponent");
        TEST_ASSERT(needs != nullptr, "dependent component created");
        entity.add_component(needs);

        TEST_ASSERT(entity.get_component_by_type_name("NeedsBaseComponent") != nullptr, "dependent component added");
        TEST_ASSERT(entity.get_component_by_type_name("RequiredBaseComponent") != nullptr,
                    "required component auto-created");

        scene.destroy();
        std::cout << "  Automatic requirements: PASS\n";
        return 0;
    }

    int test_requirement_satisfied_by_derived_component() {
        std::cout << "Testing requirement satisfied by derived component...\n";

        termin::TcSceneRef scene = termin::TcSceneRef::create("requirements_derived");
        termin::Entity entity = scene.create_entity("entity");

        auto* derived = create_registered_component<RequiredDerivedComponent>("RequiredDerivedComponent");
        TEST_ASSERT(derived != nullptr, "derived required component created");
        entity.add_component(derived);

        auto* needs = create_registered_component<NeedsBaseComponent>("NeedsBaseComponent");
        TEST_ASSERT(needs != nullptr, "dependent component created");
        entity.add_component(needs);

        size_t base_like_count = 0;
        for (size_t i = 0; i < entity.component_count(); ++i) {
            tc_component* tc = entity.component_at(i);
            if (!tc)
                continue;
            if (termin::ComponentRegistry::instance().is_a(tc_component_type_name(tc), "RequiredBaseComponent")) {
                base_like_count++;
            }
        }

        TEST_ASSERT(base_like_count == 1, "derived component satisfies requirement without duplicate");

        scene.destroy();
        std::cout << "  Derived requirement satisfaction: PASS\n";
        return 0;
    }

    int test_serialized_requirements_load_before_dependents() {
        std::cout << "Testing serialized requirement ordering...\n";

        termin::TcSceneRef scene = termin::TcSceneRef::create("requirements_deserialize");
        const std::string json = R"({
        "entities": [{
            "uuid": "44444444-4444-4444-4444-444444444444",
            "name": "entity",
            "components": [
                { "type": "NeedsBaseComponent", "data": {} },
                { "type": "RequiredBaseComponent", "source_id": "serialized-base", "data": {} }
            ]
        }]
    })";

        scene.from_json_string(json);
        const auto entities = scene.get_all_entities();
        TEST_ASSERT(entities.size() == 1, "single entity created");

        termin::Entity entity = entities.front();
        TEST_ASSERT(entity.component_count() == 2, "serialized required component is not duplicated");
        auto* dependent = dynamic_cast<NeedsBaseComponent*>(termin::CxxComponent::from_tc(entity.component_at(0)));
        TEST_ASSERT(dependent, "dependent keeps its first serialized slot");
        TEST_ASSERT(dependent->requirement_at_attach == "serialized-base", "serialized requirement was ready at attach");
        TEST_ASSERT(std::string(tc_component_type_name(entity.component_at(1))) == "RequiredBaseComponent",
                    "requirement keeps its second serialized slot");

        scene.destroy();
        std::cout << "  Serialized requirement ordering: PASS\n";
        return 0;
    }

    int test_requirement_cycle_blocks_add() {
        std::cout << "Testing component dependency cycle detection...\n";

        termin::TcSceneRef scene = termin::TcSceneRef::create("requirements_cycle");
        termin::Entity entity = scene.create_entity("entity");

        auto* cycle_a = create_registered_component<CycleAComponent>("CycleAComponent");
        TEST_ASSERT(cycle_a != nullptr, "cycle component created");
        entity.add_component(cycle_a);

        TEST_ASSERT(entity.get_component_by_type_name("CycleAComponent") == nullptr, "cycle root component not added");
        TEST_ASSERT(entity.get_component_by_type_name("CycleBComponent") == nullptr,
                    "cycle dependency component not added");

        scene.destroy();
        std::cout << "  Dependency cycle detection: PASS\n";
        return 0;
    }

    int test_unknown_only_deserialization() {
        std::cout << "Testing UnknownOnly component deserialization...\n";

        termin::TcSceneRef scene = termin::TcSceneRef::create("unknown_only");
        const std::string json = R"({
        "entities": [{
            "uuid": "11111111-1111-1111-1111-111111111111",
            "name": "entity",
            "components": [{
                "type": "ReloadableComponent",
                "data": { "value": 987 }
            }]
        }]
    })";

        scene.from_json_string(json, termin::ComponentDeserializationMode::UnknownOnly);

        const auto entities = scene.get_all_entities();
        TEST_ASSERT(entities.size() == 1, "single entity created");
        termin::Entity entity = entities.front();
        TEST_ASSERT(entity.valid(), "entity created");
        TEST_ASSERT(entity.get_component_by_type_name("ReloadableComponent") == nullptr,
                    "registered component not instantiated in UnknownOnly");

        tc_component* unknown_tc = entity.get_component_by_type_name("UnknownComponent");
        TEST_ASSERT(unknown_tc != nullptr, "UnknownComponent created");

        auto* unknown = static_cast<termin::UnknownComponent*>(termin::CxxComponent::from_tc(unknown_tc));
        TEST_ASSERT(unknown != nullptr, "UnknownComponent cast succeeds");
        TEST_ASSERT(unknown->original_type == "ReloadableComponent", "original type preserved in UnknownOnly");
        TEST_ASSERT(unknown->original_data.type == TC_VALUE_DICT, "original data stored as dict");

        tc_value* stored_value = tc_value_dict_get(&unknown->original_data, "value");
        TEST_ASSERT(stored_value != nullptr, "stored value present");
        TEST_ASSERT(stored_value->type == TC_VALUE_INT, "stored value is int");
        TEST_ASSERT(stored_value->data.i == 987, "stored value preserved");

        scene.destroy();
        std::cout << "  UnknownOnly deserialization: PASS\n";
        return 0;
    }

    int test_unknown_only_auto_upgrade_keeps_default_enabled() {
        std::cout << "Testing UnknownOnly auto-upgrade preserves default enabled...\n";

        termin::TcSceneRef scene = termin::TcSceneRef::create("unknown_only_enabled_default");
        const std::string json = R"({
        "entities": [{
            "uuid": "12121212-1212-1212-1212-121212121212",
            "name": "entity",
            "components": [{
                "type": "ReloadableComponent",
                "data": { "value": 44 }
            }]
        }]
    })";

        scene.from_json_string(
            json, termin::ComponentDeserializationMode::UnknownOnly, termin::UnknownUpgradeStrategy{}, true);

        const auto entities = scene.get_all_entities();
        TEST_ASSERT(entities.size() == 1, "single entity created");
        termin::Entity entity = entities.front();
        TEST_ASSERT(entity.valid(), "entity created");
        TEST_ASSERT(entity.get_component_by_type_name("UnknownComponent") == nullptr, "UnknownComponent upgraded away");

        auto* restored = dynamic_cast<ReloadableComponent*>(entity.get_component<ReloadableComponent>());
        TEST_ASSERT(restored != nullptr, "component restored");
        TEST_ASSERT(restored->value == 44, "component data restored");
        TEST_ASSERT(restored->enabled(), "default enabled preserved after UnknownOnly upgrade");

        scene.destroy();
        std::cout << "  UnknownOnly auto-upgrade default enabled: PASS\n";
        return 0;
    }

    int test_unknown_upgrade_is_lossless_on_schema_errors() {
        std::cout << "Testing UnknownComponent lossless restore failures...\n";

        for (size_t case_index = 0; case_index < 2; ++case_index) {
            termin::TcSceneRef scene = termin::TcSceneRef::create("lossless_restore_failure");
            termin::Entity entity = scene.create_entity("entity");
            tc_component* unknown_tc = tc_component_registry_create("UnknownComponent");
            TEST_ASSERT(unknown_tc != nullptr, "UnknownComponent created for failure case");
            auto* unknown = static_cast<termin::UnknownComponent*>(termin::CxxComponent::from_tc(unknown_tc));
            TEST_ASSERT(unknown != nullptr, "UnknownComponent cast for failure case");
            unknown->original_type = "ReloadableComponent";
            tc_value_free(&unknown->original_data);
            unknown->original_data = tc_value_dict_new();
            if (case_index == 0) {
                tc_value_dict_set(&unknown->original_data, "value", tc_value_string("not-an-int"));
            } else {
                tc_value_dict_set(&unknown->original_data, "value", tc_value_int(41));
                tc_value_dict_set(&unknown->original_data, "removed_field", tc_value_int(99));
            }
            tc_value original_copy = tc_value_copy(&unknown->original_data);
            entity.add_component_ptr(unknown_tc);

            std::string error;
            TEST_ASSERT(!termin::upgrade_unknown_component_ref(entity, unknown_tc, &error), "invalid payload rejected");
            TEST_ASSERT(!error.empty(), "restore failure has diagnostic");
            TEST_ASSERT(entity.component_count() == 1, "no partial replacement attached");
            TEST_ASSERT(entity.get_component_by_type_name("UnknownComponent") == unknown_tc,
                        "original placeholder remains attached");
            TEST_ASSERT(entity.get_component_by_type_name("ReloadableComponent") == nullptr,
                        "candidate component remains unattached");
            TEST_ASSERT(tc_value_equals(&unknown->original_data, &original_copy),
                        "original payload remains byte-for-byte equivalent");

            tc_value_free(&original_copy);
            scene.destroy();
        }

        std::cout << "  UnknownComponent lossless restore failures: PASS\n";
        return 0;
    }

    int test_custom_upgrade_strategy() {
        std::cout << "Testing UnknownOnly custom upgrade strategy...\n";

        termin::TcSceneRef scene = termin::TcSceneRef::create("custom_upgrade");
        const std::string json = R"({
        "entities": [{
            "uuid": "22222222-2222-2222-2222-222222222222",
            "name": "entity",
            "components": [{
                "type": "ReloadableComponent",
                "data": { "value": 654 }
            }]
        }]
    })";

        termin::UnknownUpgradeStrategy strategy = [](const termin::UnknownComponent& unknown,
                                                     const termin::Entity&,
                                                     const termin::TcSceneRef&) -> termin::UnknownUpgradeDecision {
            if (unknown.original_type != "ReloadableComponent") {
                return termin::UnknownUpgradeDecision::default_upgrade();
            }

            tc_value* value = tc_value_dict_get(const_cast<tc_value*>(&unknown.original_data), "value");
            if (value == nullptr || value->type != TC_VALUE_INT) {
                return termin::UnknownUpgradeDecision::skip();
            }

            tc_value target_data = tc_value_dict_new();
            tc_value_dict_set(&target_data, "amount", tc_value_int(value->data.i + 1));
            auto decision = termin::UnknownUpgradeDecision::custom("SecondaryComponent", &target_data);
            tc_value_free(&target_data);
            return decision;
        };

        scene.from_json_string(json, termin::ComponentDeserializationMode::UnknownOnly, strategy, true);

        const auto entities = scene.get_all_entities();
        TEST_ASSERT(entities.size() == 1, "single entity created");
        termin::Entity entity = entities.front();
        TEST_ASSERT(entity.valid(), "entity created");
        TEST_ASSERT(entity.get_component_by_type_name("UnknownComponent") == nullptr, "UnknownComponent upgraded away");

        auto* upgraded = dynamic_cast<SecondaryComponent*>(entity.get_component<SecondaryComponent>());
        TEST_ASSERT(upgraded != nullptr, "custom target component created");
        TEST_ASSERT(upgraded->amount == 655, "custom payload applied");

        scene.destroy();
        std::cout << "  UnknownOnly custom upgrade: PASS\n";
        return 0;
    }

    int test_custom_upgrade_from_unregistered_source_type() {
        std::cout << "Testing custom upgrade from unregistered source type...\n";

        termin::TcSceneRef scene = termin::TcSceneRef::create("custom_upgrade_foreign");
        const std::string json = R"({
        "entities": [{
            "uuid": "33333333-3333-3333-3333-333333333333",
            "name": "entity",
            "components": [{
                "type": "ForeignComponent",
                "data": { "value": 700 }
            }]
        }]
    })";

        termin::UnknownUpgradeStrategy strategy = [](const termin::UnknownComponent& unknown,
                                                     const termin::Entity&,
                                                     const termin::TcSceneRef&) -> termin::UnknownUpgradeDecision {
            if (unknown.original_type != "ForeignComponent") {
                return termin::UnknownUpgradeDecision::default_upgrade();
            }

            tc_value* value = tc_value_dict_get(const_cast<tc_value*>(&unknown.original_data), "value");
            if (value == nullptr || value->type != TC_VALUE_INT) {
                return termin::UnknownUpgradeDecision::skip();
            }

            tc_value target_data = tc_value_dict_new();
            tc_value_dict_set(&target_data, "amount", tc_value_int(value->data.i + 2));
            auto decision = termin::UnknownUpgradeDecision::custom("SecondaryComponent", &target_data);
            tc_value_free(&target_data);
            return decision;
        };

        scene.from_json_string(json, termin::ComponentDeserializationMode::UnknownOnly, strategy, true);

        const auto entities = scene.get_all_entities();
        TEST_ASSERT(entities.size() == 1, "single entity created");
        termin::Entity entity = entities.front();
        TEST_ASSERT(entity.valid(), "entity created");
        TEST_ASSERT(entity.get_component_by_type_name("UnknownComponent") == nullptr, "UnknownComponent upgraded away");

        auto* upgraded = dynamic_cast<SecondaryComponent*>(entity.get_component<SecondaryComponent>());
        TEST_ASSERT(upgraded != nullptr, "target component created from foreign source");
        TEST_ASSERT(upgraded->amount == 702, "custom payload applied from foreign source");

        scene.destroy();
        std::cout << "  Custom upgrade from unregistered source: PASS\n";
        return 0;
    }

    int test_component_degradation_prepare_is_all_or_zero() {
        std::cout << "Testing prepared UnknownComponent degradation failures...\n";

        for (size_t failure_index = 0; failure_index < 3; ++failure_index) {
            termin::TcSceneRef first = termin::TcSceneRef::create("prepare_first");
            termin::TcSceneRef second = termin::TcSceneRef::create("prepare_second");
            termin::Entity first_entity = first.create_entity("first");
            termin::Entity second_entity = second.create_entity("second");

            auto* first_component = create_registered_component<ReloadableComponent>("ReloadableComponent");
            auto* middle_component = create_registered_component<ReloadableComponent>("ReloadableComponent");
            auto* last_component = create_registered_component<ReloadableComponent>("ReloadableComponent");
            TEST_ASSERT(first_component && middle_component && last_component, "prepare test components created");
            first_entity.add_component(first_component);
            auto middle_entity = first.create_entity("middle");
            middle_entity.add_component(middle_component);
            second_entity.add_component(last_component);

            size_t serialize_call = 0;
            termin::UnknownComponentPreparationHooks hooks;
            hooks.serialize = [&](void* object, const char* type_name) {
                if (serialize_call++ == failure_index)
                    return tc_value_nil();
                return tc_inspect_serialize(object, type_name);
            };

            termin::UnknownComponentDegradationPlan plan;
            std::string error;
            TEST_ASSERT(
                !termin::prepare_components_to_unknown({first, second}, {"ReloadableComponent"}, plan, &error, hooks),
                "serialization failure rejects complete prepared batch");
            TEST_ASSERT(first_entity.get_component_by_type_name("UnknownComponent") == nullptr,
                        "serialization failure leaves first scene unchanged");
            TEST_ASSERT(second_entity.get_component_by_type_name("UnknownComponent") == nullptr,
                        "serialization failure leaves second scene unchanged");
            TEST_ASSERT(first_entity.component_at(0) == first_component->c_component() &&
                            middle_entity.component_at(0) == middle_component->c_component() &&
                            second_entity.component_at(0) == last_component->c_component(),
                        "serialization failure preserves every source identity");

            first.destroy();
            second.destroy();
        }

        for (size_t failure_index = 0; failure_index < 3; ++failure_index) {
            termin::TcSceneRef scene = termin::TcSceneRef::create("prepare_allocation");
            std::vector<termin::Entity> entities;
            for (int value = 0; value < 3; ++value) {
                auto* component = create_registered_component<ReloadableComponent>("ReloadableComponent");
                TEST_ASSERT(component != nullptr, "allocation test component created");
                component->value = value;
                entities.push_back(scene.create_entity("entity"));
                entities.back().add_component(component);
            }

            size_t factory_call = 0;
            termin::UnknownComponentPreparationHooks hooks;
            hooks.create_replacement = [&]() -> tc_component* {
                if (factory_call++ == failure_index)
                    return nullptr;
                return tc_component_registry_create("UnknownComponent");
            };

            termin::UnknownComponentDegradationPlan plan;
            std::string error;
            TEST_ASSERT(!termin::prepare_components_to_unknown({scene}, {"ReloadableComponent"}, plan, &error, hooks),
                        "replacement allocation failure rejects complete batch");
            for (auto& entity : entities) {
                TEST_ASSERT(entity.get_component_by_type_name("ReloadableComponent") != nullptr,
                            "allocation failure leaves entity unchanged");
                TEST_ASSERT(entity.component_count() == 1, "allocation failure preserves component count");
            }
            scene.destroy();
        }

        std::cout << "  Prepared failure atomicity: PASS\n";
        return 0;
    }

    int test_component_degradation_rejects_stale_plan() {
        std::cout << "Testing stale UnknownComponent degradation plan...\n";

        termin::TcSceneRef scene = termin::TcSceneRef::create("prepare_stale");
        termin::Entity entity = scene.create_entity("entity");
        auto* first = create_registered_component<ReloadableComponent>("ReloadableComponent");
        auto* second = create_registered_component<ReloadableComponent>("ReloadableComponent");
        TEST_ASSERT(first && second, "stale plan components created");
        entity.add_component(first);
        auto second_entity = scene.create_entity("second");
        second_entity.add_component(second);

        termin::UnknownComponentDegradationPlan plan;
        std::string error;
        TEST_ASSERT(termin::prepare_components_to_unknown({scene}, {"ReloadableComponent"}, plan, &error),
                    "component batch prepared");
        TEST_ASSERT(plan.size() == 2, "prepared plan contains both sources");

        second_entity.remove_component_ptr(second->c_component());
        TEST_ASSERT(!plan.commit(&error), "stale source prevents commit");
        TEST_ASSERT(entity.component_at(0) == first->c_component(), "stale commit performs zero prepared replacements");
        TEST_ASSERT(entity.get_component_by_type_name("UnknownComponent") == nullptr,
                    "stale commit publishes no placeholders");

        scene.destroy();
        std::cout << "  Stale plan rejection: PASS\n";
        return 0;
    }

    int test_component_is_a_after_rejected_parent_cycle() {
        std::cout << "Testing component inheritance after rejected runtime type cycle...\n";
        const char* root_name = "ComponentCycleGuardRoot";
        const char* child_name = "ComponentCycleGuardChild";
        tc_runtime_type_registry_unregister_type(child_name);
        tc_runtime_type_registry_unregister_type(root_name);

        auto root = termin::ComponentTypeDescriptorBuilder::abstract_native(root_name, "termin-scene-cycle-test");
        TEST_ASSERT(root.commit(), "cycle guard root registered");
        auto child =
            termin::ComponentTypeDescriptorBuilder::abstract_native(child_name, "termin-scene-cycle-test", root_name);
        TEST_ASSERT(child.commit(), "cycle guard child registered");
        termin::ComponentTypeDescriptorBuilder rejected(
            root_name, "termin-scene-cycle-test", child_name, tc_runtime_owned_factory{}, TC_CXX_COMPONENT, true, true);
        TEST_ASSERT(!rejected.commit(), "duplicate descriptor cannot introduce a cycle");
        TEST_ASSERT(tc_component_registry_is_a(child_name, root_name),
                    "valid inheritance remains queryable after rejection");
        TEST_ASSERT(!tc_component_registry_is_a(root_name, child_name),
                    "rejected mutation does not change inheritance");

        tc_runtime_type_registry_unregister_type(child_name);
        tc_runtime_type_registry_unregister_type(root_name);
        std::cout << "  Component inheritance cycle guard: PASS\n";
        return 0;
    }

    int test_component_descriptor_failure_is_atomic() {
        const char* type_name = "RejectedComponentDescriptor";
        tc_runtime_type_registry_unregister_type(type_name);
        auto descriptor = termin::ComponentTypeDescriptorBuilder::native<ReloadableComponent>(
            type_name, "termin-scene-test", "MissingComponentDescriptorParent");
        (void)descriptor.inspect().add<ReloadableComponent, int>(
            &ReloadableComponent::value, tc::InspectFieldSpec{type_name, "value", "Value", "int"});
        TEST_ASSERT(!descriptor.commit(), "descriptor with missing parent rejected");
        TEST_ASSERT(!tc_runtime_type_registry_has_type(type_name), "runtime type not published");
        TEST_ASSERT(!tc_component_registry_has(type_name), "component facet not published");
        TEST_ASSERT(!tc::InspectRegistry::instance().has_type(type_name), "inspect facet not published");
        return 0;
    }

} // namespace

int main() {
    tc::init_cpp_inspect_vtable();
    tc::register_builtin_cpp_kinds();
    termin::register_builtin_scene_component_types();
    if (!register_test_component_types()) {
        std::cerr << "FAIL: test component descriptors were not committed\n";
        return 1;
    }

    int result = 0;
    result |= test_cpp_inspect_registry_roundtrip();
    result |= test_degrade_upgrade_roundtrip();
    result |= test_degrade_filtering();
    result |= test_upgrade_requires_registered_type();
    result |= test_auto_add_required_component();
    result |= test_requirement_satisfied_by_derived_component();
    result |= test_serialized_requirements_load_before_dependents();
    result |= test_requirement_cycle_blocks_add();
    result |= test_unknown_only_deserialization();
    result |= test_unknown_only_auto_upgrade_keeps_default_enabled();
    result |= test_unknown_upgrade_is_lossless_on_schema_errors();
    result |= test_custom_upgrade_strategy();
    result |= test_custom_upgrade_from_unregistered_source_type();
    result |= test_module_owner_registration_cleanup();
    result |= test_module_owner_cleanup_prepares_live_components();
    result |= test_registered_component_degradation_uses_runtime_instance_lists();
    result |= test_component_degradation_prepare_is_all_or_zero();
    result |= test_component_degradation_rejects_stale_plan();
    result |= test_component_is_a_after_rejected_parent_cycle();
    result |= test_component_descriptor_failure_is_atomic();

    if (result == 0) {
        std::cout << "\nAll UnknownComponent tests passed.\n";
    }

    return result;
}
