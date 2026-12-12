#include "tc_hash_map_internal.h"
#include <stdlib.h>
#include <tcbase/tc_log.h>

// ============================================================================
// Hash functions
// ============================================================================

// FNV-1a hash for strings
static uint64_t hash_string(const char* str) {
    uint64_t hash = 14695981039346656037ULL; // FNV offset basis
    while (*str) {
        hash ^= (uint8_t)*str++;
        hash *= 1099511628211ULL; // FNV prime
    }
    return hash;
}

// Simple hash for uint32
static uint64_t hash_u32(uint32_t key) {
    uint64_t x = key;
    x = (x ^ (x >> 16)) * 0x45d9f3bULL;
    x = (x ^ (x >> 16)) * 0x45d9f3bULL;
    x = x ^ (x >> 16);
    return x;
}

// ============================================================================
// tc_str_map implementation
// ============================================================================

#define STR_MAP_EMPTY 0
#define STR_MAP_OCCUPIED 1
#define STR_MAP_DELETED 2

typedef struct {
    char* key;
    uint64_t value;
    uint8_t state;
} str_entry;

struct tc_str_map {
    str_entry* entries;
    size_t capacity;
    size_t count;
    size_t deleted;
};

static size_t next_power_of_2(size_t n) {
    size_t p = 1;
    while (p < n) {
        if (p > SIZE_MAX / 2)
            return 0;
        p <<= 1;
    }
    return p;
}

tc_str_map* tc_str_map_new(size_t initial_capacity) {
    tc_str_map* map = (tc_str_map*)calloc(1, sizeof(tc_str_map));
    if (!map)
        return NULL;

    size_t cap = next_power_of_2(initial_capacity < 8 ? 8 : initial_capacity);
    if (!cap || cap > SIZE_MAX / sizeof(*map->entries)) {
        free(map);
        return NULL;
    }
    map->entries = (str_entry*)calloc(cap, sizeof(str_entry));
    if (!map->entries) {
        free(map);
        return NULL;
    }
    map->capacity = cap;
    map->count = 0;
    map->deleted = 0;
    return map;
}

void tc_str_map_free(tc_str_map* map) {
    if (!map)
        return;
    if (map->entries) {
        for (size_t i = 0; i < map->capacity; i++) {
            if (map->entries[i].state == STR_MAP_OCCUPIED) {
                free(map->entries[i].key);
            }
        }
        free(map->entries);
    }
    free(map);
}

// A table with many deleted keys can be compacted without growing it.
// Every entry is larger than seven bytes, so capacity * 7 fits in size_t.
static size_t insertion_capacity(size_t capacity, size_t count) {
    return count < capacity / 2 ? capacity : capacity * 2;
}

static bool str_map_resize(tc_str_map* map, tc_calloc_fn allocate) {
    size_t capacity = insertion_capacity(map->capacity, map->count);
    str_entry* entries = allocate(capacity, sizeof(*entries));
    if (!entries)
        return false;

    // Transfer the owned keys directly. Rehashing performs no further allocations.
    size_t mask = capacity - 1;
    for (size_t i = 0; i < map->capacity; ++i) {
        str_entry entry = map->entries[i];
        if (entry.state != STR_MAP_OCCUPIED)
            continue;
        size_t pos = hash_string(entry.key) & mask;
        while (entries[pos].state == STR_MAP_OCCUPIED)
            pos = (pos + 1) & mask;
        entries[pos] = entry;
    }
    free(map->entries);
    map->entries = entries;
    map->capacity = capacity;
    map->deleted = 0;
    return true;
}

static str_entry* str_map_slot(tc_str_map* map, const char* key) {
    size_t mask = map->capacity - 1;
    size_t pos = hash_string(key) & mask;
    str_entry* deleted = NULL;
    for (size_t i = 0; i < map->capacity; ++i) {
        str_entry* entry = &map->entries[(pos + i) & mask];
        if (entry->state == STR_MAP_EMPTY)
            return deleted ? deleted : entry;
        if (entry->state == STR_MAP_DELETED) {
            if (!deleted)
                deleted = entry;
        } else if (strcmp(entry->key, key) == 0) {
            return entry;
        }
    }
    return deleted;
}

static bool str_map_store(tc_str_map* map, const char* key, uint64_t value, bool replace, tc_calloc_fn allocate) {
    str_entry* entry = str_map_slot(map, key);
    if (entry && entry->state == STR_MAP_OCCUPIED) {
        if (replace)
            entry->value = value;
        return replace;
    }

    if (map->count + map->deleted > map->capacity * 7 / 10) {
        if (!str_map_resize(map, allocate))
            return false;
        entry = str_map_slot(map, key);
    }
    if (!entry)
        return false;
    char* copy = tc_copy_string(key, allocate);
    if (!copy)
        return false;
    if (entry->state == STR_MAP_DELETED)
        --map->deleted;
    *entry = (str_entry){copy, value, STR_MAP_OCCUPIED};
    ++map->count;
    return true;
}

bool tc_str_map_insert_new(tc_str_map* map, const char* key, uint64_t value, tc_calloc_fn allocate) {
    return str_map_store(map, key, value, false, allocate);
}

void tc_str_map_set(tc_str_map* map, const char* key, uint64_t value) {
    if (map && key && !str_map_store(map, key, value, true, calloc))
        tc_log_error("[tc_str_map] failed to insert key");
}

bool tc_str_map_get(const tc_str_map* map, const char* key, uint64_t* out_value) {
    if (!map || !key)
        return false;

    uint64_t hash = hash_string(key);
    size_t mask = map->capacity - 1;
    size_t idx = hash & mask;

    for (size_t i = 0; i < map->capacity; i++) {
        size_t probe = (idx + i) & mask;
        const str_entry* e = &map->entries[probe];

        if (e->state == STR_MAP_EMPTY) {
            return false;
        } else if (e->state == STR_MAP_OCCUPIED && strcmp(e->key, key) == 0) {
            if (out_value)
                *out_value = e->value;
            return true;
        }
    }
    return false;
}

bool tc_str_map_remove(tc_str_map* map, const char* key) {
    if (!map || !key)
        return false;

    uint64_t hash = hash_string(key);
    size_t mask = map->capacity - 1;
    size_t idx = hash & mask;

    for (size_t i = 0; i < map->capacity; i++) {
        size_t probe = (idx + i) & mask;
        str_entry* e = &map->entries[probe];

        if (e->state == STR_MAP_EMPTY) {
            return false;
        } else if (e->state == STR_MAP_OCCUPIED && strcmp(e->key, key) == 0) {
            free(e->key);
            e->key = NULL;
            e->state = STR_MAP_DELETED;
            map->count--;
            map->deleted++;
            return true;
        }
    }
    return false;
}

size_t tc_str_map_count(const tc_str_map* map) {
    return map ? map->count : 0;
}

void tc_str_map_clear(tc_str_map* map) {
    if (!map)
        return;
    for (size_t i = 0; i < map->capacity; i++) {
        if (map->entries[i].state == STR_MAP_OCCUPIED) {
            free(map->entries[i].key);
        }
        map->entries[i].key = NULL;
        map->entries[i].state = STR_MAP_EMPTY;
    }
    map->count = 0;
    map->deleted = 0;
}

// ============================================================================
// tc_u32_map implementation
// ============================================================================

#define U32_MAP_EMPTY 0xFFFFFFFF
#define U32_MAP_DELETED 0xFFFFFFFE

typedef struct {
    uint32_t key;
    uint64_t value;
} u32_entry;

struct tc_u32_map {
    u32_entry* entries;
    size_t capacity;
    size_t count;
    size_t deleted;
};

tc_u32_map* tc_u32_map_new(size_t initial_capacity) {
    tc_u32_map* map = (tc_u32_map*)calloc(1, sizeof(tc_u32_map));
    if (!map)
        return NULL;

    size_t cap = next_power_of_2(initial_capacity < 8 ? 8 : initial_capacity);
    if (!cap || cap > SIZE_MAX / sizeof(*map->entries)) {
        free(map);
        return NULL;
    }
    map->entries = (u32_entry*)malloc(cap * sizeof(u32_entry));
    if (!map->entries) {
        free(map);
        return NULL;
    }

    for (size_t i = 0; i < cap; i++) {
        map->entries[i].key = U32_MAP_EMPTY;
    }

    map->capacity = cap;
    map->count = 0;
    map->deleted = 0;
    return map;
}

void tc_u32_map_free(tc_u32_map* map) {
    if (!map)
        return;
    free(map->entries);
    free(map);
}

static bool u32_map_resize(tc_u32_map* map, tc_calloc_fn allocate) {
    size_t capacity = insertion_capacity(map->capacity, map->count);
    u32_entry* entries = allocate(capacity, sizeof(*entries));
    if (!entries)
        return false;
    for (size_t i = 0; i < capacity; ++i)
        entries[i].key = U32_MAP_EMPTY;

    size_t mask = capacity - 1;
    for (size_t i = 0; i < map->capacity; ++i) {
        u32_entry entry = map->entries[i];
        if (entry.key == U32_MAP_EMPTY || entry.key == U32_MAP_DELETED)
            continue;
        size_t pos = hash_u32(entry.key) & mask;
        while (entries[pos].key != U32_MAP_EMPTY)
            pos = (pos + 1) & mask;
        entries[pos] = entry;
    }
    free(map->entries);
    map->entries = entries;
    map->capacity = capacity;
    map->deleted = 0;
    return true;
}

static u32_entry* u32_map_slot(tc_u32_map* map, uint32_t key) {
    size_t mask = map->capacity - 1;
    size_t pos = hash_u32(key) & mask;
    u32_entry* deleted = NULL;
    for (size_t i = 0; i < map->capacity; ++i) {
        u32_entry* entry = &map->entries[(pos + i) & mask];
        if (entry->key == U32_MAP_EMPTY)
            return deleted ? deleted : entry;
        if (entry->key == key)
            return entry;
        if (!deleted && entry->key == U32_MAP_DELETED)
            deleted = entry;
    }
    return deleted;
}

static bool u32_map_store(tc_u32_map* map, uint32_t key, uint64_t value, bool replace, tc_calloc_fn allocate) {
    if (key == U32_MAP_EMPTY || key == U32_MAP_DELETED)
        return false;
    u32_entry* entry = u32_map_slot(map, key);
    if (entry && entry->key == key) {
        if (replace)
            entry->value = value;
        return replace;
    }
    if (map->count + map->deleted > map->capacity * 7 / 10) {
        if (!u32_map_resize(map, allocate))
            return false;
        entry = u32_map_slot(map, key);
    }
    if (!entry)
        return false;
    if (entry->key == U32_MAP_DELETED)
        --map->deleted;
    *entry = (u32_entry){key, value};
    ++map->count;
    return true;
}

bool tc_u32_map_insert_new(tc_u32_map* map, uint32_t key, uint64_t value, tc_calloc_fn allocate) {
    return u32_map_store(map, key, value, false, allocate);
}

void tc_u32_map_set(tc_u32_map* map, uint32_t key, uint64_t value) {
    if (!map || key == U32_MAP_EMPTY || key == U32_MAP_DELETED)
        return;
    if (!u32_map_store(map, key, value, true, calloc))
        tc_log_error("[tc_u32_map] failed to insert key %u", key);
}

bool tc_u32_map_get(const tc_u32_map* map, uint32_t key, uint64_t* out_value) {
    if (!map)
        return false;
    if (key == U32_MAP_EMPTY || key == U32_MAP_DELETED)
        return false;

    uint64_t hash = hash_u32(key);
    size_t mask = map->capacity - 1;
    size_t idx = hash & mask;

    for (size_t i = 0; i < map->capacity; i++) {
        size_t probe = (idx + i) & mask;
        const u32_entry* e = &map->entries[probe];

        if (e->key == U32_MAP_EMPTY) {
            return false;
        } else if (e->key == key) {
            if (out_value)
                *out_value = e->value;
            return true;
        }
    }
    return false;
}

bool tc_u32_map_remove(tc_u32_map* map, uint32_t key) {
    if (!map)
        return false;
    if (key == U32_MAP_EMPTY || key == U32_MAP_DELETED)
        return false;

    uint64_t hash = hash_u32(key);
    size_t mask = map->capacity - 1;
    size_t idx = hash & mask;

    for (size_t i = 0; i < map->capacity; i++) {
        size_t probe = (idx + i) & mask;
        u32_entry* e = &map->entries[probe];

        if (e->key == U32_MAP_EMPTY) {
            return false;
        } else if (e->key == key) {
            e->key = U32_MAP_DELETED;
            map->count--;
            map->deleted++;
            return true;
        }
    }
    return false;
}

size_t tc_u32_map_count(const tc_u32_map* map) {
    return map ? map->count : 0;
}

void tc_u32_map_clear(tc_u32_map* map) {
    if (!map)
        return;
    for (size_t i = 0; i < map->capacity; i++) {
        map->entries[i].key = U32_MAP_EMPTY;
    }
    map->count = 0;
    map->deleted = 0;
}

// ============================================================================
// tc_u64_map implementation
// ============================================================================

#define U64_MAP_EMPTY 0xFFFFFFFFFFFFFFFFULL
#define U64_MAP_DELETED 0xFFFFFFFFFFFFFFFEULL

typedef struct {
    uint64_t key;
    uint64_t value;
} u64_entry;

struct tc_u64_map {
    u64_entry* entries;
    size_t capacity;
    size_t count;
    size_t deleted;
};

// splitmix64 hash
static uint64_t hash_u64(uint64_t x) {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

tc_u64_map* tc_u64_map_new(size_t initial_capacity) {
    tc_u64_map* map = (tc_u64_map*)calloc(1, sizeof(tc_u64_map));
    if (!map)
        return NULL;

    size_t cap = next_power_of_2(initial_capacity < 8 ? 8 : initial_capacity);
    if (!cap || cap > SIZE_MAX / sizeof(*map->entries)) {
        free(map);
        return NULL;
    }
    map->entries = (u64_entry*)malloc(cap * sizeof(u64_entry));
    if (!map->entries) {
        free(map);
        return NULL;
    }

    for (size_t i = 0; i < cap; i++) {
        map->entries[i].key = U64_MAP_EMPTY;
    }

    map->capacity = cap;
    map->count = 0;
    map->deleted = 0;
    return map;
}

void tc_u64_map_free(tc_u64_map* map) {
    if (!map)
        return;
    free(map->entries);
    free(map);
}

static void u64_map_resize(tc_u64_map* map, size_t new_capacity) {
    u64_entry* old_entries = map->entries;
    size_t old_capacity = map->capacity;

    map->entries = (u64_entry*)calloc(new_capacity, sizeof(u64_entry));
    if (!map->entries) {
        map->entries = old_entries;
        return;
    }

    for (size_t i = 0; i < new_capacity; i++) {
        map->entries[i].key = U64_MAP_EMPTY;
    }

    map->capacity = new_capacity;
    map->count = 0;
    map->deleted = 0;

    for (size_t i = 0; i < old_capacity; i++) {
        if (old_entries[i].key != U64_MAP_EMPTY && old_entries[i].key != U64_MAP_DELETED) {
            tc_u64_map_set(map, old_entries[i].key, old_entries[i].value);
        }
    }
    free(old_entries);
}

void tc_u64_map_set(tc_u64_map* map, uint64_t key, uint64_t value) {
    if (!map)
        return;
    if (key == U64_MAP_EMPTY || key == U64_MAP_DELETED)
        return;

    if ((map->count + map->deleted) * 10 > map->capacity * 7) {
        u64_map_resize(map, map->capacity * 2);
    }

    uint64_t h = hash_u64(key);
    size_t mask = map->capacity - 1;
    size_t idx = h & mask;
    size_t first_deleted = SIZE_MAX;

    for (size_t i = 0; i < map->capacity; i++) {
        size_t probe = (idx + i) & mask;
        u64_entry* e = &map->entries[probe];

        if (e->key == U64_MAP_EMPTY) {
            if (first_deleted != SIZE_MAX) {
                probe = first_deleted;
                e = &map->entries[probe];
                map->deleted--;
            }
            e->key = key;
            e->value = value;
            map->count++;
            return;
        } else if (e->key == U64_MAP_DELETED) {
            if (first_deleted == SIZE_MAX)
                first_deleted = probe;
        } else if (e->key == key) {
            e->value = value;
            return;
        }
    }
}

bool tc_u64_map_get(const tc_u64_map* map, uint64_t key, uint64_t* out_value) {
    if (!map)
        return false;
    if (key == U64_MAP_EMPTY || key == U64_MAP_DELETED)
        return false;

    uint64_t h = hash_u64(key);
    size_t mask = map->capacity - 1;
    size_t idx = h & mask;

    for (size_t i = 0; i < map->capacity; i++) {
        size_t probe = (idx + i) & mask;
        const u64_entry* e = &map->entries[probe];

        if (e->key == U64_MAP_EMPTY) {
            return false;
        } else if (e->key == key) {
            if (out_value)
                *out_value = e->value;
            return true;
        }
    }
    return false;
}

bool tc_u64_map_remove(tc_u64_map* map, uint64_t key) {
    if (!map)
        return false;
    if (key == U64_MAP_EMPTY || key == U64_MAP_DELETED)
        return false;

    uint64_t h = hash_u64(key);
    size_t mask = map->capacity - 1;
    size_t idx = h & mask;

    for (size_t i = 0; i < map->capacity; i++) {
        size_t probe = (idx + i) & mask;
        u64_entry* e = &map->entries[probe];

        if (e->key == U64_MAP_EMPTY) {
            return false;
        } else if (e->key == key) {
            e->key = U64_MAP_DELETED;
            map->count--;
            map->deleted++;
            return true;
        }
    }
    return false;
}

size_t tc_u64_map_count(const tc_u64_map* map) {
    return map ? map->count : 0;
}

void tc_u64_map_clear(tc_u64_map* map) {
    if (!map)
        return;
    for (size_t i = 0; i < map->capacity; i++) {
        map->entries[i].key = U64_MAP_EMPTY;
    }
    map->count = 0;
    map->deleted = 0;
}
