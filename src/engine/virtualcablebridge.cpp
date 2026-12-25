// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/virtualcablebridge.hpp"

#include <algorithm>
#include <cmath>

namespace element {

VirtualCableBridge::~VirtualCableBridge()
{
    close();
}

bool VirtualCableBridge::open (const juce::String& identifier, int numChannels, std::string* error)
{
    close();
    channels = juce::jlimit (1, 256, numChannels);
    if (! memory.open (identifier.toStdString(), static_cast<std::uint32_t> (channels), true, error)
        || ! memory.connectElement (error))
    {
        close();
        return false;
    }

    inputFifo.reset (channels, virtualcable::ringCapacity);
    outputFifo.reset (channels, virtualcable::ringCapacity);
    ensureScratchSize (4096);
    return true;
}

void VirtualCableBridge::close()
{
    memory.close();
    streaming = false;
}

bool VirtualCableBridge::updateConnection() noexcept
{
    const auto connected = memory.isClientConnected();
    if (connected != streaming)
    {
        inputFifo.clear();
        outputFifo.clear();
        streaming = connected;
    }
    return connected;
}

int VirtualCableBridge::getHostFrames (int elementFrames, double elementSampleRate) const noexcept
{
    if (! memory.isOpen() || elementSampleRate <= 0.0)
        return 0;
    const auto hostRate = static_cast<double> (memory.data()->sampleRate.load (std::memory_order_acquire));
    if (hostRate <= 0.0)
        return 0;
    return juce::jlimit (1,
                         static_cast<int> (virtualcable::ringCapacity),
                         static_cast<int> (std::ceil (elementFrames * hostRate / elementSampleRate)) + 2);
}

void VirtualCableBridge::ensureScratchSize (int numFrames)
{
    if (inputScratch.getNumSamples() < numFrames || inputScratch.getNumChannels() != channels)
    {
        inputScratch.setSize (channels, numFrames, false, true, false);
        outputScratch.setSize (channels, numFrames, false, true, false);
    }
}

void VirtualCableBridge::prepareInput (float* const* destination,
                                       int numChannels,
                                       int numFrames,
                                       double elementSampleRate) noexcept
{
    if (destination == nullptr || numFrames <= 0)
        return;

    const auto hadExternalClient = streaming;
    const auto connected = updateConnection();
    if (! connected && ! hadExternalClient)
        return; // Preserve the previous block used by the internal loopback.

    for (int channel = 0; channel < numChannels; ++channel)
        if (destination[channel] != nullptr)
            std::fill_n (destination[channel], numFrames, 0.0f);
    if (! connected)
        return;
    const auto hostFrames = getHostFrames (numFrames, elementSampleRate);
    if (hostFrames <= 0)
        return;
    ensureScratchSize (hostFrames);

    auto* header = memory.data();
    const auto hostRate = static_cast<double> (header->sampleRate.load (std::memory_order_acquire));
    virtualcable::readRing (*header,
                            header->hostToElement,
                            virtualcable::hostToElementData (header),
                            inputScratch.getArrayOfWritePointers(),
                            channels,
                            hostFrames);
    inputFifo.write (inputScratch.getArrayOfReadPointers(), channels, hostFrames);
    inputFifo.read (destination, numChannels, numFrames, hostRate, elementSampleRate);
}

void VirtualCableBridge::sendOutput (const float* const* source,
                                     int numChannels,
                                     int numFrames,
                                     double elementSampleRate) noexcept
{
    if (! updateConnection() || source == nullptr || numFrames <= 0)
        return;
    const auto hostFrames = getHostFrames (numFrames, elementSampleRate);
    if (hostFrames <= 0)
        return;
    ensureScratchSize (hostFrames);

    auto* header = memory.data();
    const auto hostRate = static_cast<double> (header->sampleRate.load (std::memory_order_acquire));
    outputFifo.write (source, numChannels, numFrames);
    outputFifo.read (outputScratch.getArrayOfWritePointers(),
                     channels,
                     hostFrames,
                     elementSampleRate,
                     hostRate);
    virtualcable::writeRing (*header,
                             header->elementToHost,
                             virtualcable::elementToHostData (header),
                             outputScratch.getArrayOfReadPointers(),
                             channels,
                             hostFrames);
}

} // namespace element
