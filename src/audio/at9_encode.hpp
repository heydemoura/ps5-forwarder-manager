// ps5fwdgen - Encode selection music as ATRAC9 (snd0.at9), on the console.
// Copyright (C) 2026 BlackBearReloaded (PS5 AT9 Converter, the original encoder)
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A port of the encoder of PS5 AT9 Converter
// (https://github.com/BlackBearRevived/ps5-at9-converter) by way of PSGFX's
// C++ version of it (https://github.com/elripalda/psgfx). It is software only
// and writes the file at9tool would: 48 kHz stereo, one whole-track loop.
//
// The same input gives the same bytes as those two. What differs is how it
// runs: this app has a fixed 128 MiB heap and no C++ exceptions, so a clip is
// analysed and encoded a block of superframes at a time (about 2 MiB of
// working memory per thread) instead of holding its whole spectrum.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace fwd::at9
{

// The console refuses a larger snd0.at9.
constexpr std::size_t kMaxFileBytes = 2u << 20;

// 85 s at this rate, the longest clip the app makes, stays under that limit.
constexpr int kMusicBitrate = 192;

// Encodes interleaved 48 kHz stereo (full scale is 1.0) to a complete .at9
// file. kbps is 72, 96, 120, 144, 168 or 192. The work is split over `threads`
// threads, the caller's included; the result does not depend on how many.
// Blocks until done: worker thread only. False sets error.
bool encode(const float *pcm, std::size_t frames, int kbps, int threads,
            std::vector<unsigned char> &file, std::string &error);

} // namespace fwd::at9
