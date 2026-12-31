// ps5fwdgen - Convert audio to ATRAC9 for a forwarder's selection music.
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later
//
// All of it happens on the console: the file is decoded (audio/music_file.hpp),
// brought to the level forwarders declare (audio/loudness.hpp) and encoded
// (audio/at9_encode.hpp). This used to be done by ps5-forwarder.mph.am's
// /api/convert-at9 endpoint. Blocking; worker thread only.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace net
{

// The most audio worth downloading for a clip (over two minutes of YouTube's
// 128 kb/s AAC).
constexpr std::size_t kAt9UploadLimit = 2000000;

// The most of a local file worth reading, as the app's whole heap is 128 MiB.
// 85 s of a CD-quality WAV fit; of a larger file only the start is used.
constexpr std::size_t kAt9SourceLimit = 16u << 20;

// Converts the first 85 s of an MP3, FLAC, Ogg Vorbis, WAV or M4A (AAC) file
// to ATRAC9. The format is told from the content; filename is not used. On
// success fills at9 and returns true; otherwise sets error.
bool convert_to_at9(const std::vector<unsigned char> &audio, const std::string &filename,
                    std::vector<unsigned char> &at9, std::string &error);

} // namespace net
