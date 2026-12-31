// ps5fwdgen - Bring selection music to the level the console expects.
// Copyright (C) 2026 BlackBearReloaded (PS5 AT9 Converter, the original)
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later
//
// All audio here is interleaved 48 kHz stereo, full scale 1.0.
#pragma once

#include <span>

namespace fwd::loudness
{

// Every forwarder's param.json declares pubtools.loudnessSnd0 as -28.00.
constexpr double kMusicLufs = -28.0;
constexpr double kMusicPeakDb = -2.0; // the highest true peak, dBTP

// Integrated loudness (ITU-R BS.1770-4) in LUFS; -infinity for silence.
double integrated(std::span<const float> pcm);

// The highest true peak (four times oversampled), full scale 1.0.
double true_peak(std::span<const float> pcm);

// Sets the clip to kMusicLufs, keeps its peaks under kMusicPeakDb, and fades
// its first and last 10 ms so that it starts and loops without a click.
void prepare_music(std::span<float> pcm);

} // namespace fwd::loudness
