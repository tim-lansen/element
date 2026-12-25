// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "engine/resamplingfifo.hpp"
#include "virtualcable/sharedmemory.hpp"

namespace element {

/** Connects one internal virtual-cable slot to an external ASIO client. */
class VirtualCableBridge
{
public:
    VirtualCableBridge() = default;
    ~VirtualCableBridge();

    bool open (const juce::String& identifier, int channels, std::string* error = nullptr);
    void close();

    bool isOpen() const noexcept { return memory.isOpen(); }
    bool isClientConnected() const noexcept { return memory.isClientConnected(); }

    void prepareInput (float* const* destination,
                       int numChannels,
                       int numFrames,
                       double elementSampleRate) noexcept;
    void sendOutput (const float* const* source,
                     int numChannels,
                     int numFrames,
                     double elementSampleRate) noexcept;

private:
    virtualcable::SharedMemory memory;
    ResamplingFifo inputFifo, outputFifo;
    juce::AudioBuffer<float> inputScratch, outputScratch;
    bool streaming = false;
    int channels = 0;

    bool updateConnection() noexcept;
    int getHostFrames (int elementFrames, double elementSampleRate) const noexcept;
    void ensureScratchSize (int numFrames);

    JUCE_DECLARE_NON_COPYABLE (VirtualCableBridge)
};

} // namespace element
