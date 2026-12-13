#include "guard_c.h"
#include <stdio.h>
#include <string.h>
#include <tcbase/tc_resource.h>
#include <tcbase/tc_resource_store.h>

typedef struct loader_probe {
    char observed_uuid[TC_UUID_SIZE];
    int calls;
    bool result;
} loader_probe;

static bool probe_loader(const char* uuid, void* user_data) {
    loader_probe* probe = (loader_probe*)user_data;
    probe->calls++;
    tc_resource_copy_uuid(probe->observed_uuid, sizeof(probe->observed_uuid), uuid, "probe_loader");
    return probe->result;
}

GUARD_C_TEST(test_resource_loader_routing) {
    loader_probe first = {{0}, 0, true};
    loader_probe second = {{0}, 0, true};

    tc_resource_clear_loader();
    GUARD_C_CHECK(!tc_resource_request_load("missing"));

    tc_resource_set_loader(probe_loader, &first);
    GUARD_C_CHECK(tc_resource_request_load("first"));
    GUARD_C_CHECK(first.calls == 1);
    GUARD_C_CHECK(strcmp(first.observed_uuid, "first") == 0);

    tc_resource_set_loader(probe_loader, &second);
    GUARD_C_CHECK(tc_resource_request_load("second"));
    GUARD_C_CHECK(first.calls == 1);
    GUARD_C_CHECK(second.calls == 1);
    GUARD_C_CHECK(strcmp(second.observed_uuid, "second") == 0);

    tc_resource_clear_loader();
    GUARD_C_CHECK(!tc_resource_request_load("second"));

    return 0;
}

GUARD_C_TEST(test_resource_loader_preserves_registry_storage) {
    tc_resource_header header;
    loader_probe probe = {{0}, 0, false};
    tc_resource_header_init(&header, "lazy-resource");
    tc_resource_set_loader(probe_loader, &probe);

    GUARD_C_CHECK(!tc_resource_request_load(header.uuid));
    GUARD_C_CHECK(header.is_loaded == 0);
    GUARD_C_CHECK(strcmp(probe.observed_uuid, "lazy-resource") == 0);

    probe.result = true;
    GUARD_C_CHECK(tc_resource_request_load(header.uuid));
    // The routing layer does not mutate storage owned by a resource registry.
    GUARD_C_CHECK(header.is_loaded == 0);
    GUARD_C_CHECK(probe.calls == 2);

    tc_resource_clear_loader();
    return 0;
}

typedef struct test_payload {
    tc_resource_store* store;
    int* disposals;
    tc_handle* observed;
    int value;
} test_payload;

static test_payload* prepare(tc_resource_store* store, int value, int* disposals, tc_handle* observed) {
    test_payload* data = malloc(sizeof(*data));
    if (data)
        *data = (test_payload){store, disposals, observed, value};
    return data;
}

static void dispose(void* ptr) {
    test_payload* data = ptr;
    ++*data->disposals;
    // Reentrant lookup must see the completed transaction and never deadlock.
    *data->observed = tc_resource_store_find(data->store, "ship");
    free(data);
}

GUARD_C_TEST(test_resource_owners_and_snapshots) {
    tc_pool_generation_epoch epoch = {0};
    tc_resource_store* store = tc_resource_store_create(&epoch, dispose);
    GUARD_C_CHECK(store != NULL);
    tc_handle ship = tc_resource_store_declare(store, "ship");
    GUARD_C_CHECK(!tc_handle_is_invalid(ship));
    GUARD_C_CHECK(tc_handle_eq(ship, tc_resource_store_declare(store, "ship")));
    GUARD_C_CHECK(tc_resource_store_release(store, ship));
    GUARD_C_CHECK(!tc_resource_store_destroy(store));
    GUARD_C_CHECK(tc_resource_store_read(store, ship) == NULL);
    int first = 0, second = 0;
    tc_handle observed = TC_HANDLE_INVALID;
    GUARD_C_CHECK(tc_resource_store_publish(store, ship, 0, prepare(store, 11, &first, &observed)));
    const tc_resource_snapshot* a = tc_resource_store_read(store, ship);
    const tc_resource_snapshot* b = tc_resource_store_read(store, ship);
    GUARD_C_CHECK(a && b && tc_resource_snapshot_version(a) == 1);
    const test_payload* held = tc_resource_snapshot_data(a);

    tc_handle extras[128];
    for (int i = 0; i < 128; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "extra-%d", i);
        extras[i] = tc_resource_store_declare(store, name);
        GUARD_C_CHECK(!tc_handle_is_invalid(extras[i]));
    }
    GUARD_C_CHECK(tc_handle_eq(ship, tc_resource_store_find(store, "ship")));
    for (int i = 0; i < 128; ++i)
        GUARD_C_CHECK(tc_resource_store_release(store, extras[i]));

    GUARD_C_CHECK(tc_resource_store_publish(store, ship, 1, prepare(store, 22, &second, &observed)));
    GUARD_C_CHECK(first == 0 && second == 0);
    GUARD_C_CHECK(tc_resource_store_release(store, ship));
    GUARD_C_CHECK(second == 1 && tc_handle_is_invalid(observed));
    GUARD_C_CHECK(!tc_resource_store_acquire(store, ship));
    GUARD_C_CHECK(!tc_resource_store_destroy(store));
    tc_resource_snapshot_release(a);
    GUARD_C_CHECK(first == 0 && held == tc_resource_snapshot_data(b) && held->value == 11);
    tc_resource_snapshot_release(b);
    GUARD_C_CHECK(first == 1 && second == 1);
    GUARD_C_CHECK(tc_resource_store_destroy(store));

    store = tc_resource_store_create(&epoch, dispose);
    GUARD_C_CHECK(store != NULL);
    tc_handle again = tc_resource_store_declare(store, "ship");
    GUARD_C_CHECK(again.index == ship.index && again.generation > ship.generation);
    GUARD_C_CHECK(!tc_resource_store_acquire(store, ship));
    GUARD_C_CHECK(tc_resource_store_release(store, again));
    GUARD_C_CHECK(tc_resource_store_destroy(store));
    return 0;
}

GUARD_C_TEST(test_resource_publication_conflicts_and_unpublish) {
    tc_pool_generation_epoch epoch = {0};
    tc_resource_store* store = tc_resource_store_create(&epoch, dispose);
    GUARD_C_CHECK(store != NULL);
    int freed = 0, rejected = 0;
    tc_handle observed = TC_HANDLE_INVALID;
    tc_handle old = tc_resource_store_declare(store, "ship");
    GUARD_C_CHECK(tc_resource_store_publish(store, old, 0, prepare(store, 1, &freed, &observed)));
    GUARD_C_CHECK(!tc_resource_store_publish(store, old, 1, NULL));
    test_payload* candidate = prepare(store, 3, &rejected, &observed);
    GUARD_C_CHECK(candidate != NULL);
    GUARD_C_CHECK(tc_resource_store_publish(store, old, 1, prepare(store, 2, &freed, &observed)));
    GUARD_C_CHECK(freed == 1 && tc_handle_eq(observed, old));
    GUARD_C_CHECK(!tc_resource_store_publish(store, old, 1, candidate));
    GUARD_C_CHECK(tc_resource_store_unpublish(store, old));
    GUARD_C_CHECK(tc_handle_is_invalid(tc_resource_store_find(store, "ship")));
    tc_handle replacement = tc_resource_store_declare(store, "ship");
    GUARD_C_CHECK(!tc_handle_eq(replacement, old));
    GUARD_C_CHECK(!tc_resource_store_publish(store, old, 2, candidate));
    const tc_resource_snapshot* last = tc_resource_store_read(store, old);
    GUARD_C_CHECK(tc_resource_snapshot_version(last) == 2);
    GUARD_C_CHECK(((const test_payload*)tc_resource_snapshot_data(last))->value == 2);
    tc_resource_snapshot_release(last);
    GUARD_C_CHECK(tc_resource_store_release(store, old));
    GUARD_C_CHECK(freed == 2 && tc_handle_eq(observed, replacement));
    tc_handle reused = tc_resource_store_declare(store, "other");
    GUARD_C_CHECK(old.index == reused.index && old.generation != reused.generation);
    GUARD_C_CHECK(!tc_resource_store_acquire(store, old));
    GUARD_C_CHECK(!tc_resource_store_publish(store, old, 0, candidate));
    GUARD_C_CHECK(rejected == 0);
    dispose(candidate);
    GUARD_C_CHECK(rejected == 1);
    GUARD_C_CHECK(tc_resource_store_release(store, reused));
    GUARD_C_CHECK(tc_resource_store_release(store, replacement));
    GUARD_C_CHECK(tc_resource_store_destroy(store));
    return 0;
}

int main(int argc, char** argv) {
    GUARD_C_BEGIN_ARGS(argc, argv);
    GUARD_C_RUN(test_resource_loader_routing);
    GUARD_C_RUN(test_resource_loader_preserves_registry_storage);
    GUARD_C_RUN(test_resource_owners_and_snapshots);
    GUARD_C_RUN(test_resource_publication_conflicts_and_unpublish);
    return GUARD_C_END();
}
