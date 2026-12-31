// ps5fwdgen - Host tests for turning a music file into selection music.
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later
//
// tests/fixtures/tone440* hold a 440 Hz tone in each format the file picker
// offers; every one must come out as the same tone in ATRAC9, at -28 LUFS.

#include "audio/at9.hpp"
#include "audio/loudness.hpp"
#include "audio/music_file.hpp"
#include "net/at9_convert.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <span>
#include <string>
#include <vector>

// stb_vorbis does not free everything when a damaged header makes it give up.
extern "C" const char *__lsan_default_suppressions()
{
    return "leak:start_decoder\n";
}

// The largest piece of memory asked for at once.
static std::atomic<std::size_t> g_largest{0};

void *operator new(std::size_t size)
{
    std::size_t largest = g_largest;
    while (size > largest && !g_largest.compare_exchange_weak(largest, size))
    {
    }
    void *p = std::malloc(size > 0 ? size : 1);
    if (p == nullptr)
        std::abort();
    return p;
}

void operator delete(void *p) noexcept
{
    std::free(p);
}

void operator delete(void *p, std::size_t) noexcept
{
    std::free(p);
}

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

std::vector<unsigned char> read_file(const std::string &path)
{
    std::vector<unsigned char> out;
    if (std::FILE *file = std::fopen(path.c_str(), "rb"))
    {
        unsigned char buffer[65536];
        std::size_t got;
        while ((got = std::fread(buffer, 1, sizeof(buffer), file)) > 0)
            out.insert(out.end(), buffer, buffer + got);
        std::fclose(file);
    }
    return out;
}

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

// The left channel's pitch, from its upward zero crossings.
double pitch(std::span<const float> pcm)
{
    const std::size_t frames = pcm.size() / 2;
    int crossings = 0;
    for (std::size_t n = frames / 4 + 1; n < frames * 3 / 4; ++n)
        if (pcm[2 * n - 2] < 0.0f && pcm[2 * n] >= 0.0f)
            ++crossings;
    return crossings * 48000.0 / static_cast<double>(frames * 3 / 4 - frames / 4);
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

void check_tone(const char *name, const std::vector<unsigned char> &file, double seconds)
{
    const int before = failures;
    CHECK(!file.empty());
    std::vector<unsigned char> at9;
    std::string error;
    CHECK(net::convert_to_at9(file, name, at9, error));
    CHECK(error.empty());
    const fwd::at9::Decoded clip = fwd::at9::decode(at9.data(), at9.size());
    CHECK(clip.ok() && clip.channels == 2 && clip.sample_rate == 48000);
    std::vector<float> pcm(clip.pcm.size());
    for (std::size_t i = 0; i < pcm.size(); ++i)
        pcm[i] = static_cast<float>(clip.pcm[i]) / 32768.0f;
    // Lossy formats add a few dozen milliseconds of padding.
    CHECK(std::fabs(static_cast<double>(clip.frames) / 48000.0 - seconds) < 0.12);
    CHECK(std::fabs(pitch(pcm) - 440.0) < 3.0);
    CHECK(std::fabs(fwd::loudness::integrated(pcm) + 28.0) < 0.3);
    if (failures != before)
        std::fprintf(stderr, "  in %s (%s)\n", name, error.c_str());
}

void test_every_format()
{
    check_tone("tone440_frag.m4a", read_file("tests/fixtures/tone440_frag.m4a"), 3.0);
    check_tone("tone440_plain.m4a", read_file("tests/fixtures/tone440_plain.m4a"), 1.0);
    check_tone("tone440.mp3", read_file("tests/fixtures/tone440.mp3"), 1.0);
    check_tone("tone440.flac", read_file("tests/fixtures/tone440.flac"), 1.0);
    check_tone("tone440.ogg", read_file("tests/fixtures/tone440.ogg"), 1.0);
    check_tone("48000/2/16", make_wav(48000, 2, 16, false, 1.0), 1.0);
    check_tone("44100/1/24", make_wav(44100, 1, 24, false, 1.0), 1.0);
    check_tone("96000/2/32f", make_wav(96000, 2, 32, true, 1.0), 1.0);
    check_tone("22050/1/8", make_wav(22050, 1, 8, false, 1.0), 1.0);
    check_tone("48000/6/16", make_wav(48000, 6, 16, false, 1.0), 1.0);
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

void test_long_file_is_cut()
{
    const std::vector<unsigned char> file = make_wav(44100, 2, 16, false, 100.0);
    std::vector<unsigned char> at9;
    std::string error;
    g_largest = 0;
    CHECK(net::convert_to_at9(file, "long.wav", at9, error));
    // The app's heap may have no larger piece free, and then the app would end.
    CHECK(g_largest <= 4u << 20);
    CHECK(fwd::at9::duration(at9.data(), at9.size()) == fwd::at9::kMaxMusicSeconds);
    CHECK(at9.size() < 2u << 20);
    CHECK(fwd::at9::trim(at9, fwd::at9::kMaxMusicSeconds) == at9); // short enough already
}

void test_cut_files_give_their_start()
{
    for (const char *name : {"tone440_frag.m4a", "tone440.mp3", "tone440.flac", "tone440.ogg"})
    {
        std::vector<unsigned char> file = read_file(std::string("tests/fixtures/") + name);
        file.resize(file.size() * 2 / 3);
        fwd::ClipBuffer pcm;
        std::string error;
        CHECK(fwd::music_file::read(file.data(), file.size(), 85.0, pcm, error));
        CHECK(pcm.size() / 2 > 48000 / 8);
        CHECK(std::fabs(pitch(pcm.samples()) - 440.0) < 10.0);
    }
}

void test_refuses_what_it_cannot_read()
{
    std::vector<std::vector<unsigned char>> files;
    files.emplace_back();
    const std::string page = "<!doctype html><html><body>not audio</body></html>";
    files.emplace_back(page.begin(), page.end());
    files.push_back(make_wav(48000, 2, 16, false, 0.0));
    files.push_back(make_wav(44101, 2, 16, false, 0.1)); // no such rate
    for (const char *name : {"tone440_plain.m4a", "tone440.flac", "tone440.ogg"})
    {
        std::vector<unsigned char> start = read_file(std::string("tests/fixtures/") + name);
        start.resize(40);
        files.push_back(std::move(start));
    }
    for (const std::vector<unsigned char> &file : files)
    {
        std::vector<unsigned char> at9;
        std::string error;
        CHECK(!net::convert_to_at9(file, "x", at9, error));
        CHECK(!error.empty() && at9.empty());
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

// A Vorbis header that promises more comments than it holds must not make the
// decoder free pointers that it never set.
void test_missing_vorbis_comments()
{
    const std::vector<unsigned char> good = read_file("tests/fixtures/tone440.ogg");
    const std::string mark = "\x03vorbis";
    const auto header = std::search(good.begin(), good.end(), mark.begin(), mark.end());
    CHECK(good.end() - header > 4096);
    if (good.end() - header <= 4096)
        return;
    // After the mark: the vendor's length and name, then how many comments.
    const std::size_t vendor = static_cast<std::size_t>(header - good.begin()) + mark.size();
    const std::size_t count = vendor + 4 + good[vendor];
    for (const int high : {0x00, 0x20, 0x7f})
    {
        std::vector<unsigned char> bad = good;
        bad[count] = 0xff;
        bad[count + 3] = static_cast<unsigned char>(high);
        fwd::ClipBuffer pcm;
        std::string error;
        CHECK(!fwd::music_file::read(bad.data(), bad.size(), 85.0, pcm, error));
        CHECK(pcm.size() == 0 && !error.empty());
    }
}

// Damaged files must fail or give something, never crash (run with ASan).
void test_damaged_files()
{
    std::uint32_t state = 1;
    for (const char *name :
         {"tone440_frag.m4a", "tone440_plain.m4a", "tone440.mp3", "tone440.flac", "tone440.ogg"})
    {
        const std::vector<unsigned char> good = read_file(std::string("tests/fixtures/") + name);
        for (int round = 0; round < 20; ++round)
        {
            std::vector<unsigned char> bad = good;
            for (int i = 0; i < 12; ++i)
            {
                state = state * 1664525u + 1013904223u;
                // Half of the damage goes to the headers.
                const std::size_t range = i % 2 == 0 ? bad.size() : std::size_t{2048};
                bad[(state >> 8) % std::min(range, bad.size())] =
                    static_cast<unsigned char>(state >> 24);
            }
            fwd::ClipBuffer pcm;
            std::string error;
            const bool ok = fwd::music_file::read(bad.data(), bad.size(), 85.0, pcm, error);
            CHECK(ok == (pcm.size() > 0) && ok == error.empty());
        }
    }
}

} // namespace

int main()
{
    test_clip_buffer();
    test_every_format();
    test_resampling_is_clean();
    test_long_file_is_cut();
    test_cut_files_give_their_start();
    test_refuses_what_it_cannot_read();
    test_missing_vorbis_comments();
    test_damaged_files();
    if (failures != 0)
    {
        std::fprintf(stderr, "test_at9_convert: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("test_at9_convert: all passed\n");
    return 0;
}
