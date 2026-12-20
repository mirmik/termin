#include "guard_main.h"

#include <atomic>
#include <barrier>
#include <cstring>
#include <string>
#include <tgfx/tgfx_texture_handle.hpp>
#include <thread>
#include <vector>

namespace {
    using namespace termin;
    struct Registry {
        Registry() {
            tc_texture_init();
        }
        ~Registry() {
            tc_texture_shutdown();
        }
    };

    bool publish(tc_texture_handle h, uint32_t expected, uint8_t id) {
        const uint8_t source[8] = {id, 1, 2, 3, 4, 5, 6, id};
        const bool wide = id & 1;
        const std::string name = "image-" + std::to_string(id);
        const std::string path = name + ".png";
        tc_texture_desc desc{};
        desc.pixels = {source, sizeof(source), wide ? 2u : 1u, wide ? 1u : 2u, 4};
        desc.name = name.c_str();
        desc.source_path = path.c_str();
        desc.encoding = wide ? TC_TEXTURE_ENCODING_SRGB : TC_TEXTURE_ENCODING_LINEAR;
        desc.flip_y = !wide;
        desc.transpose = wide;
        desc.mipmap = wide;
        desc.sampler = tc_sampler_desc_default();
        if (wide)
            desc.sampler.address_v = TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE;
        return tc_texture_publish(h, expected, &desc);
    }
    bool matches(const TcTextureRead& t, uint8_t id) {
        if (!t || !t->data || !t->name || !t->source_path)
            return false;
        const bool wide = id & 1;
        const uint8_t source[8] = {id, 1, 2, 3, 4, 5, 6, id};
        const std::string name = "image-" + std::to_string(id);
        return tc_texture_data_size(t.get()) == sizeof(source) && !std::memcmp(t->data, source, sizeof(source)) &&
               name == t->name && name + ".png" == t->source_path && t->width == (wide ? 2u : 1u) &&
               t->height == (wide ? 1u : 2u) && t->format == TC_TEXTURE_RGBA8 && t->channels == 4 &&
               t->encoding == (wide ? TC_TEXTURE_ENCODING_SRGB : TC_TEXTURE_ENCODING_LINEAR) &&
               t->sampler.address_v == (wide ? TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE : TC_SAMPLER_ADDRESS_REPEAT) &&
               bool(t->mipmap) == wide && bool(t->flip_y) != wide && bool(t->transpose) == wide;
    }

    struct Watch {
        tc_texture_handle h;
        uint32_t version;
        std::atomic<int> calls{0};
        std::thread::id thread;
        Watch(tc_texture_handle handle, uint32_t image)
            : h(handle),
              version(image) {
            REQUIRE(tc_texture_registry_add_destroy_hook(on_release, this));
        }
        ~Watch() {
            tc_texture_registry_remove_destroy_hook(on_release, this);
        }
        static void on_release(uint32_t index, uint32_t generation, uint32_t version, void* context) {
            auto& w = *static_cast<Watch*>(context);
            if (w.h.index == index && w.h.generation == generation && w.version == version) {
                w.thread = std::this_thread::get_id();
                ++w.calls;
            }
        }
    };
} // namespace

TEST_CASE("texture reads own pixels and labels across growth, unpublish, index reuse and teardown") {
    Registry registry;
    const auto h = tc_texture_declare("image", "catalog");
    auto owner = TcTexture::adopt(h);
    REQUIRE(owner.is_valid());
    REQUIRE(!owner.read());
    CHECK(owner.uuid() == "image" && owner.name() == "catalog");
    CHECK(tc_texture_owner_count(h) == 1);
    {
        auto other = TcTexture::adopt(tc_texture_declare("image", nullptr));
        auto weak = TcTexture::from_uuid("image");
        auto copied = weak;
        auto moved = std::move(copied);
        CHECK(!copied.is_valid() && moved.is_valid());
        CHECK(tc_texture_owner_count(h) == 4);
    }
    CHECK(tc_texture_owner_count(h) == 1);
    REQUIRE(publish(h, 0, 1));
    Watch watch(h, 1);
    auto pinned = owner.pinned();
    auto old = pinned.read();
    REQUIRE(matches(old, 1));
    const tc_texture local = *old.get();
    CHECK_FALSE(TcTextureRead::retain(&local));
    CHECK(tc_texture_owner_count(h) == 1);
    CHECK(!pinned.set_mipmap(false));
    std::vector<TcTexture> extra;
    for (int i = 0; i < 512; ++i)
        extra.push_back(TcTexture::adopt(tc_texture_create(nullptr)));
    REQUIRE(publish(h, 1, 2));
    REQUIRE(matches(owner.read(), 2));
    CHECK(matches(old, 1));
    REQUIRE(tc_texture_unpublish(h));
    CHECK(!tc_texture_contains("image"));
    CHECK(tc_handle_is_invalid(tc_texture_find_by_name("image-2")));
    CHECK(!publish(h, 2, 3));
    CHECK(matches(owner.read(), 2));
    owner = {};
    REQUIRE(!tc_texture_is_valid(h));
    const auto reissued = tc_texture_declare("image", "new");
    REQUIRE(reissued.index == h.index);
    REQUIRE(reissued.generation != h.generation);
    REQUIRE(publish(reissued, 0, 7));
    CHECK(!publish(h, 2, 4));
    CHECK(matches(TcTextureRead::read(reissued), 7));
    CHECK(!tc_texture_acquire(h));
    extra.clear();
    tc_texture_shutdown();
    tc_texture_init();
    const auto next = tc_texture_declare("image", "restart");
    REQUIRE(publish(next, 0, 5));
    CHECK(matches(old, 1));
    CHECK(pinned.name() == "image-1" && pinned.source_path() == "image-1.png");
    pinned = {};
    CHECK(watch.calls == 0);
    std::thread last([read = std::move(old)]() mutable { read = {}; });
    const auto last_id = last.get_id();
    last.join();
    CHECK(watch.calls == 1 && watch.thread == last_id);
    CHECK(matches(TcTextureRead::read(next), 5));
    CHECK(tc_texture_release_handle(next));
    CHECK(tc_texture_count() == 0);
}

TEST_CASE("sampler shares one image lifetime, image edits share bytes, stale candidates never retire a winner") {
    Registry registry;
    auto h = tc_texture_declare("shared", nullptr);
    REQUIRE(publish(h, 0, 1));
    auto owner = TcTexture::adopt(h);
    auto a = owner.read();
    Watch watch(h, a->version);
    auto catalog = TcTexture::adopt(tc_texture_declare("shared", "renamed"));
    auto sampler = a->sampler;
    sampler.mag_filter = TC_SAMPLER_FILTER_NEAREST;
    REQUIRE(owner.set_sampler(sampler));
    auto b = owner.read();
    REQUIRE(a->revision + 1 == b->revision && a->version == b->version);
    CHECK(owner.name() == "renamed");
    CHECK(tc_handle_eq(tc_texture_find_by_name("renamed"), h));
    catalog = {};
    CHECK(a->data == b->data && a->sampler.mag_filter != b->sampler.mag_filter);
    CHECK(!tc_texture_set_sampler_if_current(h, a->revision, &a->sampler));
    CHECK(!publish(h, a->revision, 2));
    const float numeric = 1;
    CHECK(!tc_texture_set_formatted_data(h, &numeric, sizeof(numeric), 1, 1, TC_TEXTURE_R32F));
    CHECK(owner.revision() == b->revision);
    REQUIRE(owner.set_encoding(tgfx::TextureEncoding::Linear));
    auto c = owner.read();
    CHECK(c->data == a->data && c->version == b->version + 1);
    CHECK(c->encoding != b->encoding && c->sampler.mag_filter == b->sampler.mag_filter);
    CHECK(owner.set_transforms(true, true, false));
    auto d = owner.read();
    CHECK(d->data == c->data && d->flip_x && !c->flip_x);
    a = {};
    CHECK(watch.calls == 0);
    b = {};
    CHECK(watch.calls == 1);
    CHECK(*static_cast<const uint8_t*>(d->data) == 1);
    const auto revision = owner.revision();
    Watch winner(h, d->version + 1);
    std::barrier gate(2);
    bool result[2]{};
    auto writer = [&](int i) {
        gate.arrive_and_wait();
        result[i] = publish(h, revision, 10 + i);
    };
    std::thread first(writer, 0), second(writer, 1);
    first.join();
    second.join();
    REQUIRE(result[0] != result[1]);
    CHECK(matches(owner.read(), result[0] ? 10 : 11));
    CHECK(winner.calls == 0);
    owner = {};
    CHECK(winner.calls == 1);
}

TEST_CASE("CPU image drafts own mip pixels before commit and share them only with sampler revisions") {
    Registry registry;
    auto owner = TcTexture::adopt(tc_texture_declare("mip-pixels", "image"));
    const auto h = owner.handle;
    uint8_t bytes[] = {0, 0, 0, 0, 255, 255, 255, 255};
    tc_texture_desc desc{};
    desc.pixels = {bytes, sizeof(bytes), 2, 1, 4};
    desc.encoding = TC_TEXTURE_ENCODING_SRGB;
    desc.sampler = tc_sampler_desc_default();
    desc.mipmap = true;
    auto* prepared = tc_texture_prepare(h, 0, &desc);
    REQUIRE(prepared);
    CHECK_FALSE(tc_texture_is_loaded(h));
    std::memset(bytes, 1, sizeof(bytes));
    REQUIRE(tc_texture_commit(prepared));
    auto first = owner.read();
    REQUIRE(first);
    const auto* upload = tc_texture_get_upload(first.get());
    REQUIRE(upload && upload->count == 2);
    CHECK(upload->levels[0].data == first->data);
    CHECK_EQ(upload->extra_bytes, 4u);
    CHECK_EQ(upload->levels[1].data[0], 188u);
    CHECK_EQ(upload->levels[1].data[3], 128u);
    tc_texture_info info{};
    REQUIRE(tc_texture_get_info(h, &info));
    CHECK_EQ(info.memory_bytes, 12u);

    auto* stale = tc_texture_prepare(h, first->revision, &desc);
    REQUIRE(stale);
    auto sampler = first->sampler;
    sampler.min_filter = TC_SAMPLER_FILTER_NEAREST;
    REQUIRE(owner.set_sampler(sampler));
    auto resampled = owner.read();
    CHECK(tc_texture_get_upload(resampled.get()) == upload);
    CHECK_FALSE(tc_texture_commit(stale));
    CHECK_EQ(owner.revision(), resampled->revision);
    auto* cancelled = tc_texture_prepare(h, owner.revision(), &desc);
    REQUIRE(cancelled);
    tc_texture_discard(cancelled);
    CHECK_EQ(owner.revision(), resampled->revision);

    Watch watch(h, first->version);
    REQUIRE(tc_texture_set_encoding(h, TC_TEXTURE_ENCODING_LINEAR));
    auto linear = owner.read();
    const auto* next = tc_texture_get_upload(linear.get());
    REQUIRE(next && next->count == 2);
    CHECK(linear->data == first->data);
    CHECK_EQ(next->levels[1].data[0], 128u);
    CHECK_EQ(upload->levels[1].data[0], 188u);
    first = {};
    CHECK_EQ(watch.calls.load(), 0);
    resampled = {};
    CHECK_EQ(watch.calls.load(), 1);
    REQUIRE(owner.set_mipmap(false));
    auto flat = owner.read();
    REQUIRE(tc_texture_get_upload(flat.get())->count == 1);
    CHECK_EQ(tc_texture_get_upload(flat.get())->extra_bytes, 0u);
    REQUIRE(tc_texture_get_info(h, &info));
    CHECK_EQ(info.memory_bytes, 8u);
}

TEST_CASE("RGB half floats expand before filtering while the original CPU layout is retained") {
    Registry registry;
    auto owner = TcTexture::adopt(tc_texture_create(nullptr));
    // (0, 1, 2), (2, 1, 0) in little-endian binary16.
    const uint16_t rgb[] = {0, 0x3c00, 0x4000, 0x4000, 0x3c00, 0};
    REQUIRE(tc_texture_set_formatted_data(owner.handle, rgb, sizeof(rgb), 2, 1, TC_TEXTURE_RGB16F));
    REQUIRE(owner.set_mipmap(true));
    auto read = owner.read();
    REQUIRE(read && read->format == TC_TEXTURE_RGB16F);
    CHECK_EQ(std::memcmp(read->data, rgb, sizeof(rgb)), 0);
    const auto* upload = tc_texture_get_upload(read.get());
    REQUIRE(upload && upload->format == TC_TEXTURE_RGBA16F && upload->count == 2);
    CHECK_EQ(upload->extra_bytes, 24u);
    const uint16_t white[] = {0x3c00, 0x3c00, 0x3c00, 0x3c00};
    REQUIRE_EQ(upload->levels[1].size, sizeof(white));
    CHECK_EQ(std::memcmp(upload->levels[1].data, white, sizeof(white)), 0);
}

TEST_CASE("unsupported CPU mip filtering rejects a replacement and preserves the previous image") {
    Registry registry;
    auto owner = TcTexture::adopt(tc_texture_create(nullptr));
    const auto h = owner.handle;
    const float pixels[] = {1.f, 3.f, 5.f};
    REQUIRE(tc_texture_set_formatted_data(h, pixels, sizeof(pixels), 3, 1, TC_TEXTURE_R32F));
    REQUIRE(owner.set_mipmap(true));
    auto held = owner.read();
    const auto* upload = tc_texture_get_upload(held.get());
    REQUIRE(upload && upload->count == 2 && upload->levels[1].size == sizeof(float));
    float result;
    std::memcpy(&result, upload->levels[1].data, sizeof(result));
    CHECK_EQ(result, 3.f);
    CHECK_FALSE(tc_texture_set_formatted_data(h, pixels, sizeof(pixels), 3, 1, TC_TEXTURE_DEPTH32F));
    auto after = owner.read();
    CHECK_EQ(after->revision, held->revision);
    CHECK(tc_texture_get_upload(after.get()) == upload);
    REQUIRE(owner.set_mipmap(false));
    REQUIRE(tc_texture_set_formatted_data(h, pixels, sizeof(pixels), 3, 1, TC_TEXTURE_DEPTH32F));
    CHECK_FALSE(owner.set_mipmap(true));
    CHECK_FALSE(owner.mipmap());
}

TEST_CASE("two texture readers retain coherent publications while another executor replaces pixels") {
    Registry registry;
    auto h = tc_texture_declare("hot", nullptr);
    REQUIRE(publish(h, 0, 1));
    std::barrier step(3);
    std::atomic<int> failures = 0;
    constexpr int rounds = 128;
    auto reader = [&] {
        for (int i = 1; i <= rounds; ++i) {
            auto old = TcTextureRead::read(h);
            step.arrive_and_wait();
            auto concurrent = TcTextureRead::read(h);
            if (!matches(concurrent, i) && !matches(concurrent, i + 1))
                ++failures;
            step.arrive_and_wait();
            auto current = TcTextureRead::read(h);
            if (!matches(old, i) || !matches(current, i + 1))
                ++failures;
        }
    };
    std::thread a(reader), b(reader);
    for (int i = 1; i <= rounds; ++i) {
        step.arrive_and_wait();
        CHECK(publish(h, i, i + 1));
        step.arrive_and_wait();
    }
    a.join();
    b.join();
    CHECK(failures == 0);
    CHECK(tc_texture_release_handle(h));
}

TEST_CASE("a failed attachment batch leaves both image versions alive") {
    Registry registry;
    const auto color = tc_texture_create_transient();
    const auto depth = tc_texture_create_transient();
    tc_texture_target_desc targets[] = {
        {color, 10, 20, TC_TEXTURE_RGBA8, TC_TEXTURE_ENCODING_LINEAR, TC_TEXTURE_USAGE_COLOR_ATTACHMENT},
        {depth, 10, 20, TC_TEXTURE_DEPTH32F, TC_TEXTURE_ENCODING_LINEAR, TC_TEXTURE_USAGE_DEPTH_ATTACHMENT}};
    REQUIRE(tc_texture_configure_targets(targets, 2));
    const auto a = TcTextureRead::read(color), b = TcTextureRead::read(depth);
    CHECK(tc_texture_is_gpu_first(a.get()) && !a->data && !b->data);
    REQUIRE(tc_texture_configure_targets(targets, 2));
    targets[0].width = 30;
    targets[1].width = 0;
    CHECK(!tc_texture_configure_targets(targets, 2));
    const auto unchanged = TcTextureRead::read(color);
    CHECK(unchanged.get() == a.get());
    targets[1].width = 30;
    REQUIRE(tc_texture_configure_targets(targets, 2));
    CHECK(!publish(color, a->revision + 1, 9));
    const auto newer = TcTextureRead::read(color), new_depth = TcTextureRead::read(depth);
    CHECK(a->width == 10 && b->width == 10 && newer->width == 30 && new_depth->width == 30);
    CHECK(newer->version == a->version + 1 && new_depth->version == b->version + 1);
    CHECK(tc_texture_release_handle(color) && tc_texture_release_handle(depth));
    CHECK(tc_texture_count() == 0);
}

TEST_CASE("built-in first acquisition completes an empty declaration and pins it once") {
    Registry registry;
    const auto empty = tc_texture_declare("__white_1x1__", nullptr);
    REQUIRE(!tc_texture_is_loaded(empty));
    std::barrier gate(4);
    std::atomic<int> failures = 0;
    auto factory = [&] {
        gate.arrive_and_wait();
        const auto h = tc_texture_get_white_1x1();
        auto t = TcTextureRead::read(h);
        if (!tc_handle_eq(h, empty) || !t || !t->data || t->width != 1 || t->height != 1)
            ++failures;
    };
    std::thread a(factory), b(factory), c(factory);
    factory();
    a.join();
    b.join();
    c.join();
    CHECK(failures == 0);
    CHECK(tc_texture_release_handle(empty));
    CHECK(tc_texture_owner_count(empty) == 1);
    CHECK(!publish(empty, 1, 9));
    auto sampler = tc_sampler_desc_default();
    sampler.address_v = TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE;
    CHECK(!tc_texture_set_sampler(empty, &sampler));
    CHECK(!tc_texture_release_handle(empty));
    CHECK(tc_texture_is_loaded(empty));
    const auto shadow = TcTexture::dummy_shadow_1x1();
    auto t = shadow.read();
    REQUIRE(t && t->format == TC_TEXTURE_DEPTH24 && t->sampler.compare_enable);
    float value = 0;
    std::memcpy(&value, t->data, sizeof(value));
    CHECK(value == 1.0f);
}

GUARD_TEST_MAIN();
