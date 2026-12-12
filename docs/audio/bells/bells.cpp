// A mono clip, three spatial voices, two listener orientations. No device.
#include <termin/audio/tc_audio_runtime.h>
#include <termin/audio/tc_audio_voice.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

using termin::audio::TcAudioClip;
using termin::audio::TcAudioVoice;

constexpr int rate = 24000;
constexpr int frames = rate * 3 / 4;
constexpr double tau = 6.283185307179586;

static TcAudioClip bell() {
    auto clip = TcAudioClip::declare("handbook-bell", "Bell");
    std::vector<float> mono(frames);
    for (int i = 0; i < frames; ++i) {
        const double t = double(i) / rate;
        const double phase = tau * 523.25 * t;
        const double envelope = std::min(1.0, 400 * t) * std::exp(-8 * t);
        mono[i] = float(0.24 * envelope * (std::sin(phase) + 0.35 * std::sin(2.71 * phase)));
    }
    if (!clip.is_valid() || !tc_audio_clip_set_pcm(clip.handle, mono.data(), frames,
                                                   rate, 1, TC_AUDIO_SAMPLE_FORMAT_F32))
        throw std::runtime_error("cannot create the bell clip");
    return clip;
}

// A little-endian 16-bit stereo WAV, with no gain changes between takes.
static void write_wav(const char* path, const std::vector<float>& audio) {
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(path, std::ios::binary);
    auto le = [&](std::uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i)
            out.put(static_cast<char>((value >> (8 * i)) & 255));
    };
    const auto size = static_cast<std::uint32_t>(audio.size() * 2);
    out << "RIFF";
    le(36 + size, 4);
    out << "WAVEfmt ";
    le(16, 4);        // fmt chunk size
    le(1, 2);         // PCM
    le(2, 2);         // channels
    le(rate, 4);
    le(rate * 4, 4);  // bytes per second
    le(4, 2);         // bytes per frame
    le(16, 2);        // bits per sample
    out << "data";
    le(size, 4);
    for (float sample : audio)
        le(static_cast<std::uint16_t>(std::lround(32767 * std::clamp(sample, -1.0f, 1.0f))), 2);
    out.close();
}

static void record(const TcAudioClip& clip, float forward_y, const char* path) {
    tc_audio_engine_set_listener_direction(0, forward_y, 0);
    std::vector<float> take;
    std::vector<float> stereo(frames * 2);
    for (float x : {-1.0f, 0.0f, 1.0f}) {
        auto voice = TcAudioVoice::create(clip);
        if (!voice.is_valid())
            throw std::runtime_error("cannot create a voice");
        tc_audio_voice_set_spatialization(voice.handle, true);
        tc_audio_voice_set_position(voice.handle, x, std::sqrt(2.0f - x * x), 0);
        if (!voice.start() || !tc_audio_engine_render(stereo.data(), frames))
            throw std::runtime_error("cannot mix the bell");
        take.insert(take.end(), stereo.begin(), stereo.end());
    }
    write_wav(path, take);
}

int main() {
    tc_audio_runtime_init();
    int result = 0;
    try {
        auto config = tc_audio_engine_config_default();
        config.sample_rate = rate;
        config.no_device = true;
        if (!tc_audio_engine_init(&config))
            throw std::runtime_error("cannot initialize offline audio");
        const auto clip = bell();
        record(clip, 1, "front.wav");
        record(clip, -1, "back.wav");
    } catch (const std::exception& e) {
        std::cerr << "bells: " << e.what() << '\n';
        result = 1;
    }
    tc_audio_runtime_shutdown();
    return result;
}
