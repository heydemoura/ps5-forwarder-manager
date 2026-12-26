// ps5fwdgen - Read a music file as 48 kHz stereo, ready to be encoded.
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reads what the file picker offers: MP3 (minimp3), FLAC (dr_flac), Ogg Vorbis
// (stb_vorbis), WAV, and AAC in MP4 (FAAD2, see mp4_aac.hpp). The format is
// told from the content, not from the file's name.
#pragma once

#include "audio/clip_buffer.hpp"

#include <cstddef>
#include <string>

namespace fwd::music_file
{

// Decodes at most max_seconds from the start of the file to interleaved 48 kHz
// stereo (full scale is 1.0). A file that was cut short gives what it holds.
// Blocks; worker thread only. False sets error.
bool read(const unsigned char *data, std::size_t size, double max_seconds, ClipBuffer &pcm,
          std::string &error);

} // namespace fwd::music_file
