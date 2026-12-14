#include <tcbase/tc_string.h>

#include <tcbase/tc_log.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static SRWLOCK g_intern_lock = SRWLOCK_INIT;
static void intern_lock(void) {
    AcquireSRWLockExclusive(&g_intern_lock);
}
static void intern_unlock(void) {
    ReleaseSRWLockExclusive(&g_intern_lock);
}
#else
#include <pthread.h>
static pthread_mutex_t g_intern_lock = PTHREAD_MUTEX_INITIALIZER;
static void intern_lock(void) {
    pthread_mutex_lock(&g_intern_lock);
}
static void intern_unlock(void) {
    pthread_mutex_unlock(&g_intern_lock);
}
#endif

#define TC_INTERN_INITIAL_BUCKET_COUNT 256u
#define TC_INTERN_MAX_LOAD_NUMERATOR 2u

typedef struct tc_intern_entry {
    struct tc_intern_entry* next;
    char str[];
} tc_intern_entry;

static tc_intern_entry** g_intern_buckets = NULL;
static size_t g_intern_bucket_count = 0;
static size_t g_intern_entry_count = 0;

static uint64_t tc_string_hash(const char* s) {
    uint64_t hash = 1469598103934665603ull;
    while (*s) {
        hash ^= (unsigned char)*s++;
        hash *= 1099511628211ull;
    }
    return hash;
}

static int tc_intern_init_table(void) {
    if (g_intern_buckets) {
        return 1;
    }

    g_intern_buckets = (tc_intern_entry**)calloc(TC_INTERN_INITIAL_BUCKET_COUNT, sizeof(tc_intern_entry*));
    if (!g_intern_buckets) {
        return 0;
    }

    g_intern_bucket_count = TC_INTERN_INITIAL_BUCKET_COUNT;
    return 1;
}

static int tc_intern_grow_table(void) {
    size_t new_bucket_count = g_intern_bucket_count * 2u;
    if (new_bucket_count <= g_intern_bucket_count) {
        return 0;
    }

    tc_intern_entry** new_buckets = (tc_intern_entry**)calloc(new_bucket_count, sizeof(tc_intern_entry*));
    if (!new_buckets) {
        return 0;
    }

    for (size_t i = 0; i < g_intern_bucket_count; ++i) {
        tc_intern_entry* entry = g_intern_buckets[i];
        while (entry) {
            tc_intern_entry* next = entry->next;
            size_t bucket = (size_t)(tc_string_hash(entry->str) % new_bucket_count);
            entry->next = new_buckets[bucket];
            new_buckets[bucket] = entry;
            entry = next;
        }
    }

    free(g_intern_buckets);
    g_intern_buckets = new_buckets;
    g_intern_bucket_count = new_bucket_count;
    return 1;
}

const char* tc_intern_string(const char* s) {
    if (!s) {
        return NULL;
    }

    const uint64_t hash = tc_string_hash(s);
    intern_lock();
    if (!tc_intern_init_table()) {
        intern_unlock();
        tc_log_error("tc_intern_string: failed to allocate initial string intern table");
        return NULL;
    }

    size_t bucket = (size_t)(hash % g_intern_bucket_count);

    for (tc_intern_entry* entry = g_intern_buckets[bucket]; entry; entry = entry->next) {
        if (strcmp(entry->str, s) == 0) {
            intern_unlock();
            return entry->str;
        }
    }

    const size_t old_count = g_intern_bucket_count;
    const int growth_failed = g_intern_entry_count >= old_count * TC_INTERN_MAX_LOAD_NUMERATOR &&
                              !tc_intern_grow_table();
    bucket = (size_t)(hash % g_intern_bucket_count);

    size_t len = strlen(s);
    tc_intern_entry* new_entry = (tc_intern_entry*)malloc(sizeof(tc_intern_entry) + len + 1u);
    if (!new_entry) {
        intern_unlock();
        tc_log_error("tc_intern_string: failed to allocate entry for '%s'", s);
        return NULL;
    }

    memcpy(new_entry->str, s, len + 1u);
    new_entry->next = g_intern_buckets[bucket];
    g_intern_buckets[bucket] = new_entry;
    ++g_intern_entry_count;
    intern_unlock();

    // Logging may itself intern strings.
    if (growth_failed)
        tc_log_error("tc_intern_string: failed to grow intern table from %zu buckets", old_count);
    return new_entry->str;
}

void tc_intern_cleanup(void) {
    if (!g_intern_buckets) {
        return;
    }

    for (size_t i = 0; i < g_intern_bucket_count; ++i) {
        tc_intern_entry* entry = g_intern_buckets[i];
        while (entry) {
            tc_intern_entry* next = entry->next;
            free(entry);
            entry = next;
        }
    }

    free(g_intern_buckets);
    g_intern_buckets = NULL;
    g_intern_bucket_count = 0;
    g_intern_entry_count = 0;
}

tc_intern_string_stats tc_intern_string_get_stats(void) {
    tc_intern_string_stats stats = {0};
    intern_lock();
    stats.entry_count = g_intern_entry_count;
    stats.bucket_count = g_intern_bucket_count;

    for (size_t i = 0; i < g_intern_bucket_count; ++i) {
        size_t depth = 0;
        for (tc_intern_entry* entry = g_intern_buckets[i]; entry; entry = entry->next) {
            ++depth;
        }
        if (depth > 0) {
            ++stats.non_empty_bucket_count;
        }
        if (depth > stats.max_bucket_depth) {
            stats.max_bucket_depth = depth;
        }
    }

    intern_unlock();
    return stats;
}

void tc_intern_string_foreach(tc_intern_string_foreach_fn callback, void* user_data) {
    if (!callback)
        return;

    // Rehashing rewires every chain. Copy the full visit order while locked,
    // then allow callbacks to inspect or grow the table without deadlocking.
    typedef struct intern_visit {
        const char* string;
        size_t bucket;
        size_t depth;
    } intern_visit;
    intern_lock();
    const size_t count = g_intern_entry_count;
    if (!count) {
        intern_unlock();
        return;
    }
    intern_visit* visits = calloc(count, sizeof(*visits));
    if (!visits) {
        intern_unlock();
        tc_log_error("tc_intern_string_foreach: failed to snapshot %zu entries", count);
        return;
    }

    size_t i = 0;
    for (size_t bucket = 0; bucket < g_intern_bucket_count; ++bucket) {
        size_t depth = 0;
        for (tc_intern_entry* entry = g_intern_buckets[bucket]; entry; entry = entry->next) {
            visits[i++] = (intern_visit){entry->str, bucket, depth++};
        }
    }
    intern_unlock();
    for (i = 0; i < count; ++i)
        callback(visits[i].string, visits[i].bucket, visits[i].depth, user_data);
    free(visits);
}
