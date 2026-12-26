// ps5fwdgen - Host tests for turning a music file into selection music.
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/music_file.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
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

void put(std::vector<unsigned char> &out, std::uint64_t v, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        out.push_back(static_cast<unsigned char>(v >> (8 * i)));
}

// A WAV of a 440 Hz tone, in every channel.
std::vector<unsigned char> make_wav(int rate, int channels, int bits, bool floating, double seconds)
{
    const auto frames = static_cast<std::uint32_t>(seconds * rate);
    const auto block = static_cast<std::uint32_t>(channels * bits / 8);
    std::vector<unsigned char> out{'R', 'I', 'F', 'F'};
    put(out, 36 + frames * block, 4);
    for (const char c : std::string("WAVEfmt "))
        out.push_back(static_cast<unsigned char>(c));
    put(out, 16, 4);
    put(out, floating ? 3 : 1, 2);
    put(out, static_cast<std::uint32_t>(channels), 2);
    put(out, static_cast<std::uint32_t>(rate), 4);
    put(out, static_cast<std::uint32_t>(rate) * block, 4);
    put(out, block, 2);
    put(out, static_cast<std::uint32_t>(bits), 2);
    for (const char c : std::string("data"))
        out.push_back(static_cast<unsigned char>(c));
    put(out, frames * block, 4);
    for (std::uint32_t n = 0; n < frames; ++n)
    {
        const double v = 0.25 * std::sin(2 * kPi * 440 * n / rate);
        std::uint64_t raw = 0;
        if (floating)
        {
            const auto value = static_cast<float>(v);
            std::uint32_t word;
            std::memcpy(&word, &value, 4);
            raw = word;
        }
        else if (bits == 8)
            raw = static_cast<std::uint64_t>(std::lround(v * 127) + 128);
        else
            raw = static_cast<std::uint64_t>(
                static_cast<std::int64_t>(v * std::ldexp(1.0, bits - 1)));
        for (int c = 0; c < channels; ++c)
            put(out, raw, bits / 8);
    }
    return out;
}

// How far the middle of the clip is from a pure 440 Hz tone, in dB.
double residue(std::span<const float> pcm)
{
    const std::size_t frames = pcm.size() / 2;
    double s = 0.0, c = 0.0, all = 0.0;
    std::size_t count = 0;
    for (std::size_t n = frames / 4; n < frames / 4 + 12000; ++n, ++count) // 110 whole periods
    {
        const double w = 2 * kPi * 440 * static_cast<double>(n) / 48000;
        s += pcm[2 * n] * std::sin(w);
        c += pcm[2 * n] * std::cos(w);
        all += static_cast<double>(pcm[2 * n]) * pcm[2 * n];
    }
    const double tone = 2.0 * (s * s + c * c) / static_cast<double>(count);
    return 10.0 * std::log10(std::max(all - tone, 1e-30) / all);
}

void test_resampling_is_clean()
{
    for (const int rate : {8000, 11025, 32000, 44100, 88200, 192000})
    {
        const std::vector<unsigned char> file = make_wav(rate, 2, 32, true, 1.0);
        fwd::ClipBuffer pcm;
        std::string error;
        CHECK(fwd::music_file::read(file.data(), file.size(), 85.0, pcm, error));
        CHECK(pcm.size() / 2 == 48000);
        CHECK(residue(pcm.samples()) < -90.0);
    }
}

void test_clip_buffer()
{
    fwd::ClipBuffer clip;
    CHECK(clip.size() == 0 && clip.samples().empty());
    const float samples[3] = {1.0f, 2.0f, 3.0f};
    CHECK(clip.reserve(4));
    clip.append(samples, 3);
    clip.append(samples, 3); // room for one more
    CHECK(clip.size() == 4 && clip.samples()[3] == 1.0f);
    CHECK(clip.reserve(2) && clip.size() == 0);
    CHECK(!clip.reserve(std::size_t{1} << 60) && clip.size() == 0);
}

} // namespace

int main()
{
    test_clip_buffer();
    test_resampling_is_clean();
    if (failures != 0)
    {
        std::fprintf(stderr, "test_at9_convert: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("test_at9_convert: all passed\n");
    return 0;
}
