#include <algorithm>
#include <array>
#include <cstring>
#include <tcbase/tc_log.h>

#include "guard_main.h"

extern "C" {
#include <termin/audio/tc_audio_clip.h>
#include <termin/audio/tc_audio_clip_registry.h>
#include <termin/audio/tc_audio_engine.h>
#include <termin/audio/tc_audio_runtime.h>
}

TEST_CASE("audio clip registry rejects stale handles across slot reuse and rebootstrap") {
    tc_audio_runtime_init();

    const tc_audio_clip_handle first = tc_audio_clip_create("audio-first");
    REQUIRE(tc_audio_clip_is_valid(first));
    REQUIRE(tc_audio_clip_destroy(first));

    const tc_audio_clip_handle replacement = tc_audio_clip_create("audio-replacement");
    REQUIRE(tc_audio_clip_is_valid(replacement));
    CHECK_FALSE(tc_audio_clip_handle_eq(first, replacement));
    CHECK_FALSE(tc_audio_clip_is_valid(first));

    tc_audio_runtime_shutdown();
    CHECK_FALSE(tc_audio_clip_is_valid(replacement));

    tc_audio_runtime_init();
    const tc_audio_clip_handle after_rebootstrap = tc_audio_clip_create("audio-rebootstrap");
    REQUIRE(tc_audio_clip_is_valid(after_rebootstrap));
    CHECK_FALSE(tc_audio_clip_handle_eq(replacement, after_rebootstrap));
    CHECK_FALSE(tc_audio_clip_is_valid(replacement));
    REQUIRE(tc_audio_clip_destroy(after_rebootstrap));
    tc_audio_runtime_shutdown();
}

TEST_CASE("audio voices reference canonical PCM clips and render without a device") {
    tc_audio_runtime_init();
    tc_audio_engine_config config = tc_audio_engine_config_default();
    config.no_device = true;
    REQUIRE(tc_audio_engine_init(&config));

    const tc_audio_clip_handle handle = tc_audio_clip_declare("audio-offline", "offline", nullptr);
    REQUIRE(tc_audio_clip_is_valid(handle));
    tc_audio_clip* clip = tc_audio_clip_get(handle);
    REQUIRE(clip != nullptr);
    tc_audio_clip_add_ref(clip);

    std::array<float, 256> mono_frames{};
    mono_frames.fill(0.25f);
    REQUIRE(
        tc_audio_clip_set_pcm(handle, mono_frames.data(), mono_frames.size(), 48000, 1, TC_AUDIO_SAMPLE_FORMAT_F32));
    CHECK(tc_audio_clip_duration_ms(handle) == 5);

    const tc_audio_voice_handle voice = tc_audio_voice_create(handle);
    REQUIRE(tc_audio_voice_is_valid(voice));
    tc_audio_voice_set_spatialization(voice, false);
    tc_audio_voice_set_volume(voice, 0.5f);
    REQUIRE(tc_audio_voice_start(voice));
    CHECK_FALSE(tc_audio_clip_unload(handle));

    std::array<float, 128 * 2> output{};
    REQUIRE(tc_audio_engine_render(output.data(), 128));
    bool has_signal = false;
    for (float sample : output) {
        if (sample != 0.0f) {
            has_signal = true;
            break;
        }
    }
    CHECK(has_signal);

    REQUIRE(tc_audio_voice_destroy(voice));
    REQUIRE(tc_audio_clip_unload(handle));
    REQUIRE(tc_audio_clip_release(clip));
    CHECK_FALSE(tc_audio_clip_is_valid(handle));
    tc_audio_runtime_shutdown();
}

TEST_CASE("offline mixer keeps time across silence, pause and release of the final voice") {
    tc_audio_runtime_init();
    auto config = tc_audio_engine_config_default();
    config.no_device = true;
    REQUIRE(tc_audio_engine_init(&config));
    constexpr size_t frames = 4800;
    std::array<float, frames * 2> output{};
    const auto render_silence = [&]() {
        const auto start = tc_audio_engine_time_in_pcm_frames();
        output.fill(1.0f);
        REQUIRE(tc_audio_engine_render(output.data(), frames));
        CHECK(std::all_of(output.begin(), output.end(), [](float sample) { return sample == 0.0f; }));
        CHECK(tc_audio_engine_time_in_pcm_frames() == start + frames);
    };
    REQUIRE(tc_log_capture_start(32));
    render_silence();
    const auto clip = tc_audio_clip_create("audio-silence");
    REQUIRE(tc_audio_clip_is_valid(clip));
    tc_audio_clip_add_ref(tc_audio_clip_get(clip));
    std::array<float, frames> samples{};
    samples.fill(0.25f);
    REQUIRE(tc_audio_clip_set_pcm(clip, samples.data(), samples.size(), 48000, 1, TC_AUDIO_SAMPLE_FORMAT_F32));
    const auto first = tc_audio_voice_create(clip);
    REQUIRE(tc_audio_voice_start(first));
    REQUIRE(tc_audio_voice_pause(first));
    render_silence();
    REQUIRE(tc_audio_voice_destroy(first));
    render_silence();

    const auto next = tc_audio_voice_create(clip);
    tc_audio_voice_set_spatialization(next, false);
    REQUIRE(tc_audio_voice_start(next));
    REQUIRE(tc_audio_engine_render(output.data(), frames));
    CHECK(output[frames] > 0.0f);
    CHECK(tc_audio_engine_time_in_pcm_frames() == 4 * frames);
    REQUIRE(tc_audio_voice_destroy(next));
    render_silence();
    tc_log_record records[32];
    const size_t count = tc_log_capture_drain(records, 32, nullptr);
    for (size_t i = 0; i < count; ++i)
        CHECK(records[i].level != TC_LOG_ERROR);
    CHECK_FALSE(tc_audio_engine_render(nullptr, frames));
    const size_t errors = tc_log_capture_drain(records, 32, nullptr);
    tc_log_capture_stop();
    REQUIRE(errors == 1);
    CHECK(records[0].level == TC_LOG_ERROR);
    CHECK(std::strstr(records[0].message, "tc_audio_engine_render") != nullptr);
    CHECK(tc_audio_engine_time_in_pcm_frames() == 5 * frames);
    REQUIRE(tc_audio_clip_release(tc_audio_clip_get(clip)));
    tc_audio_runtime_shutdown();
}

TEST_CASE("Ogg Vorbis clips decode into canonical PCM and render offline") {
    tc_audio_runtime_init();
    tc_audio_engine_config config = tc_audio_engine_config_default();
    config.no_device = true;
    REQUIRE(tc_audio_engine_init(&config));

    const tc_audio_clip_handle clip_handle =
        tc_audio_clip_declare("audio-ogg-fixture", "Ogg fixture", TERMIN_AUDIO_TEST_OGG_PATH);
    REQUIRE(tc_audio_clip_is_valid(clip_handle));
    REQUIRE(tc_audio_clip_ensure_loaded(clip_handle));

    const tc_audio_clip* clip = tc_audio_clip_get(clip_handle);
    REQUIRE(clip != nullptr);
    CHECK(clip->header.is_loaded != 0);
    CHECK(clip->sample_format == TC_AUDIO_SAMPLE_FORMAT_F32);
    CHECK(clip->sample_rate == 8000);
    CHECK(clip->channels == 1);
    CHECK(clip->frame_count == 400);

    const tc_audio_voice_handle voice = tc_audio_voice_create(clip_handle);
    REQUIRE(tc_audio_voice_is_valid(voice));
    tc_audio_voice_set_spatialization(voice, false);
    REQUIRE(tc_audio_voice_start(voice));

    std::array<float, 512 * 2> output{};
    REQUIRE(tc_audio_engine_render(output.data(), 512));
    bool has_signal = false;
    for (float sample : output) {
        if (sample != 0.0f) {
            has_signal = true;
            break;
        }
    }
    CHECK(has_signal);

    REQUIRE(tc_audio_voice_destroy(voice));
    CHECK_FALSE(tc_audio_clip_is_valid(clip_handle));
    tc_audio_engine_shutdown();
    tc_audio_runtime_shutdown();
}

TEST_CASE("malformed Ogg fails without publishing loaded PCM") {
    tc_audio_runtime_init();
    const tc_audio_clip_handle clip_handle =
        tc_audio_clip_declare("audio-malformed-ogg", "Malformed Ogg", TERMIN_AUDIO_TEST_MALFORMED_OGG_PATH);
    REQUIRE(tc_audio_clip_is_valid(clip_handle));
    CHECK_FALSE(tc_audio_clip_ensure_loaded(clip_handle));

    const tc_audio_clip* clip = tc_audio_clip_get(clip_handle);
    REQUIRE(clip != nullptr);
    CHECK(clip->header.is_loaded == 0);
    CHECK(clip->pcm_frames == nullptr);
    CHECK(clip->frame_count == 0);
    CHECK(clip->sample_rate == 0);
    CHECK(clip->channels == 0);

    REQUIRE(tc_audio_clip_destroy(clip_handle));
    tc_audio_runtime_shutdown();
}

TEST_CASE("a source on the right stays on the right when the listener turns in the XY plane") {
    tc_audio_runtime_init();
    tc_audio_engine_config config = tc_audio_engine_config_default();
    config.no_device = true;
    REQUIRE(tc_audio_engine_init(&config));

    tc_audio_clip_handle clip = tc_audio_clip_create("audio-azimuth");
    REQUIRE(tc_audio_clip_is_valid(clip));
    tc_audio_clip_add_ref(tc_audio_clip_get(clip));
    std::array<float, 1024> mono{};
    mono.fill(0.1f);
    REQUIRE(tc_audio_clip_set_pcm(clip, mono.data(), mono.size(), 48000, 1, TC_AUDIO_SAMPLE_FORMAT_F32));

    // Start with the engine's default orientation, then turn by a quarter turn.
    const std::array<std::array<float, 2>, 4> forward = {{{0, 1}, {-1, 0}, {0, -1}, {1, 0}}};
    for (size_t i = 0; i < forward.size(); ++i) {
        const auto [x, y] = forward[i];
        if (i != 0)
            tc_audio_engine_set_listener_direction(x, y, 0);
        const auto voice = tc_audio_voice_create(clip);
        REQUIRE(tc_audio_voice_is_valid(voice));
        tc_audio_voice_set_spatialization(voice, true);
        tc_audio_voice_set_position(voice, x + y, y - x, 0);
        REQUIRE(tc_audio_voice_start(voice));
        std::array<float, 2048> output{};
        REQUIRE(tc_audio_engine_render(output.data(), mono.size()));
        double left = 0, right = 0;
        for (size_t sample = 1024; sample < output.size(); sample += 2) {
            left += output[sample] * output[sample];
            right += output[sample + 1] * output[sample + 1];
        }
        CHECK(right > left);
        REQUIRE(tc_audio_voice_destroy(voice));
    }
    REQUIRE(tc_audio_clip_release(tc_audio_clip_get(clip)));
    tc_audio_runtime_shutdown();
}

TEST_CASE("growing the voice pool keeps the original sound and its PCM source connected") {
    tc_audio_runtime_init();
    tc_audio_engine_config config = tc_audio_engine_config_default();
    config.no_device = true;
    REQUIRE(tc_audio_engine_init(&config));

    auto clip = tc_audio_clip_create("audio-many-voices");
    REQUIRE(tc_audio_clip_is_valid(clip));
    std::array<float, 4096> samples{};
    samples.fill(0.25f);
    REQUIRE(tc_audio_clip_set_pcm(clip, samples.data(), samples.size(), 48000, 1, TC_AUDIO_SAMPLE_FORMAT_F32));

    const auto first = tc_audio_voice_create(clip);
    REQUIRE(tc_audio_voice_is_valid(first));
    tc_audio_voice_set_spatialization(first, false);
    REQUIRE(tc_audio_voice_start(first));
    std::array<float, 512> output{};
    REQUIRE(tc_audio_engine_render(output.data(), 256));
    CHECK(output.back() > 0);

    const size_t initial_capacity = tc_audio_voice_capacity();
    for (size_t i = 0; i < initial_capacity; ++i) {
        const auto next = tc_audio_voice_create(clip);
        REQUIRE(tc_audio_voice_is_valid(next));
    }
    CHECK(tc_audio_voice_count() == initial_capacity + 1);
    CHECK(tc_audio_voice_capacity() > initial_capacity);
    CHECK_FALSE(tc_audio_clip_unload(clip));
    output.fill(0);
    REQUIRE(tc_audio_engine_render(output.data(), 256));
    CHECK(output.back() > 0);
    REQUIRE(tc_audio_voice_pause(first));
    REQUIRE(tc_audio_engine_render(output.data(), 256));
    CHECK(output.back() == 0);
    REQUIRE(tc_audio_voice_resume(first));
    REQUIRE(tc_audio_engine_render(output.data(), 256));
    CHECK(output.back() > 0);
    REQUIRE(tc_audio_voice_destroy(first));
    CHECK_FALSE(tc_audio_voice_is_valid(first));
    tc_audio_engine_shutdown();
    CHECK_FALSE(tc_audio_clip_is_valid(clip));
    tc_audio_runtime_shutdown();
}

GUARD_TEST_MAIN();
