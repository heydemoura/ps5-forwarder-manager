// ps5fwdgen - Memory for a whole clip of decoded audio, outside the app's heap.
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later
//
// 85 s of 48 kHz stereo take 32 MB as floats. The app's fixed heap may have
// that much free but not in one piece (after a few songs were streamed, for
// one), and there an allocation that fails ends the app. So a clip has pages
// of its own, which go back to the system with it.
#pragma once

#include <cstddef>
#include <cstring>
#include <span>
#include <sys/mman.h>

namespace fwd
{

class ClipBuffer
{
  public:
    ClipBuffer() = default;
    ClipBuffer(const ClipBuffer &) = delete;
    ClipBuffer &operator=(const ClipBuffer &) = delete;

    ~ClipBuffer()
    {
        release();
    }

    // Makes room for this many samples, and empties the buffer. False when
    // there is no memory for them.
    bool reserve(std::size_t samples)
    {
        size_ = 0;
        if (samples <= capacity_)
            return true;
        release();
        void *pages = mmap(nullptr, samples * sizeof(float), PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANON, -1, 0);
        if (pages == MAP_FAILED)
            return false;
        data_ = static_cast<float *>(pages);
        capacity_ = samples;
        return true;
    }

    // Adds samples at the end; those there is no room for are left out.
    void append(const float *samples, std::size_t count)
    {
        if (count > capacity_ - size_)
            count = capacity_ - size_;
        if (count == 0)
            return;
        std::memcpy(data_ + size_, samples, count * sizeof(float));
        size_ += count;
    }

    void clear()
    {
        size_ = 0;
    }

    std::size_t size() const
    {
        return size_;
    }

    std::span<float> samples()
    {
        return {data_, size_};
    }

  private:
    void release()
    {
        if (data_ != nullptr)
            munmap(data_, capacity_ * sizeof(float));
        data_ = nullptr;
        capacity_ = 0;
        size_ = 0;
    }

    float *data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t capacity_ = 0;
};

} // namespace fwd
