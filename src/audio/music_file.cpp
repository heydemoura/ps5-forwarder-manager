// ps5fwdgen - Read a music file as 48 kHz stereo, ready to be encoded.
// Copyright (C) 2026 BlackBearReloaded (PS5 AT9 Converter, the resampler's design)
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/music_file.hpp"

#include "audio/mp4_aac.hpp"
#include "third_party/dr_libs/flac.h"
#include "third_party/minimp3/mp3.h"
#include "third_party/stb/vorbis.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <numeric>
#include <vector>

namespace fwd::music_file
{

namespace
{

constexpr int kRate = 48000;
constexpr double kPi = 3.141592653589793238462643383279502884;
constexpr std::size_t kPiece = 4096; // frames decoded at a time

// The modified Bessel function of the first kind, order 0 (Kaiser window).
double bessel_i0(double x)
{
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < 64 && term > sum * 1e-17; ++k)
    {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
    }
    return sum;
}

// Turns whatever arrives, piece by piece, into 48 kHz stereo: a polyphase
// low-pass (Kaiser window, 100 dB) that passes up to 20 kHz.
class Resampler
{
  public:
    Resampler(ClipBuffer &out, std::size_t max_frames) : out_(out), max_frames_(max_frames)
    {
    }

    // The input's sample rate; false when it is not one this handles.
    bool start(int rate)
    {
        if (rate < 8000 || rate > 192000)
            return false;
        rate_ = rate;
        const int common = std::gcd(rate, kRate);
        up_ = kRate / common;
        down_ = rate / common;
        if (up_ > 640) // 11025 Hz needs that many phases; odd rates need far more
            return false;
        if (up_ == down_)
            return true;
        const double nyquist = std::min(rate, kRate) / 2.0;
        const double pass = std::min(20000.0, 0.9 * nyquist);
        const double width = (nyquist - pass) / rate;
        const double cutoff = (pass + nyquist) / 2.0 / rate;
        const double beta = 0.1102 * (100.0 - 8.7);
        const int taps = static_cast<int>(std::ceil((100.0 - 8.0) / (2.285 * 2.0 * kPi * width)));
        half_ = std::max(8, taps / 2 + 1);
        filter_.resize(static_cast<std::size_t>(up_ * 2 * half_));
        for (int phase = 0; phase < up_; ++phase)
        {
            float *row = &filter_[static_cast<std::size_t>(phase * 2 * half_)];
            std::vector<double> taps_of_phase(static_cast<std::size_t>(2 * half_));
            double sum = 0.0;
            for (int j = 0; j < 2 * half_; ++j)
            {
                const double t = j + 1 - half_ - static_cast<double>(phase) / up_;
                const double x = 2.0 * kPi * cutoff * t;
                const double window = std::max(1.0 - (t / half_) * (t / half_), 0.0);
                const double tap =
                    (x == 0.0 ? 1.0 : std::sin(x) / x) * bessel_i0(beta * std::sqrt(window));
                taps_of_phase[static_cast<std::size_t>(j)] = tap;
                sum += tap;
            }
            for (int j = 0; j < 2 * half_; ++j)
                row[j] = static_cast<float>(taps_of_phase[static_cast<std::size_t>(j)] / sum);
        }
        // Silence before the first sample, for the filter to reach back into.
        input_.assign(static_cast<std::size_t>(half_) * 2, 0.0f);
        return true;
    }

    int rate() const
    {
        return rate_;
    }

    bool full() const
    {
        return out_.size() >= max_frames_ * 2;
    }

    // The next frames, left and right interleaved.
    void add(const float *stereo, std::size_t frames)
    {
        received_ += frames;
        if (up_ == down_)
        {
            frames = std::min(frames, max_frames_ - out_.size() / 2);
            out_.append(stereo, frames * 2);
            return;
        }
        input_.insert(input_.end(), stereo, stereo + frames * 2);
        produce(max_frames_);
    }

    void finish()
    {
        if (up_ == down_ || received_ == 0)
            return;
        input_.resize(input_.size() + static_cast<std::size_t>(half_ + 1) * 2, 0.0f);
        const std::uint64_t whole =
            (received_ * static_cast<std::uint64_t>(up_) + static_cast<std::uint64_t>(down_) - 1) /
            static_cast<std::uint64_t>(down_);
        produce(static_cast<std::size_t>(std::min<std::uint64_t>(whole, max_frames_)));
    }

  private:
    void produce(std::size_t frames)
    {
        const std::size_t taps = static_cast<std::size_t>(2 * half_);
        std::size_t used = 0; // input frames no longer needed
        for (std::size_t n = out_.size() / 2; n < frames; ++n)
        {
            // Output n sits between input frames; the filter starts half_ - 1
            // before it, which is one past `position` in input_ (half_ frames
            // of silence come first).
            const std::uint64_t at =
                static_cast<std::uint64_t>(n) * static_cast<std::uint64_t>(down_);
            const std::uint64_t position = at / static_cast<std::uint64_t>(up_) + 1;
            const auto phase = static_cast<std::size_t>(at % static_cast<std::uint64_t>(up_));
            const auto first = static_cast<std::size_t>(position - dropped_);
            if ((first + taps) * 2 > input_.size())
                break;
            used = first;
            const float *row = &filter_[phase * taps];
            const float *in = &input_[first * 2];
            // Several sums at once, which the compiler turns into SIMD.
            float sums[8] = {};
            std::size_t j = 0;
            for (; j + 4 <= taps; j += 4)
                for (std::size_t i = 0; i < 4; ++i)
                {
                    sums[2 * i] += in[2 * (j + i)] * row[j + i];
                    sums[2 * i + 1] += in[2 * (j + i) + 1] * row[j + i];
                }
            for (; j < taps; ++j)
            {
                sums[0] += in[2 * j] * row[j];
                sums[1] += in[2 * j + 1] * row[j];
            }
            const float frame[2] = {sums[0] + sums[2] + sums[4] + sums[6],
                                    sums[1] + sums[3] + sums[5] + sums[7]};
            out_.append(frame, 2);
        }
        input_.erase(input_.begin(), input_.begin() + static_cast<std::ptrdiff_t>(used * 2));
        dropped_ += used;
    }

    ClipBuffer &out_; // with room for max_frames_
    std::size_t max_frames_;
    int rate_ = 0;
    int up_ = 1;
    int down_ = 1;
    int half_ = 0;
    std::vector<float> filter_; // [phase][tap]
    std::vector<float> input_;  // what the next outputs still need
    std::uint64_t dropped_ = 0; // frames erased from the front of input_
    std::uint64_t received_ = 0;
};

// Mixes interleaved frames down to stereo (WAV and FLAC channel order).
void to_stereo(const float *in, std::size_t frames, int channels, std::vector<float> &out)
{
    out.resize(frames * 2);
    // Front left and right, front centre, low frequency, then the surrounds.
    const float side = 0.70710678f;
    for (std::size_t i = 0; i < frames; ++i, in += channels)
    {
        float left = in[0];
        float right = channels > 1 ? in[1] : in[0];
        if (channels == 3 || channels >= 5)
        {
            left += side * in[2];
            right += side * in[2];
        }
        const int surround = channels == 4 ? 2 : channels == 5 ? 3 : 4;
        for (int c = surround; c + 1 < channels; c += 2)
        {
            left += side * in[c];
            right += side * in[c + 1];
        }
        out[2 * i] = left;
        out[2 * i + 1] = right;
    }
}

// Feeds the resampler, starting it with the first piece's rate.
class Sink
{
  public:
    Sink(ClipBuffer &out, std::size_t max_frames) : resampler_(out, max_frames)
    {
    }

    // False when there is nothing more to do: enough audio, or a bad rate.
    bool add(const float *in, std::size_t frames, int channels, int rate)
    {
        if (resampler_.rate() == 0 && !resampler_.start(rate))
        {
            error_ = "unsupported sample rate (" + std::to_string(rate) + " Hz)";
            return false;
        }
        if (rate != resampler_.rate() || channels < 1)
            return true; // a stray frame of something else
        if (channels == 2)
            resampler_.add(in, frames);
        else
        {
            to_stereo(in, frames, channels, stereo_);
            resampler_.add(stereo_.data(), frames);
        }
        return !resampler_.full();
    }

    void finish()
    {
        resampler_.finish();
    }

    const std::string &error() const
    {
        return error_;
    }

  private:
    Resampler resampler_;
    std::vector<float> stereo_;
    std::string error_;
};

bool starts_with(const unsigned char *data, std::size_t size, std::size_t at, const char *text)
{
    const std::size_t length = std::strlen(text);
    return size >= at + length && std::memcmp(data + at, text, length) == 0;
}

std::uint32_t le16(const unsigned char *p)
{
    return static_cast<std::uint32_t>(p[0] | p[1] << 8);
}

std::uint32_t le32(const unsigned char *p)
{
    return le16(p) | le16(p + 2) << 16;
}

// ---- formats ------------------------------------------------------------------

float wav_sample(const unsigned char *p, int bits, bool floating)
{
    switch (bits)
    {
    case 8:
        return static_cast<float>(p[0] - 128) / 128.0f;
    case 16:
        return static_cast<float>(static_cast<std::int16_t>(le16(p))) / 32768.0f;
    case 24:
        return static_cast<float>(static_cast<std::int32_t>(
                   le16(p) << 8 | static_cast<std::uint32_t>(p[2]) << 24)) /
               2147483648.0f;
    case 64:
    {
        double value;
        std::memcpy(&value, p, sizeof(value));
        return static_cast<float>(value);
    }
    default:
        break;
    }
    if (!floating)
        return static_cast<float>(static_cast<std::int32_t>(le32(p))) / 2147483648.0f;
    float value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

bool read_wav(const unsigned char *data, std::size_t size, Sink &sink, std::string &error)
{
    std::uint32_t format = 0;
    int channels = 0;
    int rate = 0;
    int bits = 0;
    std::size_t at = 12;
    while (at + 8 <= size)
    {
        const unsigned char *body = data + at + 8;
        // The last chunk may claim more than there is (a cut file).
        const std::size_t length = std::min<std::size_t>(le32(data + at + 4), size - at - 8);
        if (starts_with(data, size, at, "fmt ") && length >= 16)
        {
            format = le16(body);
            channels = static_cast<int>(le16(body + 2));
            rate = static_cast<int>(le32(body + 4));
            bits = static_cast<int>(le16(body + 14));
            if (format == 0xfffe && length >= 26)
                format = le16(body + 24); // the sub-format's first two bytes
        }
        else if (starts_with(data, size, at, "data"))
        {
            const bool floating = format == 3;
            const bool known =
                floating ? bits == 32 || bits == 64
                         : format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
            if (!known || channels < 1 || channels > 8)
            {
                error = "unsupported WAV encoding";
                return false;
            }
            const std::size_t sample = static_cast<std::size_t>(bits / 8);
            const std::size_t frames = length / (sample * static_cast<std::size_t>(channels));
            std::vector<float> piece;
            for (std::size_t done = 0; done < frames; done += kPiece)
            {
                const std::size_t count = std::min(kPiece, frames - done);
                piece.resize(count * static_cast<std::size_t>(channels));
                for (float &value : piece)
                {
                    value = wav_sample(body, bits, floating);
                    body += sample;
                }
                if (!sink.add(piece.data(), count, channels, rate))
                    break;
            }
            return true;
        }
        at += 8 + length + (length & 1);
    }
    error = "no audio in the WAV file";
    return false;
}

bool read_flac(const unsigned char *data, std::size_t size, Sink &sink, std::string &error)
{
    drflac *flac = drflac_open_memory(data, size, nullptr);
    if (flac == nullptr)
    {
        error = "damaged FLAC file";
        return false;
    }
    std::vector<float> piece(kPiece * flac->channels);
    std::uint64_t got = 0;
    while ((got = drflac_read_pcm_frames_f32(flac, kPiece, piece.data())) > 0)
        if (!sink.add(piece.data(), static_cast<std::size_t>(got), flac->channels,
                      static_cast<int>(flac->sampleRate)))
            break;
    drflac_close(flac);
    return true;
}

bool read_vorbis(const unsigned char *data, std::size_t size, Sink &sink, std::string &error)
{
    int code = 0;
    stb_vorbis *vorbis = stb_vorbis_open_memory(data, static_cast<int>(size), &code, nullptr);
    if (vorbis == nullptr)
    {
        error = "not Ogg Vorbis audio"; // Opus, most likely
        return false;
    }
    const int rate = static_cast<int>(stb_vorbis_get_info(vorbis).sample_rate);
    std::vector<float> piece(kPiece * 2);
    int got = 0;
    while ((got = stb_vorbis_get_samples_float_interleaved(vorbis, 2, piece.data(),
                                                           static_cast<int>(piece.size()))) > 0)
        if (!sink.add(piece.data(), static_cast<std::size_t>(got), 2, rate))
            break;
    stb_vorbis_close(vorbis);
    return true;
}

bool read_mp4(const unsigned char *data, std::size_t size, Sink &sink, std::string &error)
{
    aac::Mp4Stream stream;
    std::vector<float> piece;
    const bool ok = stream.decode_file(
        data, size,
        [&](const std::vector<std::int16_t> &pcm)
        {
            piece.resize(pcm.size());
            std::transform(pcm.begin(), pcm.end(), piece.begin(),
                           [](std::int16_t v) { return static_cast<float>(v) / 32768.0f; });
            const int channels = stream.channels();
            return sink.add(piece.data(), pcm.size() / static_cast<std::size_t>(channels), channels,
                            stream.sample_rate());
        });
    if (!ok)
        error = stream.error();
    return ok;
}

void read_mp3(const unsigned char *data, std::size_t size, Sink &sink)
{
    auto decoder = std::make_unique<mp3dec_t>();
    mp3dec_init(decoder.get());
    std::vector<float> piece(MINIMP3_MAX_SAMPLES_PER_FRAME);
    while (size > 0)
    {
        mp3dec_frame_info_t info{};
        const int window = static_cast<int>(std::min<std::size_t>(size, 1u << 16));
        const int frames = mp3dec_decode_frame(decoder.get(), data, window, piece.data(), &info);
        if (info.frame_bytes <= 0)
            break; // no more frames
        data += info.frame_bytes;
        size -= static_cast<std::size_t>(info.frame_bytes);
        if (frames > 0 &&
            !sink.add(piece.data(), static_cast<std::size_t>(frames), info.channels, info.hz))
            break;
    }
}

// The size of an ID3v2 tag at the start: its cover art can look like audio.
std::size_t id3_size(const unsigned char *data, std::size_t size)
{
    if (size < 10 || !starts_with(data, size, 0, "ID3"))
        return 0;
    std::size_t length = 0;
    for (int i = 6; i < 10; ++i)
        length = length << 7 | (data[i] & 0x7f);
    length += (data[5] & 0x10) != 0 ? 20 : 10; // header, and footer if there is one
    return std::min(length, size);
}

} // namespace

bool read(const unsigned char *data, std::size_t size, double max_seconds, ClipBuffer &pcm,
          std::string &error)
{
    error.clear();
    const auto max_frames = static_cast<std::size_t>(max_seconds * kRate);
    if (!pcm.reserve(max_frames * 2))
    {
        error = "not enough memory";
        return false;
    }
    const std::size_t tag = id3_size(data, size);
    data += tag;
    size -= tag;
    Sink sink(pcm, max_frames);
    bool ok = true;
    if (starts_with(data, size, 0, "RIFF") && starts_with(data, size, 8, "WAVE"))
        ok = read_wav(data, size, sink, error);
    else if (starts_with(data, size, 0, "fLaC"))
        ok = read_flac(data, size, sink, error);
    else if (starts_with(data, size, 0, "OggS"))
        ok = read_vorbis(data, size, sink, error);
    else if (starts_with(data, size, 4, "ftyp"))
        ok = read_mp4(data, size, sink, error);
    else
        read_mp3(data, size, sink);
    if (ok && !sink.error().empty())
    {
        error = sink.error();
        ok = false;
    }
    if (ok)
    {
        sink.finish();
        ok = pcm.size() > 0;
        if (!ok)
            error = "no audio in the file";
    }
    if (!ok)
        pcm.clear();
    return ok;
}

} // namespace fwd::music_file
