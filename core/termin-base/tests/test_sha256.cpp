#include <tcbase/sha256.hpp>

#include <cassert>
#include <vector>

int main() {
    // Standard SHA-256 vectors for one and two padding blocks and long runs.
    assert(tc::sha256_hex({}) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    const std::string two_blocks = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    assert(tc::sha256_hex({reinterpret_cast<const uint8_t*>(two_blocks.data()), two_blocks.size()}) ==
           "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    std::vector<uint8_t> bytes(1000000, 'a');
    assert(tc::sha256_hex(bytes) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    // Exercise unaligned data, partial blocks, and transitions between scalar
    // and hardware transforms. A one-byte update only uses the scalar path.
    for (size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<uint8_t>(i * 13 + (i >> 7));
    tc::Sha256 scalar;
    for (const auto& byte : bytes)
        scalar.update({&byte, 1});
    for (size_t chunk : {63, 64, 65, 4097, 32768}) {
        tc::Sha256 hash;
        auto input = std::span<const uint8_t>(bytes);
        while (!input.empty()) {
            auto n = std::min(chunk, input.size());
            hash.update(input.first(n));
            input = input.subspan(n);
        }
        assert(hash.digest() == scalar.digest());
    }
}
