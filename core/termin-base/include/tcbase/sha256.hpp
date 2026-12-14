#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER)
#include <cpuid.h>
#include <immintrin.h>
#define TCBASE_SHA256_X86
#endif

namespace tc {
    // Incremental SHA-256 for package and resource payload integrity checks.
    class Sha256 {
        static constexpr std::array<std::uint32_t, 64> sha256_k{
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

        static void transform(std::array<std::uint32_t, 8>& state, const std::uint8_t* block) {
            std::array<std::uint32_t, 64> words{};
            for (int index = 0; index < 16; ++index) {
                const std::size_t offset = static_cast<std::size_t>(index) * 4;
                words[index] = (static_cast<std::uint32_t>(block[offset]) << 24) |
                               (static_cast<std::uint32_t>(block[offset + 1]) << 16) |
                               (static_cast<std::uint32_t>(block[offset + 2]) << 8) | block[offset + 3];
            }
            for (int index = 16; index < 64; ++index) {
                const std::uint32_t s0 =
                    std::rotr(words[index - 15], 7) ^ std::rotr(words[index - 15], 18) ^ (words[index - 15] >> 3);
                const std::uint32_t s1 =
                    std::rotr(words[index - 2], 17) ^ std::rotr(words[index - 2], 19) ^ (words[index - 2] >> 10);
                words[index] = words[index - 16] + s0 + words[index - 7] + s1;
            }
            auto [a, b, c, d, e, f, g, h] = state;
            for (int index = 0; index < 64; ++index) {
                const std::uint32_t s1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
                const std::uint32_t choice = (e & f) ^ (~e & g);
                const std::uint32_t temp1 = h + s1 + choice + sha256_k[index] + words[index];
                const std::uint32_t s0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
                const std::uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
                const std::uint32_t temp2 = s0 + majority;
                h = g;
                g = f;
                f = e;
                e = d + temp1;
                d = c;
                c = b;
                b = a;
                a = temp1 + temp2;
            }
            state[0] += a;
            state[1] += b;
            state[2] += c;
            state[3] += d;
            state[4] += e;
            state[5] += f;
            state[6] += g;
            state[7] += h;
        }

#ifdef TCBASE_SHA256_X86
        static bool has_sha_instructions() {
            unsigned int a, b, c, d;
            return __get_cpuid(1, &a, &b, &c, &d) && (c & bit_SSSE3) && __get_cpuid_count(7, 0, &a, &b, &c, &d) &&
                   (b & bit_SHA);
        }

        // SHA256RNDS2 packs the working state as ABEF and CDGH, high word first.
        // Keep it in that order over the whole run of complete input blocks.
        __attribute__((target("sha,ssse3"))) static void
        transform_blocks(std::array<std::uint32_t, 8>& s, const std::uint8_t* input, size_t count) {
            __m128i abef = _mm_set_epi32(s[0], s[1], s[4], s[5]);
            __m128i cdgh = _mm_set_epi32(s[2], s[3], s[6], s[7]);
            const auto reverse = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
            for (size_t block = 0; block < count; ++block, input += 64) {
                const auto initial_abef = abef, initial_cdgh = cdgh;
                __m128i words[4];
                for (int group = 0; group < 16; ++group) {
                    auto& w = words[group % 4];
                    if (group < 4) {
                        w = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(input + 16 * group)),
                                             reverse);
                    } else {
                        // Advance the sliding window by four schedule words.
                        const auto last = words[(group + 3) % 4];
                        w = _mm_sha256msg1_epu32(w, words[(group + 1) % 4]);
                        w = _mm_add_epi32(w, _mm_alignr_epi8(last, words[(group + 2) % 4], 4));
                        w = _mm_sha256msg2_epu32(w, last);
                    }
                    const auto k = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sha256_k.data() + 4 * group));
                    const auto wk = _mm_add_epi32(w, k);
                    cdgh = _mm_sha256rnds2_epu32(cdgh, abef, wk);
                    abef = _mm_sha256rnds2_epu32(abef, cdgh, _mm_srli_si128(wk, 8));
                }
                abef = _mm_add_epi32(abef, initial_abef);
                cdgh = _mm_add_epi32(cdgh, initial_cdgh);
            }
            std::uint32_t x[4], y[4];
            _mm_storeu_si128(reinterpret_cast<__m128i*>(x), abef);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(y), cdgh);
            s = {x[3], x[2], y[3], y[2], x[1], x[0], y[1], y[0]};
        }
#endif

        std::array<std::uint32_t, 8> state_{
            0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        std::array<std::uint8_t, 64> block_{};
        std::uint64_t size_ = 0;

    public:
        void update(std::span<const std::uint8_t> bytes) {
            if (bytes.empty())
                return;
            const std::size_t used = size_ % block_.size();
            size_ += bytes.size();
            if (used) {
                const auto n = std::min(bytes.size(), block_.size() - used);
                std::memcpy(block_.data() + used, bytes.data(), n);
                if (used + n < block_.size())
                    return;
                transform(state_, block_.data());
                bytes = bytes.subspan(n);
            }
#ifdef TCBASE_SHA256_X86
            static const bool accelerated = has_sha_instructions();
            if (accelerated && bytes.size() >= block_.size()) {
                const auto count = bytes.size() / block_.size();
                transform_blocks(state_, bytes.data(), count);
                bytes = bytes.subspan(count * block_.size());
            }
#endif
            while (bytes.size() >= block_.size()) {
                transform(state_, bytes.data());
                bytes = bytes.subspan(block_.size());
            }
            if (!bytes.empty())
                std::memcpy(block_.data(), bytes.data(), bytes.size());
        }

        [[nodiscard]] std::array<std::uint8_t, 32> digest() const {
            auto state = state_;
            std::array<std::uint8_t, 128> tail{};
            const std::size_t remainder = size_ % 64;
            std::memcpy(tail.data(), block_.data(), remainder);
            tail[remainder] = 0x80;
            const std::size_t tail_size = remainder < 56 ? 64 : 128;
            const std::uint64_t bits = size_ * 8;
            for (int index = 0; index < 8; ++index)
                tail[tail_size - 1 - index] = static_cast<std::uint8_t>(bits >> (index * 8));
            transform(state, tail.data());
            if (tail_size == 128)
                transform(state, tail.data() + 64);
            std::array<std::uint8_t, 32> result{};
            for (std::size_t i = 0; i < result.size(); ++i)
                result[i] = static_cast<std::uint8_t>(state[i / 4] >> ((3 - i % 4) * 8));
            return result;
        }
    };

    inline std::string sha256_hex(std::span<const std::uint8_t> bytes) {
        Sha256 hash;
        hash.update(bytes);
        constexpr char hex[] = "0123456789abcdef";
        std::string result;
        result.reserve(64);
        for (auto byte : hash.digest()) {
            result.push_back(hex[byte >> 4]);
            result.push_back(hex[byte & 15]);
        }
        return result;
    }
} // namespace tc

#undef TCBASE_SHA256_X86
