#include "inspect/tc_inspect.h"
#include "inspect/tc_inspect_init.h"
#include "inspect/tc_kind.h"

#include <string.h>

#include "guard_c.h"

typedef struct {
    int64_t value;
    int action_called;
} mock_dispatch_obj;

static bool mock_has_type(const char* type_name, void* ctx) {
    (void)ctx;
    return type_name && strcmp(type_name, "MockDispatchType") == 0;
}

static const char* mock_get_parent(const char* type_name, void* ctx) {
    (void)type_name;
    (void)ctx;
    return NULL;
}

static size_t mock_field_count(const char* type_name, void* ctx) {
    (void)ctx;
    if (!type_name || strcmp(type_name, "MockDispatchType") != 0)
        return 0;
    return 1;
}

static bool mock_get_field(const char* type_name, size_t index, tc_field_info* out, void* ctx) {
    (void)ctx;
    if (!out || !type_name || strcmp(type_name, "MockDispatchType") != 0 || index != 0)
        return false;
    out->path = "value";
    out->label = "Value";
    out->kind = "int";
    out->min = 0.0;
    out->max = 10000.0;
    out->step = 1.0;
    out->is_serializable = true;
    out->is_inspectable = true;
    out->choices = NULL;
    out->choice_count = 0;
    return true;
}

static bool mock_find_field(const char* type_name, const char* path, tc_field_info* out, void* ctx) {
    (void)ctx;
    if (!out || !type_name || !path)
        return false;
    if (strcmp(type_name, "MockDispatchType") != 0)
        return false;
    if (strcmp(path, "value") != 0)
        return false;
    return mock_get_field(type_name, 0, out, ctx);
}

static tc_value mock_get(void* obj, const char* type_name, const char* path, void* ctx) {
    (void)ctx;
    if (!obj || !type_name || !path)
        return tc_value_nil();
    if (strcmp(type_name, "MockDispatchType") != 0 || strcmp(path, "value") != 0)
        return tc_value_nil();
    return tc_value_int(((mock_dispatch_obj*)obj)->value);
}

static bool mock_set(void* obj, const char* type_name, const char* path, tc_value value, void* context, void* ctx) {
    (void)context;
    (void)ctx;
    if (!obj || !type_name || !path)
        return false;
    if (strcmp(type_name, "MockDispatchType") != 0 || strcmp(path, "value") != 0)
        return false;
    if (value.type != TC_VALUE_INT)
        return false;
    ((mock_dispatch_obj*)obj)->value = value.data.i;
    return true;
}

static void mock_action(void* obj, const char* type_name, const char* path, void* ctx) {
    (void)ctx;
    if (!obj || !type_name || !path)
        return;
    if (strcmp(type_name, "MockDispatchType") != 0 || strcmp(path, "value") != 0)
        return;
    ((mock_dispatch_obj*)obj)->action_called = 1;
}

GUARD_C_TEST(test_inspect_dispatcher) {
    tc_inspect_lang_vtable vtable = {mock_has_type,
                                     mock_get_parent,
                                     mock_field_count,
                                     mock_get_field,
                                     mock_find_field,
                                     mock_get,
                                     mock_set,
                                     mock_action,
                                     NULL,
                                     NULL};

    tc_inspect_set_lang_vtable(TC_INSPECT_LANG_C, &vtable);
    GUARD_C_CHECK(tc_inspect_has_type("MockDispatchType"));
    GUARD_C_CHECK_EQ_SIZE(1, tc_inspect_field_count("MockDispatchType"));

    mock_dispatch_obj obj = {11, 0};
    tc_value v = tc_inspect_get(&obj, "MockDispatchType", "value");
    GUARD_C_CHECK(v.type == TC_VALUE_INT && v.data.i == 11);
    tc_value_free(&v);

    tc_value set_v = tc_value_int(77);
    tc_inspect_set(&obj, "MockDispatchType", "value", set_v, NULL);
    tc_value_free(&set_v);
    GUARD_C_CHECK(obj.value == 77);

    tc_inspect_action(&obj, "MockDispatchType", "value");
    GUARD_C_CHECK_EQ_INT(1, obj.action_called);

    tc_inspect_cleanup();
    return 0;
}

GUARD_C_TEST(test_kind_parse) {
    char container[32];
    char element[32];
    bool ok = tc_kind_parse("list[entity_handle]", container, sizeof(container), element, sizeof(element));
    GUARD_C_REQUIRE(ok);
    GUARD_C_CHECK_STREQ("list", container);
    GUARD_C_CHECK_STREQ("entity_handle", element);
    return 0;
}

static size_t mock_kind_list(const char** names, size_t capacity, void* ctx) {
    (void)ctx;
    static const char* values[] = {"int", "MockOnly"};
    for (size_t i = 0; names && i < capacity && i < 2; ++i)
        names[i] = values[i];
    return 2;
}

GUARD_C_TEST(test_kind_list_all) {
    tc_kind_cleanup();
    GUARD_C_CHECK_EQ_SIZE(0, tc_kind_list_all(NULL, 0));
    tc_inspect_kind_core_init();
    const size_t count = tc_kind_list_all(NULL, 0);
    const char* names[128] = {0};
    GUARD_C_REQUIRE(count > 0 && count < 128);
    GUARD_C_CHECK_EQ_SIZE(count, tc_kind_list_all(names, 128));
    for (size_t i = 0; i < count; ++i) {
        GUARD_C_REQUIRE(names[i] && tc_kind_has_lang(names[i], TC_KIND_LANG_CPP));
        GUARD_C_CHECK(i == 0 || strcmp(names[i - 1], names[i]) < 0);
    }

    tc_kind_lang_registry registry = {0};
    registry.list = mock_kind_list;
    tc_kind_set_lang_registry(TC_KIND_LANG_C, &registry);
    GUARD_C_CHECK_EQ_SIZE(count + 1, tc_kind_list_all(NULL, 128));
    GUARD_C_CHECK_EQ_SIZE(count + 1, tc_kind_list_all(names, 128));
    size_t mock_count = 0, int_count = 0;
    for (size_t i = 0; i <= count; ++i) {
        GUARD_C_REQUIRE(names[i]);
        mock_count += strcmp(names[i], "MockOnly") == 0;
        int_count += strcmp(names[i], "int") == 0;
    }
    GUARD_C_CHECK_EQ_SIZE(1, mock_count);
    GUARD_C_CHECK_EQ_SIZE(1, int_count);
    const char* prefix[2] = {NULL, "untouched"};
    GUARD_C_CHECK_EQ_SIZE(count + 1, tc_kind_list_all(prefix, 0));
    GUARD_C_CHECK(prefix[0] == NULL);
    GUARD_C_CHECK_EQ_SIZE(count + 1, tc_kind_list_all(prefix, 1));
    GUARD_C_CHECK_STREQ(names[0], prefix[0]);
    GUARD_C_CHECK_STREQ("untouched", prefix[1]);

    tc_kind_cleanup();
    GUARD_C_CHECK_EQ_SIZE(0, tc_kind_list_all(NULL, 0));
    tc_inspect_kind_core_init();
    GUARD_C_CHECK_EQ_SIZE(count, tc_kind_list_all(names, 128));
    GUARD_C_CHECK(tc_kind_exists(names[0]));
    tc_kind_cleanup();
    return 0;
}

int main(int argc, char** argv) {
    GUARD_C_BEGIN_ARGS(argc, argv);
    GUARD_C_RUN(test_inspect_dispatcher);
    GUARD_C_RUN(test_kind_parse);
    GUARD_C_RUN(test_kind_list_all);
    return GUARD_C_END();
}
