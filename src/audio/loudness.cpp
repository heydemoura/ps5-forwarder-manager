// ps5fwdgen - Bring selection music to the level the console expects.
// Copyright (C) 2026 BlackBearReloaded (PS5 AT9 Converter, the original)
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/loudness.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace fwd::loudness
{

namespace
{

constexpr double kPi = 3.141592653589793238462643383279502884;
constexpr std::size_t kRate = 48000;

struct Biquad
{
    double b0, b1, b2, a1, a2;
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

    double operator()(double x)
    {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        return y;
    }
};

double to_lufs(double power)
{
    return power > 0.0 ? -0.691 + 10.0 * std::log10(power)
                       : -std::numeric_limits<double>::infinity();
}

// The mean of the blocks louder than a gate.
double gated_mean(const std::vector<double> &blocks, double gate)
{
    double sum = 0.0;
    std::size_t count = 0;
    for (const double power : blocks)
        if (to_lufs(power) > gate)
        {
            sum += power;
            ++count;
        }
    return count > 0 ? sum / static_cast<double>(count) : 0.0;
}

// ---- true peak ----------------------------------------------------------------

constexpr int kPhases = 4;
constexpr int kTaps = 32;

// A windowed-sinc interpolator at the four quarter positions between samples.
struct Interpolator
{
    float taps[kPhases][kTaps];
    float gain = 0.0f; // the most any phase can raise a sample peak

    Interpolator()
    {
        for (int phase = 0; phase < kPhases; ++phase)
        {
            double row[kTaps];
            double sum = 0.0;
            for (int j = 0; j < kTaps; ++j)
            {
                const double t = j + 1 - kTaps / 2 - static_cast<double>(phase) / kPhases;
                const double x = kPi * 0.875 * t; // cut at 21 kHz
                const double window = std::cos(kPi * t / (kTaps + 1));
                row[j] = (x == 0.0 ? 1.0 : std::sin(x) / x) * window * window;
                sum += row[j];
            }
            float total = 0.0f;
            for (int j = 0; j < kTaps; ++j)
            {
                taps[phase][j] = static_cast<float>(row[j] / sum);
                total += std::fabs(taps[phase][j]);
            }
            gain = std::max(gain, total);
        }
    }
};

float sample_peak(std::span<const float> pcm)
{
    float peak = 0.0f;
    for (const float v : pcm)
        peak = std::max(peak, std::fabs(v));
    return peak;
}

// The true peak around frames [from, to), either channel.
float peak_between(const Interpolator &filter, std::span<const float> pcm, std::size_t from,
                   std::size_t to)
{
    const auto frames = static_cast<std::ptrdiff_t>(pcm.size() / 2);
    float peak = 0.0f;
    for (auto n = static_cast<std::ptrdiff_t>(from); n < static_cast<std::ptrdiff_t>(to); ++n)
    {
        const std::ptrdiff_t first = n + 1 - kTaps / 2;
        float edge[2 * kTaps];
        const float *in = edge;
        if (first >= 0 && first + kTaps <= frames)
            in = &pcm[static_cast<std::size_t>(first) * 2];
        else
            for (std::ptrdiff_t j = 0; j < kTaps; ++j)
                for (std::ptrdiff_t c = 0; c < 2; ++c)
                    edge[2 * j + c] = first + j >= 0 && first + j < frames
                                          ? pcm[static_cast<std::size_t>((first + j) * 2 + c)]
                                          : 0.0f;
        for (const auto &taps : filter.taps)
        {
            float sums[8] = {};
            for (int j = 0; j < kTaps; j += 4)
                for (int i = 0; i < 4; ++i)
                {
                    sums[2 * i] += in[2 * (j + i)] * taps[j + i];
                    sums[2 * i + 1] += in[2 * (j + i) + 1] * taps[j + i];
                }
            peak = std::max(peak, std::fabs(sums[0] + sums[2] + sums[4] + sums[6]));
            peak = std::max(peak, std::fabs(sums[1] + sums[3] + sums[5] + sums[7]));
        }
    }
    return peak;
}

// ---- limiter ------------------------------------------------------------------

// Gain is worked out for blocks of this many frames (1.3 ms) and drawn as a
// line between their middles.
constexpr std::size_t kBlock = 64;
constexpr std::ptrdiff_t kHold = 38; // blocks (50 ms) a peak lowers the gain around it

// Lowers the gain smoothly around every peak above the ceiling.
void limit(std::span<float> pcm, float ceiling)
{
    const Interpolator filter;
    if (sample_peak(pcm) * filter.gain <= ceiling)
        return; // no true peak can be above it
    const std::size_t frames = pcm.size() / 2;
    const std::size_t blocks = (frames + kBlock - 1) / kBlock;
    const auto last = static_cast<std::ptrdiff_t>(blocks) - 1;
    float target = ceiling;
    for (int pass = 0; pass < 8; ++pass)
    {
        std::vector<float> need(blocks, 1.0f);
        bool over = false;
        for (std::size_t b = 0; b < blocks; ++b)
        {
            const float peak =
                peak_between(filter, pcm, b * kBlock, std::min((b + 1) * kBlock, frames));
            if (peak > ceiling)
                over = true;
            if (peak > target)
                need[b] = target / peak;
        }
        if (!over)
            return;
        // The least gain in reach, then its average over half that reach: no
        // block ends above what it needs, and the gain never jumps.
        std::vector<float> held(blocks);
        std::vector<float> gain(blocks);
        const auto at = [last](std::ptrdiff_t b)
        { return static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(b, 0, last)); };
        for (std::ptrdiff_t b = 0; b <= last; ++b)
        {
            float least = 1.0f;
            for (std::ptrdiff_t i = b - kHold; i <= b + kHold; ++i)
                least = std::min(least, need[at(i)]);
            held[at(b)] = least;
        }
        for (std::ptrdiff_t b = 0; b <= last; ++b)
        {
            double sum = 0.0;
            for (std::ptrdiff_t i = b - kHold / 2; i <= b + kHold / 2; ++i)
                sum += held[at(i)];
            gain[at(b)] = static_cast<float>(sum / (kHold / 2 * 2 + 1));
        }
        for (std::size_t n = 0; n < frames; ++n)
        {
            const double position = (static_cast<double>(n) + 0.5) / kBlock - 0.5;
            const double whole = std::floor(position);
            const auto b = static_cast<std::ptrdiff_t>(whole);
            const auto part = static_cast<float>(position - whole);
            const float g = gain[at(b)] * (1.0f - part) + gain[at(b + 1)] * part;
            pcm[2 * n] *= g;
            pcm[2 * n + 1] *= g;
        }
        target *= 0.994f; // 0.05 dB lower, should a peak between blocks remain
    }
}

} // namespace

double integrated(std::span<const float> pcm)
{
    // The K weighting at 48 kHz: a high shelf, then a high-pass.
    const Biquad shelf{1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241,
                       0.73248077421585};
    const Biquad high_pass{1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621};
    Biquad shelves[2] = {shelf, shelf};
    Biquad high_passes[2] = {high_pass, high_pass};
    constexpr std::size_t kStep = kRate / 10;
    const std::size_t frames = pcm.size() / 2;
    std::vector<double> steps(frames / kStep + 1, 0.0); // energy of each 100 ms
    for (std::size_t n = 0; n < frames; ++n)
        for (std::size_t c = 0; c < 2; ++c)
        {
            const double v = high_passes[c](shelves[c](pcm[2 * n + c]));
            steps[n / kStep] += v * v;
        }
    if (frames < 4 * kStep) // shorter than a block: all of it
    {
        double sum = 0.0;
        for (const double energy : steps)
            sum += energy;
        return to_lufs(frames > 0 ? sum / static_cast<double>(frames) : 0.0);
    }
    // Blocks of 400 ms, one every 100 ms; those under -70 LUFS do not count,
    // nor do those 10 LU under the mean of the rest.
    std::vector<double> blocks;
    for (std::size_t s = 0; (s + 4) * kStep <= frames; ++s)
        blocks.push_back((steps[s] + steps[s + 1] + steps[s + 2] + steps[s + 3]) / (4.0 * kStep));
    const double loud = gated_mean(blocks, -70.0);
    return to_lufs(gated_mean(blocks, std::max(-70.0, to_lufs(loud) - 10.0)));
}

double true_peak(std::span<const float> pcm)
{
    const Interpolator filter;
    return peak_between(filter, pcm, 0, pcm.size() / 2);
}

void prepare_music(std::span<float> pcm)
{
    const double level = integrated(pcm);
    if (std::isfinite(level))
    {
        const auto gain = static_cast<float>(std::pow(10.0, (kMusicLufs - level) / 20.0));
        for (float &v : pcm)
            v *= gain;
    }
    limit(pcm, static_cast<float>(std::pow(10.0, kMusicPeakDb / 20.0)));

    const std::size_t frames = pcm.size() / 2;
    const std::size_t fade = std::min(frames, kRate / 100);
    for (std::size_t i = 0; i < fade; ++i)
    {
        const auto rise = static_cast<float>(
            0.5 - 0.5 * std::cos(kPi * (static_cast<double>(i) + 0.5) / static_cast<double>(fade)));
        for (std::size_t c = 0; c < 2; ++c)
        {
            pcm[2 * i + c] *= rise;
            pcm[2 * (frames - 1 - i) + c] *= rise;
        }
    }
}

} // namespace fwd::loudness
