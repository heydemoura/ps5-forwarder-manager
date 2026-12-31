// ps5fwdgen - Convert audio to ATRAC9 for a forwarder's selection music.
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later

#include "net/at9_convert.hpp"

#include "audio/at9.hpp"
#include "audio/at9_encode.hpp"
#include "audio/loudness.hpp"
#include "audio/music_file.hpp"

namespace net
{

namespace
{

// Enough to take a few seconds, and to leave cores for the interface.
constexpr int kThreads = 4;

} // namespace

bool convert_to_at9(const std::vector<unsigned char> &audio, const std::string & /*filename*/,
                    std::vector<unsigned char> &at9, std::string &error)
{
    fwd::ClipBuffer pcm;
    if (!fwd::music_file::read(audio.data(), audio.size(), fwd::at9::kMaxMusicSeconds, pcm, error))
        return false;
    fwd::loudness::prepare_music(pcm.samples());
    return fwd::at9::encode(pcm.samples().data(), pcm.size() / 2, fwd::at9::kMusicBitrate, kThreads,
                            at9, error);
}

} // namespace net
