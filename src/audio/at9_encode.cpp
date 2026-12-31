// ps5fwdgen - Encode selection music as ATRAC9 (snd0.at9), on the console.
// Copyright (C) 2026 BlackBearReloaded (PS5 AT9 Converter, the original encoder)
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later
//
// How it works: an ATRAC9 decoder derives most of its decisions from a few
// transmitted parameters. For every 256-sample frame this computes the MDCT,
// the tightest scale factors and, for each precision a quantization unit could
// get, the exact Huffman cost and the noise left (weighted by a masking
// threshold). It then tries every useful setting of the decoder's gradient
// parameters, and shares the superframe's fixed size among its four frames
// where it lowers the weighted noise the most.
//
// Sums are done in the order of the original (numpy's pairwise order), because
// ties between settings are common and a different order picks another one.
// The code tables are the vendored decoder's own (src/third_party/libatrac9).

#include "audio/at9_encode.hpp"

extern "C"
{
#include "third_party/libatrac9/huffCodes.h"
#include "third_party/libatrac9/tables.h"
}

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <pthread.h>
#include <utility>

namespace fwd::at9
{

namespace
{

constexpr int kFrame = 256; // samples (and coefficients) per frame
constexpr int kWindow = 2 * kFrame;
constexpr int kUnits = 30; // quantization units
constexpr int kFrames = 4; // frames per superframe
constexpr int kSuperframe = kFrame * kFrames;
constexpr int kChannels = 2;
constexpr int kRate = 48000;
constexpr int kDelay = 256; // the encoder delay, in samples
constexpr int kMinBand = 3;
constexpr int kMaxPrecision = 15; // more would need fine precision data
constexpr int kPrecisionCap = 17;
constexpr double kPi = 3.141592653589793238462643383279502884;
constexpr double kInf = std::numeric_limits<double>::infinity();

// Scale factor minus gradient, the range the precision tables cover.
constexpr int kDeltaMin = -40;
constexpr int kDeltaMax = 50;
constexpr int kDeltaSpan = kDeltaMax - kDeltaMin + 1;

// The decoder's gradient curve (LibAtrac9 keeps its copy private).
constexpr int kGradientCurve[48] = {1,  1,  1,  1,  2,  2,  2,  2,  3,  3,  3,  4,  4,  5,  5,  6,
                                    7,  8,  9,  10, 11, 12, 13, 15, 16, 18, 19, 20, 21, 22, 23, 24,
                                    25, 26, 26, 27, 27, 28, 28, 28, 29, 29, 29, 29, 30, 30, 30, 30};

int unit_start(int unit)
{
    return QuantUnitToCoeffIndex[unit];
}

int unit_size(int unit)
{
    return QuantUnitToCoeffCount[unit];
}

// numpy's pairwise summation.
double pairwise_sum(const double *a, int n)
{
    if (n < 8)
    {
        double sum = 0.0;
        for (int i = 0; i < n; ++i)
            sum += a[i];
        return sum;
    }
    if (n <= 128)
    {
        double r[8];
        for (int j = 0; j < 8; ++j)
            r[j] = a[j];
        int i = 8;
        for (; i < n - n % 8; i += 8)
            for (int j = 0; j < 8; ++j)
                r[j] += a[i + j];
        double sum = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i)
            sum += a[i];
        return sum;
    }
    int half = n / 2;
    half -= half % 8;
    return pairwise_sum(a, half) + pairwise_sum(a + half, n - half);
}

// numpy's reduceat over one segment: the first element, then the rest.
double segment_sum(const double *a, int n)
{
    return a[0] + pairwise_sum(a + 1, n - 1);
}

// ---- the decoder's rules ------------------------------------------------------

struct Gradient
{
    int mode = 0;
    int start_unit = 0;
    int end_unit = 0;
    int start_value = 0;
    int end_value = 0;
};

void gradient_curve(const Gradient &g, int unit_count, int out[kUnits + 1])
{
    std::fill(out, out + kUnits + 1, g.start_value);
    for (int i = g.end_unit; i <= std::min(unit_count, kUnits); ++i)
        out[i] = g.end_value;
    const int units = g.end_unit - g.start_unit;
    const int values = g.end_value - g.start_value;
    if (units <= 0 || values == 0)
        return;
    const int sign = values < 0 ? -1 : 1;
    const double scale = (std::abs(values) - 1) / 31.0;
    for (int i = g.start_unit; i < g.end_unit; ++i)
    {
        const int curve = kGradientCurve[(i - g.start_unit) * 48 / units];
        out[i] = g.start_value + sign * (1 + static_cast<int>(curve * scale));
    }
}

void precision_mask(const int *sf, int units, int mask[kUnits])
{
    std::fill(mask, mask + kUnits, 0);
    for (int i = 1; i < units; ++i)
    {
        const int delta = sf[i] - sf[i - 1];
        if (delta > 1)
            mask[i] += std::min(delta - 1, 5);
        else if (delta < -1)
            mask[i - 1] += std::min(-delta - 1, 5);
    }
}

int scale_precision(int mode, int p)
{
    if (p > 0)
    {
        if (mode == 1)
            return p / 2;
        if (mode == 2)
            return 3 * p / 8;
        if (mode == 3)
            return p / 4;
    }
    return p;
}

// Which of the two spectrum codebook sets the decoder picks for each unit.
void codebook_sets(const int *sf, int units, int sets[kUnits])
{
    std::fill(sets, sets + kUnits, 0);
    if (units <= 1)
        return;
    int s[kUnits + 1];
    std::copy(sf, sf + units, s);
    s[units] = sf[units - 1];
    int average = 0;
    if (units > 12)
    {
        int sum = 6;
        for (int i = 0; i < 12; ++i)
            sum += s[i];
        average = sum / 12; // scale factors are never negative
    }
    for (int i = 8; i < units; ++i)
    {
        const int low = std::min(s[i - 1], s[i + 1]);
        if (s[i] - low >= 3 || 2 * s[i] - s[i - 1] - s[i + 1] >= 3)
            sets[i] = 1;
    }
    for (int i = 12; i < units; ++i)
    {
        const int low = std::min(s[i - 1], s[i + 1]);
        if (sets[i] == 0 && s[i] - low >= 2 && s[i] >= average - (unit_size(i) == 16 ? 1 : 0))
            sets[i] = 1;
    }
}

// ---- tables -------------------------------------------------------------------

// The spectrum codebooks of one word length, and the groups of coefficients
// each of its symbols covers.
struct SpectrumBooks
{
    struct Group
    {
        int unit = 0;
        int first = 0; // coefficient
        int count = 0; // coefficients in the symbol: 1, 2 or 4
    };
    int word_length = 0;
    std::vector<Group> groups;
    int unit_groups[kUnits + 1] = {}; // the first group of each unit
};

// Every gradient setting worth trying for a number of coded units.
struct Candidates
{
    int count = 0;
    std::vector<Gradient> gradients;
    std::vector<int> values;  // [count][units]
    std::vector<int> offsets; // [count][units] into Costs' tables
    std::vector<int> header_bits;
};

struct Tables
{
    SpectrumBooks books[8]; // by word length, 2 to 7
    int precision[4][kDeltaSpan];
    int precision_plus[4][kDeltaSpan];             // with the boundary's extra bit
    std::array<Candidates, kUnits + 1> candidates; // by coded units
    double step[16];
    double inverse_step[16];
    // Psychoacoustic model.
    double spread[kUnits][kUnits]; // [maskee][masker]
    double bark[kUnits];
    double threshold[kUnits]; // the absolute threshold of hearing
    int bin_from[kUnits];
    int bin_to[kUnits];
    // Transforms.
    std::vector<double> basis; // [coefficient][sample], windowed MDCT
    double hann[kWindow];
    double twiddle_re[kFrame];
    double twiddle_im[kFrame];
};

int codebook_bits(int set, int word_length, int unit, int symbol)
{
    const HuffmanCodebook &book = HuffmanSpectrum[set][word_length][QuantUnitToCodebookIndex[unit]];
    return symbol < book.Length ? book.Bits[symbol] : 0;
}

double to_bark(double hz)
{
    return 13.0 * std::atan(0.00076 * hz) + 3.5 * std::atan((hz / 7500.0) * (hz / 7500.0));
}

double hearing_threshold_db(double hz)
{
    const double k = std::max(hz, 20.0) / 1000.0;
    const double t = k - 3.3;
    return 3.64 * std::pow(k, -0.8) - 6.5 * std::exp(-0.6 * (t * t)) + 1e-3 * std::pow(k, 4.0);
}

void make_candidates(int units, Candidates &out)
{
    // Mode, start unit, start value; in ascending order, which settles ties.
    std::vector<std::array<int, 3>> keys;
    for (int mode = 1; mode <= 3; ++mode)
        for (int unit = std::max(1, units - 12); unit <= std::min(kUnits, units + 2); ++unit)
            for (int value = 0; value < 27; ++value)
                keys.push_back({mode, unit, value});
    for (int value = 0; value < 31; ++value)
    {
        keys.push_back({1, 1, value});
        for (const int unit :
             {std::max(1, units - 8), std::max(1, units - 4), std::min(kUnits, units)})
            keys.push_back({0, unit, value});
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());

    out.count = static_cast<int>(keys.size());
    out.gradients.reserve(keys.size());
    out.header_bits.reserve(keys.size());
    out.values.reserve(keys.size() * static_cast<std::size_t>(units));
    out.offsets.reserve(keys.size() * static_cast<std::size_t>(units));
    for (const std::array<int, 3> &key : keys)
    {
        const Gradient gradient{key[0], key[1], 31, key[2], 31};
        int curve[kUnits + 1];
        gradient_curve(gradient, kUnits, curve);
        for (int u = 0; u < units; ++u)
        {
            out.values.push_back(curve[u]);
            out.offsets.push_back((gradient.mode * units + u) * kDeltaSpan - kDeltaMin);
        }
        out.gradients.push_back(gradient);
        // Mode, start and end units and values (modes 1 to 3 fix the ends), boundary.
        out.header_bits.push_back(gradient.mode == 0 ? 2 + 6 + 6 + 5 + 5 + 4 : 2 + 5 + 5 + 4);
    }
}

std::unique_ptr<Tables> make_tables(int max_band)
{
    auto tables = std::make_unique<Tables>();
    Tables &t = *tables;
    t.step[0] = t.inverse_step[0] = 0.0;
    for (int i = 0; i < 16; ++i)
    {
        t.step[i] = 2.0 / ((1 << (i + 1)) - 1);
        t.inverse_step[i] = 1.0 / t.step[i];
    }
    for (int length = 2; length <= 7; ++length)
    {
        SpectrumBooks &books = t.books[length];
        books.word_length = length;
        for (int u = 0; u < kUnits; ++u)
        {
            books.unit_groups[u] = static_cast<int>(books.groups.size());
            // The second set always exists for the units that can choose it.
            const int size =
                1 << HuffmanSpectrum[0][length][QuantUnitToCodebookIndex[u]].ValueCountPower;
            for (int first = unit_start(u); first < unit_start(u + 1); first += size)
                books.groups.push_back({u, first, size});
        }
        books.unit_groups[kUnits] = static_cast<int>(books.groups.size());
    }
    for (int mode = 0; mode < 4; ++mode)
        for (int i = 0; i < kDeltaSpan; ++i)
        {
            const int p = std::clamp(scale_precision(mode, kDeltaMin + i), 1, kPrecisionCap);
            t.precision[mode][i] = p;
            t.precision_plus[mode][i] = std::min(p + 1, kPrecisionCap);
        }
    for (int band = kMinBand; band <= max_band; ++band)
        make_candidates(BandToQuantUnitCount[band], t.candidates[BandToQuantUnitCount[band]]);

    const double bin_hz = kRate / 2.0 / kFrame;
    double low[kUnits];
    double high[kUnits];
    for (int u = 0; u < kUnits; ++u)
    {
        low[u] = unit_start(u) * bin_hz;
        high[u] = unit_start(u + 1) * bin_hz;
        t.bark[u] = to_bark((low[u] + high[u]) / 2.0);
        t.bin_from[u] = std::max(unit_start(u) - 1, 0);
        t.bin_to[u] = std::min(unit_start(u + 1) + 2, kFrame + 1);
        // The lowest threshold in the unit, with full scale at 110 dB SPL.
        const double step = (high[u] - low[u]) / 8;
        double lowest = kInf;
        for (int i = 0; i < 9; ++i)
            lowest = std::min(lowest, hearing_threshold_db(i == 8 ? high[u] : i * step + low[u]));
        t.threshold[u] = 32768.0 * 32768.0 * std::pow(10.0, (lowest - 110.0) / 10.0);
    }
    for (int a = 0; a < kUnits; ++a)
        for (int b = 0; b < kUnits; ++b)
        {
            const double distance = t.bark[a] - t.bark[b];
            const double fall = distance < 0 ? 27.0 * -distance : 12.0 * distance;
            t.spread[a][b] = std::pow(10.0, -fall / 10.0);
        }

    double window[kFrame];
    for (int n = 0; n < kFrame; ++n)
        window[n] = (std::sin(((n + 0.5) / kFrame - 0.5) * kPi) + 1.0) * 0.5;
    t.basis.resize(static_cast<std::size_t>(kFrame) * kWindow);
    for (int k = 0; k < kFrame; ++k)
        for (int n = 0; n < kWindow; ++n)
        {
            const double w = n < kFrame ? window[n] : window[kWindow - 1 - n];
            const double angle = (kPi / kFrame * (k + 0.5)) * ((n + 0.5) + kFrame / 2.0);
            t.basis[static_cast<std::size_t>(k) * kWindow + static_cast<std::size_t>(n)] =
                (std::cos(angle) * w) * (2.0 / kFrame);
        }
    for (int i = 0; i < kWindow; ++i)
        t.hann[i] = 0.5 + 0.5 * std::cos(kPi * (1.0 - kWindow + 2 * i) / (kWindow - 1));
    for (int i = 0; i < kFrame; ++i)
    {
        t.twiddle_re[i] = std::cos(-2.0 * kPi * i / kWindow);
        t.twiddle_im[i] = std::sin(-2.0 * kPi * i / kWindow);
    }
    return tables;
}

// ---- analysis -----------------------------------------------------------------

// One channel's frame before any coding decision.
struct Spectrum
{
    double coefficients[kFrame];
    double energy[kUnits];
    double mask[kUnits]; // the noise each unit hides
    int scale_factors[kUnits];
};

// |FFT|^2 of kWindow real samples, bins 0 to kFrame.
void power_spectrum(const Tables &t, const double *in, double *out)
{
    double re[kWindow];
    double im[kWindow] = {};
    for (int i = 0; i < kWindow; ++i)
    {
        int reversed = 0;
        for (int bit = 0; bit < 9; ++bit)
            if (i & (1 << bit))
                reversed |= 1 << (8 - bit);
        re[reversed] = in[i];
    }
    for (int length = 2; length <= kWindow; length <<= 1)
    {
        const int half = length / 2;
        const int stride = kWindow / length;
        for (int i = 0; i < kWindow; i += length)
            for (int j = i; j < i + half; ++j)
            {
                const double wr = t.twiddle_re[(j - i) * stride];
                const double wi = t.twiddle_im[(j - i) * stride];
                const double tr = re[j + half] * wr - im[j + half] * wi;
                const double ti = re[j + half] * wi + im[j + half] * wr;
                re[j + half] = re[j] - tr;
                im[j + half] = im[j] - ti;
                re[j] += tr;
                im[j] += ti;
            }
    }
    for (int k = 0; k <= kFrame; ++k)
    {
        const double magnitude = std::hypot(re[k], im[k]);
        out[k] = magnitude * magnitude;
    }
}

void analyse(const Tables &t, const double *block, Spectrum &out)
{
    // The MDCT as a matrix product, four coefficients at a time.
    for (int k = 0; k < kFrame; k += 4)
    {
        const double *row = &t.basis[static_cast<std::size_t>(k) * kWindow];
        double sum[4] = {};
        for (int n = 0; n < kWindow; ++n)
            for (int j = 0; j < 4; ++j)
                sum[j] += block[n] * row[j * kWindow + n];
        std::copy(sum, sum + 4, out.coefficients + k);
    }
    double windowed[kWindow];
    double power[kFrame + 1];
    for (int n = 0; n < kWindow; ++n)
        windowed[n] = block[n] * t.hann[n];
    power_spectrum(t, windowed, power);

    double squares[kFrame];
    for (int k = 0; k < kFrame; ++k)
        squares[k] = out.coefficients[k] * out.coefficients[k];
    for (int u = 0; u < kUnits; ++u)
    {
        out.energy[u] = segment_sum(squares + unit_start(u), unit_size(u));
        double peak = 0.0;
        for (int k = unit_start(u); k < unit_start(u + 1); ++k)
            peak = std::max(peak, std::fabs(out.coefficients[k]));
        // The smallest range, 2^(sf - 15), that covers the peak.
        out.scale_factors[u] =
            peak > 0.0 ? static_cast<int>(std::clamp(
                             std::ceil(std::log2(std::max(peak, 1e-300))) + 15, 0.0, 31.0))
                       : 0;
    }

    double log_power[kFrame + 1];
    for (int k = 0; k <= kFrame; ++k)
        log_power[k] = std::log(power[k] + 1e-12);
    const double to_db = 10.0 / std::log(10.0);
    for (int u = 0; u < kUnits; ++u)
    {
        const int from = t.bin_from[u];
        const int bins = t.bin_to[u] - from;
        const double geometric = pairwise_sum(log_power + from, bins) / bins;
        const double arithmetic = std::log(pairwise_sum(power + from, bins) / bins + 1e-12);
        const double tonality = std::clamp(to_db * (geometric - arithmetic) / -25.0, 0.0, 1.0);
        const double offset = tonality * std::min(14.5 + t.bark[u], 25.0) + (1.0 - tonality) * 5.5;
        double spread = 0.0;
        for (int m = 0; m < kUnits; ++m)
            spread += out.energy[m] * t.spread[u][m];
        out.mask[u] = std::max(spread * std::pow(10.0, -offset / 10.0), t.threshold[u]);
    }
}

// ---- bit writer ---------------------------------------------------------------

class BitWriter
{
  public:
    explicit BitWriter(std::vector<unsigned char> &out) : out_(out)
    {
    }

    void put(int value, int bits)
    {
        if (bits == 0)
            return;
        pending_ = (pending_ << bits) | (static_cast<std::uint32_t>(value) & ((1u << bits) - 1));
        count_ += bits;
        while (count_ >= 8)
        {
            count_ -= 8;
            out_.push_back(static_cast<unsigned char>(pending_ >> count_));
        }
    }

    void put(const HuffmanCodebook &book, int symbol)
    {
        put(book.Codes[symbol], book.Bits[symbol]);
    }

    // Fills the last byte with zeros.
    void align()
    {
        if (count_ > 0)
            put(0, 8 - count_);
    }

  private:
    std::vector<unsigned char> &out_;
    std::uint64_t pending_ = 0;
    int count_ = 0;
};

// ---- scale factors ------------------------------------------------------------

enum class ScaleKind
{
    plain,    // fixed length above a base
    delta,    // each from the one before, over a weight curve
    distance, // from a baseline (the other channel or the last frame)
    offset,   // the distances' differences
};

struct ScaleCoding
{
    bool valid = false;
    int bits = 0;
    int mode = 0; // as transmitted; its meaning depends on the channel
    ScaleKind kind = ScaleKind::plain;
    int length = 0;
    int base = 0;
    int weights = 0;
    const int *baseline = nullptr;
};

void keep_cheaper(ScaleCoding &best, const ScaleCoding &other)
{
    if (other.valid && (!best.valid || other.bits < best.bits))
        best = other;
}

ScaleCoding plain_scales(const int *sf, int units)
{
    const int low = *std::min_element(sf, sf + units);
    const int high = *std::max_element(sf, sf + units);
    ScaleCoding c;
    c.valid = true;
    c.mode = 1;
    for (int length = 2; length <= 4; ++length)
        if (high - low < (1 << length))
        {
            c.bits = 2 + 2 + 5 + units * length;
            c.length = length;
            c.base = low;
            return c;
        }
    c.bits = 2 + 2 + units * 5;
    c.length = 5;
    return c;
}

ScaleCoding delta_scales(const int *sf, int units)
{
    ScaleCoding best;
    for (int length = 3; length <= 6; ++length)
    {
        const HuffmanCodebook &book = HuffmanScaleFactorsUnsigned[length];
        const int limit = 1 << length;
        for (int w = 0; w < 8; ++w)
        {
            int raised[kUnits];
            int low = INT_MAX;
            int high = INT_MIN;
            for (int u = 0; u < units; ++u)
            {
                raised[u] = sf[u] + ScaleFactorWeights[w][u];
                low = std::min(low, raised[u]);
                high = std::max(high, raised[u]);
            }
            const int base = std::clamp(low, 0, 31);
            if (low < base || high - base >= limit)
                continue;
            ScaleCoding c;
            c.valid = true;
            c.bits = 2 + 3 + 5 + 2 + length;
            for (int u = 1; u < units; ++u)
                c.bits += book.Bits[(raised[u] - raised[u - 1]) & (limit - 1)];
            c.kind = ScaleKind::delta;
            c.length = length;
            c.base = base;
            c.weights = w;
            keep_cheaper(best, c);
        }
    }
    return best;
}

ScaleCoding distance_scales(const int *sf, int units, const int *baseline, int mode)
{
    ScaleCoding best;
    for (int length = 2; length <= 5; ++length)
    {
        const HuffmanCodebook &book = HuffmanScaleFactorsSigned[length];
        const int half = 1 << (length - 1);
        ScaleCoding c;
        c.valid = true;
        c.bits = 2 + 2;
        for (int u = 0; u < units && c.valid; ++u)
        {
            const int distance = sf[u] - baseline[u];
            const int bits =
                distance < -half || distance >= half ? 0 : book.Bits[distance & (2 * half - 1)];
            c.valid = bits > 0; // out of range, or a value without a code
            c.bits += bits;
        }
        c.mode = mode;
        c.kind = ScaleKind::distance;
        c.length = length;
        c.baseline = baseline;
        keep_cheaper(best, c);
    }
    return best;
}

ScaleCoding offset_scales(const int *sf, int units, const int *baseline, int mode)
{
    int distance[kUnits];
    for (int u = 0; u < units; ++u)
        distance[u] = sf[u] - baseline[u];
    const int low = *std::min_element(distance, distance + units);
    const int high = *std::max_element(distance, distance + units);
    const int base = std::clamp(low, -16, 15);
    ScaleCoding best;
    if (low < base)
        return best;
    for (int length = 1; length <= 4; ++length)
    {
        if (high - base >= (1 << length))
            continue;
        const HuffmanCodebook &book = HuffmanScaleFactorsUnsigned[length];
        ScaleCoding c;
        c.valid = true;
        c.bits = 2 + 5 + 2 + length;
        for (int u = 1; u < units; ++u)
            c.bits += book.Bits[(distance[u] - distance[u - 1]) & ((1 << length) - 1)];
        c.mode = mode;
        c.kind = ScaleKind::offset;
        c.length = length;
        c.base = base;
        c.baseline = baseline;
        keep_cheaper(best, c);
    }
    return best;
}

// The cheapest coding. last is the channel's previous frame in the superframe
// (null for the first) and left the other channel's frame (null for the left
// one). The order settles ties.
ScaleCoding choose_scales(const int *sf, int units, const int *last, const int *left)
{
    ScaleCoding best;
    keep_cheaper(best, delta_scales(sf, units));
    if (left == nullptr)
    {
        keep_cheaper(best, plain_scales(sf, units));
        if (last != nullptr)
        {
            keep_cheaper(best, distance_scales(sf, units, last, 2));
            keep_cheaper(best, offset_scales(sf, units, last, 3));
        }
    }
    else
    {
        keep_cheaper(best, distance_scales(sf, units, left, 1));
        keep_cheaper(best, offset_scales(sf, units, left, 2));
        if (last != nullptr)
            keep_cheaper(best, distance_scales(sf, units, last, 3));
    }
    return best;
}

void write_scales(BitWriter &out, const int *sf, int units, const ScaleCoding &c)
{
    const int mask = (1 << c.length) - 1;
    out.put(c.mode, 2);
    switch (c.kind)
    {
    case ScaleKind::plain:
        out.put(c.length - 2, 2);
        if (c.length < 5)
            out.put(c.base, 5);
        for (int u = 0; u < units; ++u)
            out.put(sf[u] - c.base, c.length);
        break;
    case ScaleKind::delta:
    {
        const unsigned char *weights = ScaleFactorWeights[c.weights];
        out.put(c.weights, 3);
        out.put(c.base, 5);
        out.put(c.length - 3, 2);
        out.put(sf[0] + weights[0] - c.base, c.length);
        for (int u = 1; u < units; ++u)
            out.put(HuffmanScaleFactorsUnsigned[c.length],
                    (sf[u] + weights[u] - sf[u - 1] - weights[u - 1]) & mask);
        break;
    }
    case ScaleKind::distance:
        out.put(c.length - 2, 2);
        for (int u = 0; u < units; ++u)
            out.put(HuffmanScaleFactorsSigned[c.length], (sf[u] - c.baseline[u]) & mask);
        break;
    case ScaleKind::offset:
        out.put(c.base + 16, 5);
        out.put(c.length - 1, 2);
        out.put(sf[0] - c.baseline[0] - c.base, c.length);
        for (int u = 1; u < units; ++u)
            out.put(HuffmanScaleFactorsUnsigned[c.length],
                    (sf[u] - c.baseline[u] - sf[u - 1] + c.baseline[u - 1]) & mask);
        break;
    }
}

// ---- one channel's frame --------------------------------------------------------

// The bits and weighted noise of every unit for every gradient mode and scale
// factor-gradient difference, without and with the boundary's extra bit.
struct Costs
{
    std::vector<double> bits;
    std::vector<double> noise;
    std::vector<double> bits_plus;
    std::vector<double> noise_plus;
};

struct ChannelFrame
{
    int sf[kUnits];
    int sets[kUnits];
    int mask[kUnits];
    int quantized[kMaxPrecision + 1][kFrame]; // by precision, from 1
    ScaleCoding coding;
};

// Some spectrum symbols have no code: at low precisions a pair (or a group of
// four) must hold a value of a minimum size. Raises the largest one to it.
void raise_to_codable(int quantized[][kFrame], const double *normalized)
{
    for (int p = 1; p <= 3; ++p)
    {
        const int least = 1 << (p - 1);
        for (int k = 0; k < unit_start(8); k += 2)
        {
            int *pair = quantized[p] + k;
            if (std::max(std::abs(pair[0]), std::abs(pair[1])) >= least)
                continue;
            const int at = std::fabs(normalized[k + 1]) > std::fabs(normalized[k]) ? 1 : 0;
            pair[at] = normalized[k + at] >= 0 ? least : -least;
        }
    }
    for (int k = unit_start(8); k < unit_start(12); k += 4)
    {
        int *group = quantized[1] + k;
        if (group[0] != 0 || group[1] != 0 || group[2] != 0 || group[3] != 0)
            continue;
        int at = 0;
        for (int i = 1; i < 4; ++i)
            if (std::fabs(normalized[k + i]) > std::fabs(normalized[k + at]))
                at = i;
        group[at] = normalized[k + at] >= 0 ? 1 : -1;
    }
}

int symbol_of(const SpectrumBooks::Group &group, int word_length, const int *quantized)
{
    int symbol = 0;
    for (int j = 0; j < group.count; ++j)
        symbol |= (quantized[group.first + j] & ((1 << word_length) - 1)) << (j * word_length);
    return symbol;
}

void quantize(const Tables &t, const Spectrum &in, int units, ChannelFrame &out, Costs &costs)
{
    std::fill(out.sf, out.sf + kUnits, 0);
    std::copy(in.scale_factors, in.scale_factors + units, out.sf);
    codebook_sets(out.sf, units, out.sets);
    precision_mask(out.sf, units, out.mask);

    double scale[kFrame];
    double normalized[kFrame];
    for (int u = 0; u < kUnits; ++u)
    {
        const double range = std::ldexp(1.0, out.sf[u] - 15);
        for (int k = unit_start(u); k < unit_start(u + 1); ++k)
        {
            scale[k] = range;
            normalized[k] = in.coefficients[k] / range;
        }
    }
    for (int p = 1; p <= kMaxPrecision; ++p)
    {
        const double limit = (1 << p) - 1;
        for (int k = 0; k < kFrame; ++k)
            out.quantized[p][k] = static_cast<int>(
                std::clamp(std::nearbyint(normalized[k] * t.inverse_step[p]), -limit, limit));
    }
    raise_to_codable(out.quantized, normalized);

    // Precisions above kMaxPrecision stay at infinity: never chosen.
    double bits[kUnits][kPrecisionCap + 1];
    double noise[kUnits][kPrecisionCap + 1];
    for (int u = 0; u < kUnits; ++u)
    {
        std::fill(bits[u], bits[u] + kPrecisionCap + 1, kInf);
        std::fill(noise[u], noise[u] + kPrecisionCap + 1, kInf);
    }
    for (int p = 1; p <= kMaxPrecision; ++p)
    {
        double squares[kFrame];
        for (int k = 0; k < kFrame; ++k)
        {
            const double error = (normalized[k] - out.quantized[p][k] * t.step[p]) * scale[k];
            squares[k] = error * error;
        }
        const int length = p + 1;
        for (int u = 0; u < units; ++u)
        {
            noise[u][p] = segment_sum(squares + unit_start(u), unit_size(u)) * (1.0 / in.mask[u]);
            int cost = 0;
            if (length > 7)
                cost = unit_size(u) * length;
            else
            {
                const SpectrumBooks &books = t.books[length];
                for (int g = books.unit_groups[u]; g < books.unit_groups[u + 1]; ++g)
                    cost += codebook_bits(out.sets[u], length, u,
                                          symbol_of(books.groups[g], length, out.quantized[p]));
            }
            bits[u][p] = cost;
        }
    }

    const std::size_t size = static_cast<std::size_t>(4 * units * kDeltaSpan);
    costs.bits.resize(size);
    costs.noise.resize(size);
    costs.bits_plus.resize(size);
    costs.noise_plus.resize(size);
    std::size_t at = 0;
    for (int mode = 0; mode < 4; ++mode)
        for (int u = 0; u < units; ++u)
            for (int d = 0; d < kDeltaSpan; ++d, ++at)
            {
                costs.bits[at] = bits[u][t.precision[mode][d]];
                costs.noise[at] = noise[u][t.precision[mode][d]];
                costs.bits_plus[at] = bits[u][t.precision_plus[mode][d]];
                costs.noise_plus[at] = noise[u][t.precision_plus[mode][d]];
            }
}

// ---- encoder --------------------------------------------------------------------

// The best setting of a frame for one size in bytes.
struct Option
{
    int bytes = 0;
    double noise = 0.0;
    int candidate = 0;
    int boundary = 0;
};

// One thread's working memory, kept from superframe to superframe.
struct Workspace
{
    std::vector<Spectrum> spectra; // [frame][channel]
    std::vector<int> bands;
    std::unique_ptr<ChannelFrame[]> frames{new ChannelFrame[kFrames * kChannels]};
    Costs costs[kChannels];
    std::vector<double> bits;  // [candidate][boundary]
    std::vector<double> noise; // [candidate][boundary]
    std::vector<Option> options[kFrames];
    std::vector<unsigned char> bytes;
};

enum class Outcome
{
    ok,
    too_large, // does not fit at this bandwidth
    broken,    // a bug: the writer and the size calculation disagree
};

class Encoder
{
  public:
    Encoder(const float *pcm, std::size_t frames, int kbps)
        : pcm_(pcm), samples_(static_cast<std::int64_t>(frames)),
          superframe_bytes_(kbps * 1000 / 8 * kSuperframe / kRate),
          superframes_(static_cast<int>((frames + kDelay + kSuperframe - 1) / kSuperframe)),
          max_band_(kbps >= 168   ? 16
                    : kbps >= 144 ? 15
                    : kbps >= 120 ? 14
                    : kbps >= 96  ? 13
                                  : 12),
          tables_(make_tables(max_band_)), data_(static_cast<std::size_t>(superframes_) *
                                                 static_cast<std::size_t>(superframe_bytes_))
    {
    }

    int superframe_bytes() const
    {
        return superframe_bytes_;
    }

    const std::vector<unsigned char> &data() const
    {
        return data_;
    }

    bool run(int threads)
    {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 512u << 10);
        std::vector<pthread_t> started;
        for (int i = 1; i < std::min(threads, (superframes_ + kBlock - 1) / kBlock); ++i)
        {
            pthread_t thread;
            if (pthread_create(&thread, &attr, &Encoder::work_entry, this) == 0)
                started.push_back(thread);
        }
        pthread_attr_destroy(&attr);
        work(); // this thread works too
        for (const pthread_t thread : started)
            pthread_join(thread, nullptr);
        return !broken_.load();
    }

  private:
    // Superframes a thread takes at a time, and how many around each one have
    // a say in its bandwidth.
    static constexpr int kBlock = 48;
    static constexpr int kAround = 2;

    static void *work_entry(void *self)
    {
        static_cast<Encoder *>(self)->work();
        return nullptr;
    }

    void work()
    {
        Workspace w;
        for (;;)
        {
            const int first = next_.fetch_add(kBlock);
            if (first >= superframes_ || broken_.load())
                return;
            if (!encode_block(first, std::min(first + kBlock, superframes_), w))
                broken_.store(true);
        }
    }

    bool encode_block(int first, int last, Workspace &w)
    {
        const int from = std::max(first - kAround, 0);
        const int to = std::min(last + kAround, superframes_);
        w.spectra.resize(static_cast<std::size_t>((to - from) * kFrames * kChannels));
        w.bands.resize(static_cast<std::size_t>(to - from));
        for (int s = from; s < to; ++s)
        {
            Spectrum *spectra = &w.spectra[index(s - from)];
            for (int f = 0; f < kFrames; ++f)
                for (int c = 0; c < kChannels; ++c)
                    analyse_frame(s * kFrames + f, c, spectra[f * kChannels + c]);
            w.bands[static_cast<std::size_t>(s - from)] = audible_band(spectra);
        }
        for (int s = first; s < last; ++s)
        {
            int band = kMinBand;
            for (int i = std::max(s - kAround, from); i <= std::min(s + kAround, to - 1); ++i)
                band = std::max(band, w.bands[static_cast<std::size_t>(i - from)]);
            band = std::min(band, max_band_);
            // Narrow the bandwidth until the superframe fits.
            Outcome outcome = Outcome::too_large;
            for (; band >= kMinBand && outcome == Outcome::too_large; --band)
                outcome = superframe(&w.spectra[index(s - from)], band, w);
            if (outcome != Outcome::ok)
                return false;
            std::copy(w.bytes.begin(), w.bytes.end(),
                      data_.begin() + static_cast<std::ptrdiff_t>(s) * superframe_bytes_);
        }
        return true;
    }

    static std::size_t index(int superframe)
    {
        return static_cast<std::size_t>(superframe * kFrames * kChannels);
    }

    void analyse_frame(int frame, int channel, Spectrum &out) const
    {
        // A frame's window starts one frame early: that is the encoder delay.
        const std::int64_t start = (static_cast<std::int64_t>(frame) - 1) * kFrame;
        double block[kWindow];
        for (int n = 0; n < kWindow; ++n)
        {
            const std::int64_t i = start + n;
            block[n] = i >= 0 && i < samples_ ? pcm_[i * kChannels + channel] * 32768.0 : 0.0;
        }
        analyse(*tables_, block, out);
    }

    // The narrowest bandwidth that keeps every unit above its mask.
    static int audible_band(const Spectrum *spectra)
    {
        int top = 0;
        for (int i = 0; i < kFrames * kChannels; ++i)
            for (int u = kUnits - 1; u >= top; --u)
                if (spectra[i].energy[u] > spectra[i].mask[u])
                    top = u + 1;
        int band = kMinBand;
        while (band < 18 && BandToQuantUnitCount[band] < top)
            ++band;
        return band;
    }

    Outcome superframe(const Spectrum *spectra, int band, Workspace &w) const
    {
        const int units = BandToQuantUnitCount[band];
        for (int f = 0; f < kFrames; ++f)
        {
            ChannelFrame *frame = &w.frames[f * kChannels];
            // Block and band headers, stereo flags and the extension flag.
            int fixed_bits = 2 + (f == 0 ? 9 : 0) + 2 + 1;
            for (int c = 0; c < kChannels; ++c)
            {
                quantize(*tables_, spectra[f * kChannels + c], units, frame[c], w.costs[c]);
                frame[c].coding =
                    choose_scales(frame[c].sf, units, f > 0 ? frame[c - kChannels].sf : nullptr,
                                  c > 0 ? frame[0].sf : nullptr);
                fixed_bits += frame[c].coding.bits;
            }
            if (!frame_options(frame, units, fixed_bits, w, w.options[f]))
                return Outcome::too_large;
        }
        std::array<int, kFrames> choice{};
        if (!allocate(w.options, choice))
            return Outcome::too_large;
        w.bytes.clear();
        for (int f = 0; f < kFrames; ++f)
        {
            const Option &option = w.options[f][static_cast<std::size_t>(choice[f])];
            const std::size_t before = w.bytes.size();
            if (!write_frame(&w.frames[f * kChannels], option, f == 0, band, w.bytes) ||
                w.bytes.size() - before != static_cast<std::size_t>(option.bytes))
                return Outcome::broken;
        }
        if (w.bytes.size() > static_cast<std::size_t>(superframe_bytes_))
            return Outcome::broken;
        // Sony's decoder refuses a superframe whose unused end is not all 0x01.
        w.bytes.resize(static_cast<std::size_t>(superframe_bytes_), 0x01);
        return Outcome::ok;
    }

    // For every size in bytes, the setting with the least noise; only those
    // that improve on every smaller size are kept.
    bool frame_options(const ChannelFrame *frame, int units, int fixed_bits, Workspace &w,
                       std::vector<Option> &out) const
    {
        const Candidates &candidates = tables_->candidates[static_cast<std::size_t>(units)];
        const int boundaries = std::min(15, units) + 1;
        const std::size_t size =
            static_cast<std::size_t>(candidates.count) * static_cast<std::size_t>(boundaries);
        w.bits.assign(size, 0.0);
        w.noise.assign(size, 0.0);
        for (int c = 0; c < kChannels; ++c)
        {
            const ChannelFrame &channel = frame[c];
            const Costs &costs = w.costs[c];
            for (int k = 0; k < candidates.count; ++k)
            {
                const int *values = &candidates.values[static_cast<std::size_t>(k * units)];
                const int *offsets = &candidates.offsets[static_cast<std::size_t>(k * units)];
                const bool masked = candidates.gradients[static_cast<std::size_t>(k)].mode != 0;
                std::size_t at[kUnits];
                double bits[kUnits];
                double noise[kUnits];
                for (int u = 0; u < units; ++u)
                {
                    const int delta = channel.sf[u] + (masked ? channel.mask[u] : 0) - values[u];
                    at[u] = static_cast<std::size_t>(offsets[u] +
                                                     std::clamp(delta, kDeltaMin, kDeltaMax));
                    bits[u] = costs.bits[at[u]];
                    noise[u] = costs.noise[at[u]];
                }
                double *bits_out = &w.bits[static_cast<std::size_t>(k * boundaries)];
                double *noise_out = &w.noise[static_cast<std::size_t>(k * boundaries)];
                const double all_bits = pairwise_sum(bits, units);
                const double all_noise = pairwise_sum(noise, units);
                double more_bits = 0.0;
                double more_noise = 0.0;
                for (int b = 0; b < boundaries; ++b)
                {
                    bits_out[b] += more_bits + all_bits;
                    noise_out[b] += more_noise + all_noise;
                    if (b + 1 < boundaries)
                    {
                        more_bits += costs.bits_plus[at[b]] - bits[b];
                        more_noise += costs.noise_plus[at[b]] - noise[b];
                    }
                }
            }
        }

        std::vector<Option> best(static_cast<std::size_t>(superframe_bytes_) + 1);
        for (int k = 0; k < candidates.count; ++k)
        {
            const int header = fixed_bits + candidates.header_bits[static_cast<std::size_t>(k)];
            for (int b = 0; b < boundaries; ++b)
            {
                const std::size_t at = static_cast<std::size_t>(k * boundaries + b);
                const double bytes = std::ceil((w.bits[at] + header) / 8.0);
                if (!(bytes <= superframe_bytes_)) // also infinity and NaN
                    continue;
                Option &slot = best[static_cast<std::size_t>(bytes)];
                if (slot.bytes == 0 || w.noise[at] < slot.noise)
                    slot = {static_cast<int>(bytes), w.noise[at], k, b};
            }
        }
        out.clear();
        for (const Option &option : best)
            if (option.bytes != 0 && (out.empty() || option.noise < out.back().noise))
                out.push_back(option);
        return !out.empty();
    }

    // Picks one option per frame: the least total noise within the superframe.
    bool allocate(const std::vector<Option> *options, std::array<int, kFrames> &choice) const
    {
        const std::size_t sizes = static_cast<std::size_t>(superframe_bytes_) + 1;
        std::vector<double> total(sizes, kInf); // by bytes used so far
        std::vector<double> next(sizes);
        std::vector<int> picked(sizes * kFrames, -1);
        total[0] = 0.0;
        for (int f = 0; f < kFrames; ++f)
        {
            int *pick = &picked[sizes * static_cast<std::size_t>(f)];
            std::fill(next.begin(), next.end(), kInf);
            for (std::size_t i = 0; i < options[f].size(); ++i)
            {
                const std::size_t bytes = static_cast<std::size_t>(options[f][i].bytes);
                for (std::size_t used = 0; used + bytes < sizes; ++used)
                {
                    const double noise = total[used] + options[f][i].noise;
                    if (noise < next[used + bytes])
                    {
                        next[used + bytes] = noise;
                        pick[used + bytes] = static_cast<int>(i);
                    }
                }
            }
            total.swap(next);
        }
        const auto least = std::min_element(total.begin(), total.end());
        if (!std::isfinite(*least))
            return false;
        std::size_t used = static_cast<std::size_t>(least - total.begin());
        for (int f = kFrames - 1; f >= 0; --f)
        {
            choice[static_cast<std::size_t>(f)] =
                picked[sizes * static_cast<std::size_t>(f) + used];
            const std::size_t i = static_cast<std::size_t>(choice[static_cast<std::size_t>(f)]);
            used -= static_cast<std::size_t>(options[f][i].bytes);
        }
        return true;
    }

    bool write_frame(const ChannelFrame *frame, const Option &option, bool first, int band,
                     std::vector<unsigned char> &bytes) const
    {
        const int units = BandToQuantUnitCount[band];
        const Gradient &gradient = tables_->candidates[static_cast<std::size_t>(units)]
                                       .gradients[static_cast<std::size_t>(option.candidate)];
        BitWriter out(bytes);
        out.put(first ? 0 : 1, 1); // not the superframe's first frame
        out.put(first ? 0 : 1, 1); // the band parameters are the first frame's
        if (first)
        {
            out.put(band - kMinBand, 4);
            out.put(band - kMinBand, 4); // where stereo coding starts: nowhere
            out.put(0, 1);               // no band extension
        }
        out.put(gradient.mode, 2);
        if (gradient.mode != 0)
        {
            out.put(gradient.start_unit, 5);
            out.put(gradient.start_value, 5);
        }
        else
        {
            out.put(gradient.start_unit, 6);
            out.put(gradient.end_unit - 1, 6);
            out.put(gradient.start_value, 5);
            out.put(gradient.end_value, 5);
        }
        out.put(option.boundary, 4);
        out.put(0, 1); // the primary channel is the left one
        out.put(0, 1); // no intensity stereo signs
        out.put(0, 1); // no band extension data

        int curve[kUnits + 1];
        gradient_curve(gradient, units, curve);
        for (int c = 0; c < kChannels; ++c)
        {
            const ChannelFrame &channel = frame[c];
            write_scales(out, channel.sf, units, channel.coding);
            for (int u = 0; u < units; ++u)
            {
                const int masked = gradient.mode != 0 ? channel.mask[u] : 0;
                const int p =
                    std::max(scale_precision(gradient.mode, channel.sf[u] + masked - curve[u]), 1) +
                    (u < option.boundary ? 1 : 0);
                if (p > kMaxPrecision)
                    return false;
                const int length = p + 1;
                if (length > 7)
                {
                    for (int k = unit_start(u); k < unit_start(u + 1); ++k)
                        out.put(channel.quantized[p][k], length);
                    continue;
                }
                const SpectrumBooks &books = tables_->books[length];
                const HuffmanCodebook &book =
                    HuffmanSpectrum[channel.sets[u]][length][QuantUnitToCodebookIndex[u]];
                for (int g = books.unit_groups[u]; g < books.unit_groups[u + 1]; ++g)
                {
                    const int symbol = symbol_of(books.groups[g], length, channel.quantized[p]);
                    if (symbol >= book.Length || book.Bits[symbol] == 0)
                        return false;
                    out.put(book, symbol);
                }
            }
        }
        out.align();
        return true;
    }

    const float *pcm_;
    std::int64_t samples_;
    int superframe_bytes_;
    int superframes_;
    int max_band_;
    std::unique_ptr<Tables> tables_;
    std::vector<unsigned char> data_;
    std::atomic<int> next_{0};
    std::atomic<bool> broken_{false};
};

// ---- the file -------------------------------------------------------------------

void put16(std::vector<unsigned char> &out, std::uint32_t v)
{
    out.push_back(static_cast<unsigned char>(v));
    out.push_back(static_cast<unsigned char>(v >> 8));
}

void put32(std::vector<unsigned char> &out, std::uint32_t v)
{
    put16(out, v & 0xffff);
    put16(out, v >> 16);
}

void put_chunk(std::vector<unsigned char> &out, const char *id, std::size_t size)
{
    out.insert(out.end(), id, id + 4);
    put32(out, static_cast<std::uint32_t>(size));
}

constexpr std::size_t kHeaderBytes = 12 + (8 + 52) + (8 + 12) + (8 + 60) + 8;

// The chunks at9tool writes for a whole-track loop, in its order.
void write_file(const Encoder &encoder, std::size_t frames, std::vector<unsigned char> &out)
{
    static constexpr unsigned char kGuid[16] = {0xd2, 0x42, 0xe1, 0x47, 0xba, 0x36, 0x8d, 0x4d,
                                                0x88, 0xfc, 0x61, 0x65, 0x4f, 0x8c, 0x83, 0x6c};
    const auto samples = static_cast<std::uint32_t>(frames);
    const auto block = static_cast<std::uint32_t>(encoder.superframe_bytes());
    out.clear();
    out.reserve(kHeaderBytes + encoder.data().size());
    put_chunk(out, "RIFF", kHeaderBytes - 8 + encoder.data().size());
    out.insert(out.end(), {'W', 'A', 'V', 'E'});

    put_chunk(out, "fmt ", 52);
    put16(out, 0xfffe); // WAVE_FORMAT_EXTENSIBLE
    put16(out, kChannels);
    put32(out, kRate);
    put32(out, static_cast<std::uint32_t>(static_cast<std::uint64_t>(block) * kRate / kSuperframe));
    put16(out, block);
    put16(out, 0);  // bits per sample
    put16(out, 34); // bytes that follow
    put16(out, kSuperframe);
    put32(out, 0x3); // front left and right
    out.insert(out.end(), kGuid, kGuid + sizeof(kGuid));
    put32(out, 1); // version
    // The decoder's configuration, big-endian: a marker, 48 kHz, one stereo
    // block, the frame size less one, four frames per superframe.
    const std::uint32_t config =
        0xfe000000u | 7u << 20 | 2u << 17 | (block / kFrames - 1) << 5 | 2u << 3;
    for (const int shift : {24, 16, 8, 0})
        out.push_back(static_cast<unsigned char>(config >> shift));
    put32(out, 0);

    put_chunk(out, "fact", 12);
    put32(out, samples);
    put32(out, kDelay);
    put32(out, kDelay);

    put_chunk(out, "smpl", 60);
    for (const std::uint32_t v : {0u, 0u, 20833u /* ns per sample */, 60u, 0u, 0u, 0u, 1u, 24u})
        put32(out, v);
    for (const std::uint32_t v : {0u, 0u, std::uint32_t{kDelay}, samples + kDelay - 1, 0u, 0u})
        put32(out, v);

    put_chunk(out, "data", encoder.data().size());
    out.insert(out.end(), encoder.data().begin(), encoder.data().end());
}

} // namespace

bool encode(const float *pcm, std::size_t frames, int kbps, int threads,
            std::vector<unsigned char> &file, std::string &error)
{
    file.clear();
    if (kbps < 72 || kbps > 192 || kbps % 24 != 0)
    {
        error = "unsupported ATRAC9 bit rate";
        return false;
    }
    if (pcm == nullptr || frames == 0)
    {
        error = "no audio to encode";
        return false;
    }
    if (static_cast<std::uint64_t>(frames) * static_cast<std::uint64_t>(kbps) * 125 / kRate >
        kMaxFileBytes)
    {
        error = "the clip is too long for the 2 MiB the console allows";
        return false;
    }
    Encoder encoder(pcm, frames, kbps);
    if (!encoder.run(threads))
    {
        error = "the ATRAC9 encoder failed";
        return false;
    }
    write_file(encoder, frames, file);
    if (file.size() > kMaxFileBytes)
    {
        file.clear();
        error = "the clip is too long for the 2 MiB the console allows";
        return false;
    }
    return true;
}

} // namespace fwd::at9
