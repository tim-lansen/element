// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <element/juce/audio_basics.hpp>
#include <atomic>
#include <cstdint>

namespace element {

/** A single-writer, single-reader audio FIFO with asynchronous sample-rate conversion.

    The writer stores frames at its own clock rate. The reader retrieves frames at a
    different rate and the FIFO gently adjusts its consumption rate to keep a stable
    amount of buffered audio. All storage is allocated by reset(), before streaming.
 */
class ResamplingFifo
{
public:
    ResamplingFifo() = default;

    /** Allocates storage and clears the stream. */
    void reset (int numChannels, int capacityInFrames);

    /** Clears the stream without reallocating storage. */
    void clear();

    /** Writes one block, dropping incoming audio if the reader falls too far behind. */
    void write (const float* const* source, int numChannels, int numFrames) noexcept;

    /** Reads one block, converting sourceFrameRate to targetFrameRate. */
    void read (float* const* destination,
               int numChannels,
               int numFrames,
               double sourceFrameRate,
               double targetFrameRate) noexcept;

    int getNumChannels() const noexcept { return channels; }
    int getCapacity() const noexcept { return capacity; }
    int getNumReady() const noexcept;
    std::uint64_t getUnderrunCount() const noexcept { return underruns.load (std::memory_order_relaxed); }
    std::uint64_t getOverrunCount() const noexcept { return overruns.load (std::memory_order_relaxed); }

private:
    juce::AudioBuffer<float> buffer;
    std::atomic<std::int64_t> writePosition { 0 };
    std::atomic<std::int64_t> publishedReadPosition { 0 };
    std::atomic<std::uint64_t> underruns { 0 };
    std::atomic<std::uint64_t> overruns { 0 };
    double readPosition = 0.0;
    int channels = 0;
    int capacity = 0;
    int targetLatency = 0;
    bool primed = false;

    float getSample (int channel, std::int64_t frame) const noexcept;

    JUCE_DECLARE_NON_COPYABLE (ResamplingFifo)
};

} // namespace element
