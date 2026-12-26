// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/resamplingfifo.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace element {

void ResamplingFifo::reset (int numChannels, int capacityInFrames)
{
    channels = juce::jmax (0, numChannels);
    capacity = juce::nextPowerOfTwo (juce::jmax (64, capacityInFrames));
    targetLatency = juce::jmax (2, capacity / 4);
    buffer.setSize (juce::jmax (1, channels), capacity, false, true, false);
    clear();
}

void ResamplingFifo::clear()
{
    buffer.clear();
    writePosition.store (0, std::memory_order_release);
    publishedReadPosition.store (0, std::memory_order_release);
    readPosition = 0.0;
    primed = false;
    underruns.store (0, std::memory_order_relaxed);
    overruns.store (0, std::memory_order_relaxed);
}

int ResamplingFifo::getNumReady() const noexcept
{
    const auto available = writePosition.load (std::memory_order_acquire)
                           - publishedReadPosition.load (std::memory_order_acquire);
    return static_cast<int> (juce::jlimit<std::int64_t> (0, capacity, available));
}

void ResamplingFifo::write (const float* const* source, int numChannels, int numFrames) noexcept
{
    if (channels == 0 || capacity == 0 || numFrames <= 0)
        return;

    auto write = writePosition.load (std::memory_order_relaxed);
    const auto read = publishedReadPosition.load (std::memory_order_acquire);
    const auto freeFrames = juce::jmax<std::int64_t> (0, capacity - (write - read));
    const auto framesToWrite = static_cast<int> (juce::jmin<std::int64_t> (numFrames, freeFrames));
    if (framesToWrite < numFrames)
        overruns.fetch_add (1, std::memory_order_relaxed);
    if (framesToWrite == 0)
        return;

    for (int frame = 0; frame < framesToWrite; ++frame)
    {
        const auto index = static_cast<int> ((write + frame) & (capacity - 1));
        for (int channel = 0; channel < channels; ++channel)
        {
            const auto value = channel < numChannels && source != nullptr && source[channel] != nullptr
                                   ? source[channel][frame]
                                   : 0.0f;
            buffer.setSample (channel, index, value);
        }
    }

    writePosition.store (write + framesToWrite, std::memory_order_release);
}

float ResamplingFifo::getSample (int channel, std::int64_t frame) const noexcept
{
    const auto masked = static_cast<int> (frame & (capacity - 1));
    return buffer.getSample (channel, masked);
}

void ResamplingFifo::read (float* const* destination,
                           int numChannels,
                           int numFrames,
                           double sourceFrameRate,
                           double targetFrameRate) noexcept
{
    if (destination == nullptr || numFrames <= 0)
        return;

    const auto count = juce::jmin (numChannels, channels);
    for (int channel = 0; channel < numChannels; ++channel)
        if (destination[channel] != nullptr)
            std::memset (destination[channel], 0, static_cast<size_t> (numFrames) * sizeof (float));

    if (channels == 0 || capacity == 0 || sourceFrameRate <= 0.0 || targetFrameRate <= 0.0)
        return;

    auto write = writePosition.load (std::memory_order_acquire);
    if (! primed)
    {
        readPosition = static_cast<double> (juce::jmax<std::int64_t> (
            0, write - juce::jmin<std::int64_t> (write, targetLatency)));
        primed = true;
    }

    const auto oldest = write - capacity;
    if (readPosition < static_cast<double> (oldest))
        readPosition = static_cast<double> (juce::jmax<std::int64_t> (0, write - targetLatency));

    const auto available = static_cast<double> (write) - readPosition;
    const auto nominalRatio = sourceFrameRate / targetFrameRate;
    // Writes and reads arrive as whole blocks. Target the latency that should
    // remain after this read, not the larger pre-read queue occupancy.
    const auto desiredAvailable = targetLatency + nominalRatio * numFrames;
    const auto queueError = juce::jlimit (-1.0, 1.0, (available - desiredAvailable) / targetLatency);
    const auto ratio = nominalRatio * juce::jlimit (0.98, 1.02, 1.0 + queueError * 0.01);

    int frame = 0;
    for (; frame < numFrames; ++frame)
    {
        if (readPosition < 0.0 || readPosition >= static_cast<double> (write))
            break;

        const auto first = static_cast<std::int64_t> (readPosition);
        const auto fraction = static_cast<float> (readPosition - static_cast<double> (first));
        if (first + 1 >= write && fraction > 0.0f)
            break;

        for (int channel = 0; channel < count; ++channel)
        {
            if (destination[channel] == nullptr)
                continue;

            const auto a = getSample (channel, first);
            const auto b = first + 1 < write ? getSample (channel, first + 1) : a;
            destination[channel][frame] = a + fraction * (b - a);
        }

        readPosition += ratio;
    }

    if (frame < numFrames)
    {
        underruns.fetch_add (1, std::memory_order_relaxed);
        write = writePosition.load (std::memory_order_acquire);
        readPosition = static_cast<double> (juce::jmax<std::int64_t> (0, write - targetLatency));
    }

    publishedReadPosition.store (static_cast<std::int64_t> (readPosition), std::memory_order_release);
}

} // namespace element
