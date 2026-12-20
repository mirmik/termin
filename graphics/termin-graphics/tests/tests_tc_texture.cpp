#include "guard_main.h"
#include "tgfx/tgfx_texture_handle.hpp"
#include "tgfx2/float16.hpp"

#include <array>
#include <cstring>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>

extern "C" {
#include "tcbase/tc_log.h"
#include "tgfx/resources/tc_material.h"
#include "tgfx/resources/tc_texture.h"
#include "tgfx/resources/tc_texture_registry.h"
}

using termin::TcTexture;
using termin::TcTextureRead;

namespace {

    enum class TextureLoadAction {
        Grow,
        Destroy,
        Replace,
        Unpublish,
        Rebootstrap
    };

    struct TextureLoadProbe {
        tc_texture_handle handle;
        TextureLoadAction action = TextureLoadAction::Grow;
        bool success = true;
        bool stable_after_growth = false;
        bool uuid_survived = false;
        tc_texture_handle replacement = tc_texture_handle_invalid();
        int calls = 0;
        int discards = 0;
        int submissions = 0;
        tc_resource_load_job* queued = nullptr;
    };

    using TexturePixel = std::array<uint8_t, 3>;

    void* prepare_texture(const tc_resource_load_context* context, void* user_data) {
        auto& probe = *static_cast<TextureLoadProbe*>(user_data);
        ++probe.calls;
        const char* uuid = context->uuid;
        const std::string expected_uuid(uuid);
        if (tc_texture_request_load(probe.handle, TC_LOAD_RELOAD, context, nullptr) != TC_LOAD_REENTRANT)
            return nullptr;
        const auto previous_count = tc_texture_count();
        switch (probe.action) {
        case TextureLoadAction::Grow: {
            // Force registry growth while the original record remains live.
            std::array<TcTexture, 64> growth;
            for (auto& owner : growth)
                owner = TcTexture::adopt(tc_texture_create(nullptr));
            probe.stable_after_growth =
                tc_texture_count() == previous_count + 64 && tc_texture_handle_eq(tc_texture_find(uuid), probe.handle);
            break;
        }
        case TextureLoadAction::Destroy:
            tc_texture_unpublish(probe.handle);
            tc_texture_release_handle(probe.handle);
            break;
        case TextureLoadAction::Replace:
            tc_texture_unpublish(probe.handle);
            tc_texture_release_handle(probe.handle);
            probe.replacement = tc_texture_declare(expected_uuid.c_str(), "replacement");
            break;
        case TextureLoadAction::Unpublish:
            tc_texture_unpublish(probe.handle);
            break;
        case TextureLoadAction::Rebootstrap:
            tc_texture_shutdown();
            tc_texture_init();
            probe.replacement = tc_texture_declare(expected_uuid.c_str(), "replacement");
            break;
        }
        // Access the callback argument after growth/destruction: it must be
        // a stable copy, not the UUID embedded in the old pool allocation.
        probe.uuid_survived = expected_uuid == uuid;
        return probe.success ? new TexturePixel{7, 8, 9} : nullptr;
    }

    bool commit_texture(const tc_resource_load_context* context, void* candidate, void*) {
        auto* pixel = static_cast<TexturePixel*>(candidate);
        tc_texture_desc desc{};
        desc.pixels = {pixel->data(), pixel->size(), 1, 1, 3};
        desc.sampler = tc_sampler_desc_default();
        if (!tc_texture_publish(context->handle, static_cast<uint32_t>(context->expected_version), &desc))
            return false;
        delete pixel;
        return true;
    }

    struct TextureLoaderScope {
        uint64_t token;
        explicit TextureLoaderScope(TextureLoadProbe& probe) {
            tc_resource_load_provider provider{};
            provider.user = &probe;
            provider.prepare = prepare_texture;
            provider.commit = commit_texture;
            provider.discard = [](void* candidate, void* user) {
                ++static_cast<TextureLoadProbe*>(user)->discards;
                delete static_cast<TexturePixel*>(candidate);
            };
            provider.submit = [](tc_resource_load_job* job, void* user) {
                auto& state = *static_cast<TextureLoadProbe*>(user);
                ++state.submissions;
                state.queued = job;
                return true;
            };
            token = tc_texture_register_loader(provider);
            REQUIRE(token != 0);
        }
        ~TextureLoaderScope() {
            tc_resource_load_unregister(token);
            tc_texture_shutdown();
        }
    };

    void grow_texture_registry_on_destroy(uint32_t, uint32_t, uint32_t, void*) {
        for (int i = 0; i < 64; ++i)
            tc_texture_create(nullptr);
    }

    tc_log_level g_encoding_log_level = TC_LOG_DEBUG;
    std::string g_encoding_log_message;

    void capture_encoding_log(tc_log_level level, const char* message) {
        if (message && std::strstr(message, "expects sRGB")) {
            g_encoding_log_level = level;
            g_encoding_log_message = message;
        }
    }

} // namespace

TEST_CASE("tc_texture lazy loading keeps records stable across registry growth") {
    for (const bool success : {false, true}) {
        TextureLoadProbe probe{};
        TextureLoaderScope scope(probe);
        probe.handle = tc_texture_declare("texture-load-relocation", "deferred");
        probe.success = success;
        auto found = TcTexture::get_or_create("texture-load-relocation");
        REQUIRE(tc_texture_handle_eq(found.handle, probe.handle));
        CHECK_FALSE(found.read());
        REQUIRE(tc_texture_is_valid(probe.handle));
        CHECK_EQ(tc_texture_ensure_loaded(probe.handle), success);
        CHECK(probe.stable_after_growth);
        CHECK(probe.uuid_survived);
        CHECK_EQ(probe.calls, 1);
        CHECK_EQ(tc_texture_is_loaded(probe.handle), success);
        if (success) {
            CHECK(tc_texture_ensure_loaded(probe.handle));
            CHECK_EQ(probe.calls, 1);
        }
        tc_texture_release_handle(probe.handle);
    }
}

TEST_CASE("tc_texture lazy loading rejects destroyed or replaced resource identity") {
    for (const auto action : {TextureLoadAction::Destroy,
                              TextureLoadAction::Replace,
                              TextureLoadAction::Unpublish,
                              TextureLoadAction::Rebootstrap}) {
        for (const bool success : {false, true}) {
            TextureLoadProbe probe{};
            TextureLoaderScope scope(probe);
            probe.handle = tc_texture_declare("texture-load-identity", "deferred");
            probe.action = action;
            probe.success = success;
            CHECK_FALSE(tc_texture_ensure_loaded(probe.handle));
            CHECK(probe.uuid_survived);
            CHECK_EQ(probe.calls, 1);
            CHECK_EQ(probe.discards, int(success));
            if (!tc_texture_handle_is_invalid(probe.replacement)) {
                CHECK_FALSE(tc_texture_handle_eq(probe.handle, probe.replacement));
                // Requests retain their record until completion. Only a
                // shutdown can reuse the slot while prepare is running.
                CHECK_EQ(probe.handle.index == probe.replacement.index, action == TextureLoadAction::Rebootstrap);
                CHECK_FALSE(tc_texture_is_loaded(probe.replacement));
                tc_texture_release_handle(probe.replacement);
            }
            if (action == TextureLoadAction::Unpublish) {
                CHECK_FALSE(tc_texture_is_loaded(probe.handle));
                tc_texture_release_handle(probe.handle);
            }
        }
    }
}

TEST_CASE("texture frame reads submit once, join a cold request and preserve pinned selections") {
    TextureLoadProbe probe{};
    TextureLoaderScope scope(probe);
    auto texture = TcTexture::adopt(tc_texture_declare("frame-texture", "frame"));
    probe.handle = texture.handle;
    CHECK_FALSE(texture.read_for_frame());
    CHECK_FALSE(TcTextureRead::read_for_frame(texture.handle));
    CHECK_FALSE(texture.read_loaded());
    REQUIRE(probe.queued);
    CHECK_EQ(probe.submissions, 1);
    CHECK_EQ(probe.calls, 0);
    tc_resource_load_ticket* pending = nullptr;
    CHECK_EQ(tc_texture_enqueue_load(texture.handle, &pending), TC_LOAD_PENDING);
    REQUIRE(pending);
    tc_resource_load_run(probe.queued);
    CHECK_EQ(tc_resource_load_poll(pending), TC_LOAD_LOADED);
    tc_resource_load_release(pending);
    auto first = texture.read_for_frame();
    REQUIRE(first);
    auto pinned = texture.pinned();
    REQUIRE(tc_texture_request_load(texture.handle, TC_LOAD_RELOAD, nullptr, nullptr) == TC_LOAD_LOADED);
    auto current = texture.read_for_frame();
    auto saved = pinned.read_for_frame();
    REQUIRE(current);
    CHECK_EQ(saved.get(), first.get());
    CHECK_EQ(current->revision, first->revision + 1);
    CHECK_EQ(probe.calls, 2);
}

TEST_CASE("tc_texture retirement hook can reenter and grow the registry") {
    tc_texture_init();
    const auto handle = tc_texture_create("texture-destroy-relocation");
    const uint8_t pixel[4] = {1, 2, 3, 4};
    const tc_texture_pixel_data pixels{pixel, sizeof(pixel), 1, 1, 4};
    REQUIRE(tc_texture_set_data(handle, &pixels, nullptr, nullptr));
    tc_texture_registry_add_destroy_hook(grow_texture_registry_on_destroy, nullptr);
    const bool destroyed = tc_texture_release_handle(handle);
    tc_texture_registry_remove_destroy_hook(grow_texture_registry_on_destroy, nullptr);
    CHECK(destroyed);
    CHECK_FALSE(tc_texture_is_valid(handle));
    CHECK_FALSE(tc_texture_contains("texture-destroy-relocation"));
    CHECK_EQ(tc_texture_count(), 64u);
    tc_texture_shutdown();
}

TEST_CASE("tc_texture formats report canonical byte sizes") {
    struct FormatCase {
        tc_texture_format format;
        size_t bytes_per_pixel;
        uint8_t channels;
    };
    constexpr FormatCase formats[] = {
        {TC_TEXTURE_RGBA8, 4, 4},
        {TC_TEXTURE_RGB8, 3, 3},
        {TC_TEXTURE_RG8, 2, 2},
        {TC_TEXTURE_R8, 1, 1},
        {TC_TEXTURE_RGBA16F, 8, 4},
        {TC_TEXTURE_RGB16F, 6, 3},
        {TC_TEXTURE_DEPTH24, 4, 1},
        {TC_TEXTURE_DEPTH32F, 4, 1},
        {TC_TEXTURE_R16F, 2, 1},
        {TC_TEXTURE_R32F, 4, 1},
    };

    for (const FormatCase& item : formats) {
        tc_texture texture{};
        texture.width = 3;
        texture.height = 5;
        texture.channels = 1; // The format, not this legacy field, owns byte size.
        texture.format = static_cast<uint8_t>(item.format);

        CHECK_EQ(tc_texture_format_bpp(item.format), item.bytes_per_pixel);
        CHECK_EQ(tc_texture_format_channels(item.format), item.channels);
        CHECK_EQ(tc_texture_data_size(&texture), 15u * item.bytes_per_pixel);
    }
}

TEST_CASE("tc_texture rejects unknown formats from byte-size calculations") {
    tc_texture texture{};
    texture.width = 4;
    texture.height = 4;
    texture.format = 255;

    CHECK_EQ(tc_texture_format_bpp(static_cast<tc_texture_format>(texture.format)), 0u);
    CHECK_EQ(tc_texture_format_channels(static_cast<tc_texture_format>(texture.format)), 0u);
    CHECK_EQ(tc_texture_data_size(&texture), 0u);
    CHECK_EQ(tc_texture_data_size(nullptr), 0u);
}

TEST_CASE("sized texture input preserves canonical channel formats and bytes") {
    tc_texture_init();
    const tc_texture_format formats[] = {TC_TEXTURE_R8, TC_TEXTURE_RG8, TC_TEXTURE_RGB8, TC_TEXTURE_RGBA8};
    for (uint8_t channels = 1; channels <= 4; ++channels) {
        std::vector<uint8_t> bytes(6u * channels);
        for (size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = static_cast<uint8_t>(i + 10);
        termin::TcTextureCreateInfo info;
        info.pixels = {bytes.data(), bytes.size(), 3, 2, channels};
        info.transform = {false, false, false};
        auto texture = termin::TcTexture::from_data(info);
        REQUIRE(texture.is_valid());
        const auto read = texture.read();
        REQUIRE(read);
        CHECK_EQ(read->format, formats[channels - 1]);
        CHECK_EQ(texture.data_size(), bytes.size());
        CHECK(std::memcmp(read->data, bytes.data(), bytes.size()) == 0);
        auto [upload, width, height] = texture.get_upload_data();
        CHECK(upload == bytes);
        CHECK_EQ(width, 3u);
        CHECK_EQ(height, 2u);
    }
    tc_texture_shutdown();
}

TEST_CASE("invalid sized texture updates leave the existing payload intact") {
    tc_texture_init();
    const auto handle = tc_texture_create("sized-texture-update");
    auto texture = TcTextureRead::read(handle);
    REQUIRE(texture);
    const uint8_t bytes[] = {10, 20, 30};
    const tc_texture_pixel_data good{bytes, sizeof(bytes), 1, 1, 3};
    REQUIRE(tc_texture_set_data(handle, &good, "original", nullptr));
    texture = TcTextureRead::read(handle);
    const auto* original = texture->data;
    const uint32_t version = texture->version;
    const tc_texture_pixel_data bad[] = {
        {bytes, 2, 1, 1, 3},
        {bytes, 4, 1, 1, 3},
        {bytes, 3, 0, 1, 3},
        {bytes, 3, 1, 0, 3},
        {bytes, 3, 1, 1, 0},
        {bytes, 3, 1, 1, 5},
        {bytes, 3, UINT32_MAX, UINT32_MAX, 4},
        {nullptr, 3, 1, 1, 3},
    };
    for (const auto& input : bad) {
        CHECK_FALSE(tc_texture_set_data(handle, &input, "invalid", nullptr));
        texture = TcTextureRead::read(handle);
        CHECK(texture->data == original);
        CHECK_EQ(texture->version, version);
        CHECK_EQ(texture->format, TC_TEXTURE_RGB8);
        CHECK(std::memcmp(texture->data, bytes, sizeof(bytes)) == 0);
        termin::TcTextureCreateInfo info;
        info.pixels = input;
        CHECK_FALSE(termin::TcTexture::from_data(info).is_valid());
    }
    CHECK_EQ(tc_texture_byte_size(UINT32_MAX, UINT32_MAX, TC_TEXTURE_RGBA16F), 0u);
    CHECK_FALSE(tc_texture_configure_target(
        handle, 2, 2, TC_TEXTURE_RGBA8, TC_TEXTURE_ENCODING_LINEAR, TC_TEXTURE_USAGE_SAMPLED));
    CHECK_FALSE(tc_texture_set_formatted_data(handle, bytes, 3, 2, 2, TC_TEXTURE_RGBA8));
    auto still_valid = TcTextureRead::read(handle);
    CHECK(still_valid.get() == texture.get());
    tc_texture_shutdown();
}

TEST_CASE("tc_texture encoding changes are validated and versioned") {
    tc_texture_init();
    const tc_texture_handle handle = tc_texture_create("texture-encoding-version");
    auto texture = TcTextureRead::read(handle);
    REQUIRE(texture);
    CHECK_EQ(texture->encoding, TC_TEXTURE_ENCODING_LINEAR);

    const uint32_t initial_version = texture->version;
    CHECK(tc_texture_set_encoding(handle, TC_TEXTURE_ENCODING_SRGB));
    texture = TcTextureRead::read(handle);
    CHECK_EQ(texture->encoding, TC_TEXTURE_ENCODING_SRGB);
    CHECK_EQ(texture->version, initial_version + 1u);

    CHECK(tc_texture_set_encoding(handle, TC_TEXTURE_ENCODING_SRGB));
    texture = TcTextureRead::read(handle);
    CHECK_EQ(texture->version, initial_version + 1u);

    CHECK_FALSE(tc_texture_set_encoding(handle, static_cast<tc_texture_encoding>(255)));
    texture = TcTextureRead::read(handle);
    CHECK_EQ(texture->encoding, TC_TEXTURE_ENCODING_SRGB);
    CHECK_EQ(texture->version, initial_version + 1u);
    tc_texture_shutdown();
}

TEST_CASE("tc texture creation and lazy declaration share explicit sampler defaults") {
    static_assert(std::is_standard_layout_v<tc_sampler_desc>);
    static_assert(std::is_trivially_copyable_v<tc_sampler_desc>);
    tc_texture_init();
    const auto created = tc_texture_create("sampler-default-created");
    const auto declared = tc_texture_declare("sampler-default-declared", "deferred");
    REQUIRE(tc_texture_is_valid(created));
    REQUIRE(tc_texture_is_valid(declared));
    CHECK_FALSE(TcTextureRead::read(declared));
    for (const auto handle : {created, declared}) {
        const auto sampler = TcTexture(handle).sampler();
        CHECK_EQ(sampler.min_filter, TC_SAMPLER_FILTER_LINEAR);
        CHECK_EQ(sampler.mag_filter, TC_SAMPLER_FILTER_LINEAR);
        CHECK_EQ(sampler.mip_filter, TC_SAMPLER_FILTER_LINEAR);
        CHECK_EQ(sampler.address_u, TC_SAMPLER_ADDRESS_REPEAT);
        CHECK_EQ(sampler.address_v, TC_SAMPLER_ADDRESS_REPEAT);
        CHECK_EQ(sampler.address_w, TC_SAMPLER_ADDRESS_REPEAT);
        CHECK_EQ(sampler.max_anisotropy, 1.0f);
        CHECK_EQ(sampler.compare_enable, 0u);
        CHECK_EQ(sampler.compare_op, TC_SAMPLER_COMPARE_NEVER);
        CHECK(tc_sampler_desc_validate(&sampler));
    }
    tc_texture_shutdown();
}

TEST_CASE("tc sampler replacement is atomic and does not change the image version") {
    tc_texture_init();
    const auto handle = tc_texture_create("sampler-atomic-setter");
    auto texture = TcTextureRead::read(handle);
    REQUIRE(texture);
    const auto version = texture->version;
    auto sampler = tc_sampler_desc_default();
    sampler.min_filter = TC_SAMPLER_FILTER_NEAREST;
    sampler.mag_filter = TC_SAMPLER_FILTER_NEAREST;
    sampler.mip_filter = TC_SAMPLER_FILTER_NEAREST;
    sampler.address_u = TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE;
    sampler.address_v = TC_SAMPLER_ADDRESS_MIRRORED_REPEAT;
    sampler.address_w = TC_SAMPLER_ADDRESS_CLAMP_TO_BORDER;
    sampler.max_anisotropy = 2.0f;
    sampler.compare_enable = 1;
    sampler.compare_op = TC_SAMPLER_COMPARE_LESS_EQUAL;
    REQUIRE(tc_texture_set_sampler(handle, &sampler));
    CHECK_EQ(texture->version, version);
    const auto unchanged = texture;
    const auto equal_state = [&]() {
        texture = TcTextureRead::read(handle);
        CHECK_EQ(unchanged->revision + 1, texture->revision);
        CHECK_EQ(unchanged->sampler.min_filter, TC_SAMPLER_FILTER_LINEAR);
        CHECK_EQ(texture->sampler.min_filter, sampler.min_filter);
        CHECK_EQ(texture->sampler.mag_filter, sampler.mag_filter);
        CHECK_EQ(texture->sampler.mip_filter, sampler.mip_filter);
        CHECK_EQ(texture->sampler.address_u, sampler.address_u);
        CHECK_EQ(texture->sampler.address_v, sampler.address_v);
        CHECK_EQ(texture->sampler.address_w, sampler.address_w);
        CHECK_EQ(texture->sampler.max_anisotropy, sampler.max_anisotropy);
        CHECK_EQ(texture->sampler.compare_enable, sampler.compare_enable);
        CHECK_EQ(texture->sampler.compare_op, sampler.compare_op);
        CHECK_EQ(texture->version, version);
    };
    equal_state();
    REQUIRE(tc_texture_set_sampler(handle, &sampler));
    equal_state();

    // Reject every invalid enum field, a nonboolean comparison flag, and
    // nonfinite/out-of-range anisotropy without partially applying the edit.
    for (const auto field : {&tc_sampler_desc::min_filter,
                             &tc_sampler_desc::mag_filter,
                             &tc_sampler_desc::mip_filter,
                             &tc_sampler_desc::address_u,
                             &tc_sampler_desc::address_v,
                             &tc_sampler_desc::address_w,
                             &tc_sampler_desc::compare_enable,
                             &tc_sampler_desc::compare_op}) {
        auto invalid = sampler;
        invalid.*field = 255;
        CHECK_FALSE(tc_texture_set_sampler(handle, &invalid));
        equal_state();
    }
    for (const auto value : {0.0f,
                             -1.0f,
                             std::numeric_limits<float>::infinity(),
                             -std::numeric_limits<float>::infinity(),
                             std::numeric_limits<float>::quiet_NaN()}) {
        auto invalid = sampler;
        invalid.max_anisotropy = value;
        CHECK_FALSE(tc_texture_set_sampler(handle, &invalid));
        equal_state();
    }
    CHECK_FALSE(tc_texture_set_sampler(handle, nullptr));
    CHECK_FALSE(tc_texture_set_sampler(tc_texture_handle_invalid(), &sampler));
    CHECK_FALSE(tc_sampler_desc_validate(nullptr));
    equal_state();
    tc_texture_shutdown();
}

TEST_CASE("tc texture mip generation changes the image version independently of its sampler") {
    tc_texture_init();
    const auto handle = tc_texture_create("sampler-mip-image-version");
    auto texture = TcTextureRead::read(handle);
    REQUIRE(texture);
    const auto version = texture->version;
    REQUIRE(tc_texture_set_mipmap(handle, false));
    texture = TcTextureRead::read(handle);
    CHECK_EQ(texture->version, version);
    REQUIRE(tc_texture_set_mipmap(handle, true));
    texture = TcTextureRead::read(handle);
    CHECK_EQ(texture->mipmap, 1u);
    CHECK_EQ(texture->version, version + 1u);
    REQUIRE(tc_texture_set_mipmap(handle, true));
    texture = TcTextureRead::read(handle);
    CHECK_EQ(texture->version, version + 1u);
    auto sampler = texture->sampler;
    sampler.mip_filter = TC_SAMPLER_FILTER_NEAREST;
    REQUIRE(tc_texture_set_sampler(handle, &sampler));
    texture = TcTextureRead::read(handle);
    CHECK_EQ(texture->mipmap, 1u);
    CHECK_EQ(texture->version, version + 1u);
    REQUIRE(tc_texture_set_mipmap(handle, false));
    texture = TcTextureRead::read(handle);
    CHECK_EQ(texture->mipmap, 0u);
    CHECK_EQ(texture->version, version + 2u);
    CHECK_EQ(texture->sampler.mip_filter, TC_SAMPLER_FILTER_NEAREST);
    tc_texture_shutdown();
}

TEST_CASE("texture wrapper preserves independent sampler axes and rejects wide invalid enums") {
    struct RegistryAndLogScope {
        RegistryAndLogScope() {
            tc_texture_init();
            tc_log_capture_start(32);
        }
        ~RegistryAndLogScope() {
            tc_log_capture_stop();
            tc_texture_shutdown();
        }
    } scope;
    auto texture = TcTexture::adopt(tc_texture_create("wrapper-sampler-axes"));
    REQUIRE(texture.is_valid());
    auto expected = tc_sampler_desc_default();
    expected.min_filter = TC_SAMPLER_FILTER_NEAREST;
    expected.mip_filter = TC_SAMPLER_FILTER_NEAREST;
    expected.max_anisotropy = 2.5f;
    expected.compare_enable = 1;
    expected.compare_op = TC_SAMPLER_COMPARE_LESS_EQUAL;
    REQUIRE(texture.set_sampler(expected));
    texture.set_mipmap(true);
    const auto version = texture.version();
    const auto check_state = [&]() {
        const auto actual = texture.sampler();
        CHECK_EQ(actual.min_filter, expected.min_filter);
        CHECK_EQ(actual.mag_filter, expected.mag_filter);
        CHECK_EQ(actual.mip_filter, expected.mip_filter);
        CHECK_EQ(actual.address_u, expected.address_u);
        CHECK_EQ(actual.address_v, expected.address_v);
        CHECK_EQ(actual.address_w, expected.address_w);
        CHECK_EQ(actual.max_anisotropy, expected.max_anisotropy);
        CHECK_EQ(actual.compare_enable, expected.compare_enable);
        CHECK_EQ(actual.compare_op, expected.compare_op);
        CHECK_EQ(texture.version(), version);
        CHECK(texture.mipmap());
    };
    REQUIRE(texture.set_wraps(
        TC_SAMPLER_ADDRESS_MIRRORED_REPEAT, TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE, TC_SAMPLER_ADDRESS_REPEAT));
    expected.address_u = TC_SAMPLER_ADDRESS_MIRRORED_REPEAT;
    expected.address_v = TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE;
    CHECK(texture.address_u() == TC_SAMPLER_ADDRESS_MIRRORED_REPEAT);
    CHECK(texture.address_v() == TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE);
    CHECK(texture.address_w() == TC_SAMPLER_ADDRESS_REPEAT);
    check_state();
    REQUIRE(texture.set_wraps(
        TC_SAMPLER_ADDRESS_REPEAT, TC_SAMPLER_ADDRESS_MIRRORED_REPEAT, TC_SAMPLER_ADDRESS_CLAMP_TO_BORDER));
    expected.address_u = TC_SAMPLER_ADDRESS_REPEAT;
    expected.address_v = TC_SAMPLER_ADDRESS_MIRRORED_REPEAT;
    expected.address_w = TC_SAMPLER_ADDRESS_CLAMP_TO_BORDER;
    check_state();
    const auto require_error = [&](const char* method) {
        tc_log_record records[32]{};
        const auto count = tc_log_capture_drain(records, 32, nullptr);
        bool found = false;
        for (size_t i = 0; i < count; ++i)
            found |= records[i].level == TC_LOG_ERROR && std::strstr(records[i].message, method) != nullptr;
        CHECK(found);
        check_state();
    };
    for (const int invalid : {-1, 256}) {
        const auto address = static_cast<tc_sampler_address>(invalid);
        CHECK_FALSE(texture.set_wraps(address, TC_SAMPLER_ADDRESS_REPEAT, TC_SAMPLER_ADDRESS_REPEAT));
        require_error("TcTexture::set_wraps");
        CHECK_FALSE(texture.set_wraps(TC_SAMPLER_ADDRESS_REPEAT, address, TC_SAMPLER_ADDRESS_REPEAT));
        require_error("TcTexture::set_wraps");
        CHECK_FALSE(texture.set_wraps(TC_SAMPLER_ADDRESS_REPEAT, TC_SAMPLER_ADDRESS_REPEAT, address));
        require_error("TcTexture::set_wraps");
        const auto filter = static_cast<tc_sampler_filter>(invalid);
        CHECK_FALSE(texture.set_filters(filter, TC_SAMPLER_FILTER_LINEAR, TC_SAMPLER_FILTER_LINEAR));
        require_error("TcTexture::set_filters");
        CHECK_FALSE(texture.set_filters(TC_SAMPLER_FILTER_LINEAR, filter, TC_SAMPLER_FILTER_LINEAR));
        require_error("TcTexture::set_filters");
        CHECK_FALSE(texture.set_filters(TC_SAMPLER_FILTER_LINEAR, TC_SAMPLER_FILTER_LINEAR, filter));
        require_error("TcTexture::set_filters");
    }
}

TEST_CASE("identical pixels create independent textures unless a UUID is requested") {
    tc_texture_init();
    {
        const uint8_t pixel[] = {7, 8, 9, 255};
        termin::TcTextureCreateInfo info;
        info.pixels = {pixel, sizeof(pixel), 1, 1, 4};
        info.name = "original";
        info.source_path = "original.png";
        auto first = TcTexture::from_data(info);
        auto second = TcTexture::from_data(info);
        REQUIRE(first.is_valid() && second.is_valid());
        CHECK(first.revision() == 1 && second.revision() == 1);
        CHECK(first.uuid() != second.uuid());
        REQUIRE(first.set_clamp(true));
        REQUIRE(first.set_mipmap(true));
        const auto previous = first.pinned();
        info.name = "replacement";
        info.source_path = "replacement.png";
        auto third = TcTexture::from_data(info);
        REQUIRE(third.is_valid());
        CHECK(first.clamp() && first.mipmap());
        CHECK(first.source_path() == "original.png");
        CHECK(!second.clamp() && !second.mipmap());
        info.uuid_hint = first.uuid();
        auto shared = TcTexture::from_data(info);
        CHECK(tc_texture_handle_eq(first.handle, shared.handle));
        CHECK(first.source_path() == "replacement.png");
        CHECK(!first.clamp() && !first.mipmap());
        CHECK(previous.source_path() == "original.png" && previous.clamp() && previous.mipmap());
        CHECK(second.name() == "original");
        info.content_uuid = true;
        CHECK_FALSE(TcTexture::from_data(info).is_valid());
    }
    CHECK(tc_texture_count() == 0);
    tc_texture_shutdown();
}

TEST_CASE("content texture identity includes transfer encoding") {
    tc_texture_init();
    const uint8_t pixel[4] = {128, 128, 128, 128};

    termin::TcTextureCreateInfo linear_info;
    linear_info.pixels = {pixel, sizeof(pixel), 1, 1, 4};
    linear_info.name = "linear";
    linear_info.encoding = tgfx::TextureEncoding::Linear;
    linear_info.content_uuid = true;
    termin::TcTexture linear = termin::TcTexture::from_data(linear_info);
    auto shared = TcTexture::from_data(linear_info);
    CHECK(tc_texture_handle_eq(linear.handle, shared.handle));

    termin::TcTextureCreateInfo srgb_info;
    srgb_info.pixels = {pixel, sizeof(pixel), 1, 1, 4};
    srgb_info.name = "srgb";
    srgb_info.encoding = tgfx::TextureEncoding::SRGB;
    srgb_info.content_uuid = true;
    termin::TcTexture srgb = termin::TcTexture::from_data(srgb_info);

    REQUIRE(linear.is_valid());
    REQUIRE(srgb.is_valid());
    CHECK_FALSE(tc_texture_handle_eq(linear.handle, srgb.handle));
    CHECK(std::string(linear.uuid()) != std::string(srgb.uuid()));
    CHECK(linear.encoding() == tgfx::TextureEncoding::Linear);
    CHECK(srgb.encoding() == tgfx::TextureEncoding::SRGB);
    tc_texture_shutdown();
}

TEST_CASE("tc_texture registry owns canonical default textures") {
    tc_texture_init();

    const tc_texture_handle white = tc_texture_get_white_1x1();
    const tc_texture_handle white_again = tc_texture_get_white_1x1();
    const tc_texture_handle white_srgb = tc_texture_get_white_1x1_srgb();
    const tc_texture_handle white_srgb_again = tc_texture_get_white_1x1_srgb();
    const tc_texture_handle normal = tc_texture_get_normal_1x1();
    const tc_texture_handle normal_again = tc_texture_get_normal_1x1();

    REQUIRE(tc_texture_is_valid(white));
    REQUIRE(tc_texture_is_valid(white_srgb));
    REQUIRE(tc_texture_is_valid(normal));
    CHECK(tc_texture_handle_eq(white, white_again));
    CHECK(tc_texture_handle_eq(white_srgb, white_srgb_again));
    CHECK(tc_texture_handle_eq(normal, normal_again));
    CHECK_FALSE(tc_texture_handle_eq(white, normal));
    CHECK_FALSE(tc_texture_handle_eq(white, white_srgb));
    const auto white_texture = TcTextureRead::read(white);
    const auto normal_texture = TcTextureRead::read(normal);
    const auto srgb_texture = TcTextureRead::read(white_srgb);
    REQUIRE(white_texture && normal_texture && srgb_texture);
    CHECK_EQ(white_texture->encoding, TC_TEXTURE_ENCODING_LINEAR);
    CHECK_EQ(srgb_texture->encoding, TC_TEXTURE_ENCODING_SRGB);
    CHECK(tc_texture_is_builtin(white));
    CHECK_FALSE(tc_texture_unpublish(white));
    CHECK_EQ(tc_texture_owner_count(white), 1u);
    REQUIRE(white_texture->data != nullptr);
    REQUIRE(normal_texture->data != nullptr);

    const auto* white_pixel = static_cast<const uint8_t*>(white_texture->data);
    REQUIRE_EQ(normal_texture->format, TC_TEXTURE_RGBA16F);
    CHECK_EQ(normal_texture->encoding, TC_TEXTURE_ENCODING_LINEAR);
    const auto* normal_pixel = static_cast<const uint16_t*>(normal_texture->data);
    CHECK_EQ(white_pixel[0], 255);
    CHECK_EQ(white_pixel[1], 255);
    CHECK_EQ(white_pixel[2], 255);
    CHECK_EQ(white_pixel[3], 255);
    CHECK_EQ(tgfx::half_to_float(normal_pixel[0]), 0.5f);
    CHECK_EQ(tgfx::half_to_float(normal_pixel[1]), 0.5f);
    CHECK_EQ(tgfx::half_to_float(normal_pixel[2]), 1.0f);
    CHECK_EQ(tgfx::half_to_float(normal_pixel[3]), 1.0f);

    tc_texture_shutdown();
    CHECK_FALSE(tc_texture_is_valid(white));
    CHECK_FALSE(tc_texture_is_valid(white_srgb));
    CHECK_FALSE(tc_texture_is_valid(normal));

    tc_texture_init();
    const tc_texture_handle next_white = tc_texture_get_white_1x1();
    const tc_texture_handle next_normal = tc_texture_get_normal_1x1();
    REQUIRE(tc_texture_is_valid(next_white));
    REQUIRE(tc_texture_is_valid(next_normal));
    CHECK_FALSE(tc_texture_handle_eq(white, next_white));
    CHECK_FALSE(tc_texture_handle_eq(normal, next_normal));
    CHECK_FALSE(tc_texture_is_valid(white));
    CHECK_FALSE(tc_texture_is_valid(normal));
    tc_texture_shutdown();
}

TEST_CASE("material texture slots warn and bind encoding mismatches") {
    tc_texture_init();
    const tc_texture_handle linear = tc_texture_get_white_1x1();
    const tc_texture_handle srgb = tc_texture_get_white_1x1_srgb();

    tc_material_phase phase{};
    REQUIRE(tc_material_phase_declare_texture(&phase, "albedo", TC_TEXTURE_ENCODING_SRGB));
    CHECK_EQ(phase.texture_count, 1u);
    CHECK(phase.textures[0].is_declared != 0);
    CHECK(phase.textures[0].has_expected_encoding != 0);
    CHECK_EQ(phase.textures[0].expected_encoding, TC_TEXTURE_ENCODING_SRGB);

    REQUIRE(tc_material_phase_set_texture(&phase, "albedo", srgb));
    const tc_texture_handle previous = phase.textures[0].texture;
    g_encoding_log_level = TC_LOG_DEBUG;
    g_encoding_log_message.clear();
    tc_log_set_callback(capture_encoding_log);
    CHECK(tc_material_phase_set_texture(&phase, "albedo", linear));
    tc_log_set_callback(nullptr);
    CHECK_FALSE(tc_texture_handle_eq(phase.textures[0].texture, previous));
    CHECK(tc_texture_handle_eq(phase.textures[0].texture, linear));
    CHECK_EQ(g_encoding_log_level, TC_LOG_WARN);
    CHECK(g_encoding_log_message.find("binding it unchanged") != std::string::npos);

    tc_material_phase unconstrained{};
    REQUIRE(tc_material_phase_declare_texture_slot(&unconstrained, "input"));
    CHECK(unconstrained.textures[0].is_declared != 0);
    CHECK(unconstrained.textures[0].has_expected_encoding == 0);
    CHECK(tc_material_phase_set_texture(&unconstrained, "input", linear));
    CHECK(tc_material_phase_set_texture(&unconstrained, "input", srgb));

    tc_material_phase unchecked{};
    CHECK(tc_material_phase_set_texture(&unchecked, "manual", linear));
    CHECK(tc_material_phase_set_texture(&unchecked, "manual", srgb));
    tc_texture_shutdown();
}

TEST_CASE("material texture sources remain symbolic until an ordinary texture replaces them") {
    tc_texture_init();
    tc_material material{};
    material.phase_count = 1;
    REQUIRE(tc_material_phase_declare_texture_slot(&material.phases[0], "u_input"));

    REQUIRE(tc_material_set_texture_source(&material, "u_input", "render_target", "Panel Texture", "color"));
    REQUIRE_EQ(material.texture_source_count, 1u);
    const tc_material_texture_source* source = tc_material_find_texture_source(&material, "u_input");
    REQUIRE(source != nullptr);
    CHECK_EQ(std::string(source->kind), "render_target");
    CHECK_EQ(std::string(source->source_name), "Panel Texture");
    CHECK_EQ(std::string(source->channel), "color");

    REQUIRE_EQ(tc_material_set_texture(&material, "u_input", tc_texture_get_white_1x1()), 1u);
    CHECK_EQ(material.texture_source_count, 0u);
    CHECK(tc_material_find_texture_source(&material, "u_input") == nullptr);
    tc_texture_shutdown();
}
