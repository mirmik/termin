#include <tcbase/tc_uuid.h>
#include <tcbase/tc_log.h>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#elif defined(__EMSCRIPTEN__)
#include <unistd.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <errno.h>
#include <sys/random.h>
#else
#include <stdlib.h>
#endif

// Use the system source directly. Entity and component IDs must neither
// reseed nor consume the application's rand() sequence.
static bool uuid_bytes(uint8_t bytes[16]) {
#ifdef _WIN32
    return BCryptGenRandom(NULL, bytes, 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#elif defined(__EMSCRIPTEN__)
    return getentropy(bytes, 16) == 0;
#elif defined(__linux__) && !defined(__ANDROID__)
    size_t filled = 0;
    while (filled < 16) {
        ssize_t n = getrandom(bytes + filled, 16 - filled, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        filled += (size_t)n;
    }
    return true;
#else
    // Android (including API 26), Apple and BSD.
    arc4random_buf(bytes, 16);
    return true;
#endif
}

bool tc_generate_uuid(char* out) {
    if (!out)
        return false;

    uint8_t bytes[16];
    if (!uuid_bytes(bytes)) {
        out[0] = '\0';
        tc_log_error("[tc_generate_uuid] System random source failed");
        return false;
    }

    bytes[6] = (bytes[6] & 0x0F) | 0x40;
    bytes[8] = (bytes[8] & 0x3F) | 0x80;

    static const char hex[] = "0123456789abcdef";
    int p = 0;

    for (int i = 0; i < 4; i++) {
        out[p++] = hex[(bytes[i] >> 4) & 0xF];
        out[p++] = hex[bytes[i] & 0xF];
    }
    out[p++] = '-';

    for (int i = 4; i < 6; i++) {
        out[p++] = hex[(bytes[i] >> 4) & 0xF];
        out[p++] = hex[bytes[i] & 0xF];
    }
    out[p++] = '-';

    for (int i = 6; i < 8; i++) {
        out[p++] = hex[(bytes[i] >> 4) & 0xF];
        out[p++] = hex[bytes[i] & 0xF];
    }
    out[p++] = '-';

    for (int i = 8; i < 10; i++) {
        out[p++] = hex[(bytes[i] >> 4) & 0xF];
        out[p++] = hex[bytes[i] & 0xF];
    }
    out[p++] = '-';

    for (int i = 10; i < 16; i++) {
        out[p++] = hex[(bytes[i] >> 4) & 0xF];
        out[p++] = hex[bytes[i] & 0xF];
    }

    out[p] = '\0';
    return true;
}

uint64_t tc_compute_runtime_id(const char* uuid) {
    if (!uuid) {
        return 0;
    }

    uint64_t hash = 14695981039346656037ULL;
    const uint64_t prime = 1099511628211ULL;

    while (*uuid) {
        hash ^= (uint64_t)(unsigned char)*uuid++;
        hash *= prime;
    }

    return hash;
}
