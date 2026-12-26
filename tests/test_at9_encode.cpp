// ps5fwdgen - Host tests for encoding selection music to ATRAC9.
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the encoder writes is read back with the vendored decoder (LibAtrac9).

#include "audio/at9.hpp"
#include "audio/at9_encode.hpp"
#include "audio/loudness.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{

int failures = 0;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if (!(cond))                                                                               \
        {                                                                                          \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                                            \
        }                                                                                          \
    } while (0)

constexpr double kPi = 3.14159265358979323846;

std::uint32_t get32(const std::vector<unsigned char> &in, std::size_t at)
{
    return static_cast<std::uint32_t>(in[at]) | (static_cast<std::uint32_t>(in[at + 1]) << 8) |
           (static_cast<std::uint32_t>(in[at + 2]) << 16) |
           (static_cast<std::uint32_t>(in[at + 3]) << 24);
}

// White noise in [-1, 1], the same on every run.
float noise(std::uint32_t &state)
{
    state = state * 1664525u + 1013904223u;
    return static_cast<float>(static_cast<std::int32_t>(state)) / 2147483648.0f;
}

// Left: a 440 Hz tone. Right: 1 kHz, half as loud, with a little noise.
std::vector<float> tones(std::size_t frames, double level)
{
    std::vector<float> pcm(frames * 2);
    std::uint32_t seed = 1;
    for (std::size_t n = 0; n < frames; ++n)
    {
        const double t = static_cast<double>(n) / 48000.0;
        pcm[2 * n] = static_cast<float>(level * std::sin(2 * kPi * 440 * t));
        pcm[2 * n + 1] = static_cast<float>(level * 0.5 * std::sin(2 * kPi * 1000 * t)) +
                         static_cast<float>(level) * 0.01f * noise(seed);
    }
    return pcm;
}

// Signal to noise ratio of the decoded clip, in dB.
double fidelity(const std::vector<float> &pcm, const fwd::at9::Decoded &clip)
{
    double signal = 0.0;
    double error = 0.0;
    for (std::size_t i = 0; i < std::min(pcm.size(), clip.pcm.size()); ++i)
    {
        const double difference = clip.pcm[i] / 32768.0 - pcm[i];
        signal += static_cast<double>(pcm[i]) * pcm[i];
        error += difference * difference;
    }
    return 10.0 * std::log10(signal / error);
}

void test_round_trip_at_every_rate()
{
    const std::vector<float> pcm = tones(48000, 0.5);
    double last = 0.0;
    for (const int kbps : {72, 96, 120, 144, 168, 192})
    {
        std::vector<unsigned char> file;
        std::string error;
        CHECK(fwd::at9::encode(pcm.data(), 48000, kbps, 2, file, error));
        const fwd::at9::Decoded clip = fwd::at9::decode(file.data(), file.size());
        CHECK(clip.ok());
        CHECK(clip.channels == 2 && clip.sample_rate == 48000 && clip.frames == 48000);
        const double snr = fidelity(pcm, clip);
        CHECK(snr > 15.0);
        last = snr;
    }
    CHECK(last > 30.0);
}

void test_file_layout()
{
    // The chunks and values Sony's at9tool writes for a looped 192 kb/s file.
    const std::vector<float> pcm = tones(5000, 0.5);
    std::vector<unsigned char> file;
    std::string error;
    CHECK(fwd::at9::encode(pcm.data(), 5000, 192, 1, file, error));
    const std::size_t superframes = (5000 + 256 + 1023) / 1024;
    CHECK(file.size() == 168 + superframes * 512);
    CHECK(std::memcmp(file.data(), "RIFF", 4) == 0 && get32(file, 4) == file.size() - 8);
    CHECK(std::memcmp(file.data() + 8, "WAVEfmt ", 8) == 0 && get32(file, 16) == 52);
    CHECK(get32(file, 24) == 48000 && get32(file, 28) == 24000);
    CHECK((get32(file, 32) & 0xffff) == 512);
    const unsigned char config[4] = {0xfe, 0x74, 0x0f, 0xf0};
    CHECK(std::memcmp(file.data() + 64, config, 4) == 0);
    CHECK(std::memcmp(file.data() + 72, "fact", 4) == 0 && get32(file, 80) == 5000);
    CHECK(std::memcmp(file.data() + 92, "smpl", 4) == 0);
    CHECK(get32(file, 100 + 44) == 256 && get32(file, 100 + 48) == 5000 + 255);
    CHECK(std::memcmp(file.data() + 160, "data", 4) == 0);
    CHECK(get32(file, 164) == superframes * 512);
    CHECK(std::fabs(fwd::at9::duration(file.data(), file.size()) - 5000 / 48000.0) < 1e-9);
}

void test_same_bytes_with_any_thread_count()
{
    const std::vector<float> pcm = tones(48000 * 5, 0.3);
    std::vector<unsigned char> one;
    std::vector<unsigned char> many;
    std::string error;
    CHECK(fwd::at9::encode(pcm.data(), 48000 * 5, 192, 1, one, error));
    CHECK(fwd::at9::encode(pcm.data(), 48000 * 5, 192, 5, many, error));
    CHECK(one == many);
}

void test_hard_signals()
{
    constexpr std::size_t kFrames = 12000;
    std::vector<std::vector<float>> clips;
    clips.emplace_back(kFrames * 2, 0.0f); // silence
    clips.emplace_back(2, 0.5f);           // a single sample
    std::uint32_t seed = 7;
    std::vector<float> loud(kFrames * 2); // full-scale noise: the costliest
    for (float &v : loud)
        v = noise(seed);
    clips.push_back(loud);
    std::vector<float> square(kFrames * 2);
    for (std::size_t i = 0; i < square.size(); ++i)
        square[i] = i / 200 % 2 == 0 ? 1.0f : -1.0f;
    clips.push_back(square);
    std::vector<float> clicks(kFrames * 2, 0.0f);
    for (std::size_t i = 0; i < clicks.size(); i += 1555)
        clicks[i] = i % 2 == 0 ? 1.0f : -1.0f;
    clips.push_back(clicks);
    for (const std::vector<float> &pcm : clips)
        for (const int kbps : {72, 192})
        {
            std::vector<unsigned char> file;
            std::string error;
            CHECK(fwd::at9::encode(pcm.data(), pcm.size() / 2, kbps, 2, file, error));
            const fwd::at9::Decoded clip = fwd::at9::decode(file.data(), file.size());
            CHECK(clip.ok() && clip.frames == pcm.size() / 2);
        }
}

void test_refuses_what_does_not_fit()
{
    std::vector<unsigned char> file;
    std::string error;
    CHECK(!fwd::at9::encode(nullptr, 0, 192, 1, file, error) && !error.empty());
    const std::vector<float> pcm(48000 * 2 * 90, 0.0f); // 90 s at 192 kb/s: over 2 MiB
    error.clear();
    CHECK(!fwd::at9::encode(pcm.data(), pcm.size() / 2, 192, 1, file, error) && !error.empty());
    error.clear();
    CHECK(!fwd::at9::encode(pcm.data(), 48000, 100, 1, file, error) && !error.empty());
}

void test_loudness()
{
    // BS.1770: a 997 Hz sine at full scale in one channel reads -3.01 LUFS.
    std::vector<float> sine(48000 * 4, 0.0f);
    for (std::size_t n = 0; n < sine.size() / 2; ++n)
        sine[2 * n] = static_cast<float>(std::sin(2 * kPi * 997 * static_cast<double>(n) / 48000));
    CHECK(std::fabs(fwd::loudness::integrated(sine) + 3.01) < 0.02);
    CHECK(std::isinf(fwd::loudness::integrated(std::vector<float>(9600, 0.0f))));

    // A quarter-rate sine sampled off its peaks: 3 dB more than its samples.
    std::vector<float> between(48000);
    for (std::size_t n = 0; n < between.size() / 2; ++n)
        between[2 * n] = between[2 * n + 1] =
            static_cast<float>(0.5 * std::sin(kPi / 2 * static_cast<double>(n) + kPi / 4));
    CHECK(std::fabs(fwd::loudness::true_peak(between) - 0.5) < 0.02);
}

void test_prepare_music()
{
    std::vector<float> loud = tones(48000 * 3, 0.9);
    fwd::loudness::prepare_music(loud);
    CHECK(std::fabs(fwd::loudness::integrated(loud) + 28.0) < 0.1);
    CHECK(std::fabs(loud.front()) < 1e-4f && std::fabs(loud.back()) < 1e-4f);

    // Quiet noise with far louder clicks: the gain it needs would clip them.
    std::vector<float> peaky(48000 * 6);
    std::uint32_t seed = 3;
    for (float &v : peaky)
        v = 0.002f * noise(seed);
    for (std::size_t i = 24000; i < peaky.size(); i += 48000)
        peaky[i] = 0.9f;
    fwd::loudness::prepare_music(peaky);
    CHECK(fwd::loudness::true_peak(peaky) <= std::pow(10.0, -2.0 / 20.0) + 1e-6);

    std::vector<float> silent(9600, 0.0f);
    fwd::loudness::prepare_music(silent);
    CHECK(std::all_of(silent.begin(), silent.end(), [](float v) { return v == 0.0f; }));
}

} // namespace

int main()
{
    test_round_trip_at_every_rate();
    test_file_layout();
    test_same_bytes_with_any_thread_count();
    test_hard_signals();
    test_refuses_what_does_not_fit();
    test_loudness();
    test_prepare_music();
    if (failures != 0)
    {
        std::fprintf(stderr, "test_at9_encode: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("test_at9_encode: all passed\n");
    return 0;
}
