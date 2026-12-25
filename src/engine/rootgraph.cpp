// Copyright 2023 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/rootgraph.hpp"
#include <element/context.hpp>

namespace element {

RootGraph::RootGraph (Context& c)
    : GraphNode (c) {}

void RootGraph::refreshPorts()
{
    GraphNode::refreshPorts();
}

void RootGraph::setPlayConfigFor (DeviceManager& devices)
{
    if (auto* const device = devices.getCurrentAudioDevice())
        setPlayConfigFor (device);
}

void RootGraph::setPlayConfigFor (AudioIODevice* device)
{
    jassert (device != nullptr);
    setRenderDetails (device->getCurrentSampleRate(),
                      device->getCurrentBufferSizeSamples());
}

void RootGraph::setPlayConfigFor (const DeviceManager::AudioDeviceSetup& setup)
{
    setRenderDetails (setup.sampleRate, setup.bufferSize);
}

std::vector<AudioDeviceEndpoint> RootGraph::getAudioDeviceEndpoints (bool input) const
{
    return context().devices().getAudioDeviceEndpoints (input);
}

std::vector<AudioDeviceEndpoint> RootGraph::getConfiguredAudioDeviceEndpoints (bool input) const
{
    return context().devices().getConfiguredAudioDeviceEndpoints (input);
}

String RootGraph::getAudioChannelName (bool input, int channel) const
{
    if (auto* device = context().devices().getCurrentAudioDevice())
    {
        const auto names = input ? device->getInputChannelNames() : device->getOutputChannelNames();
        const auto active = input ? device->getActiveInputChannels() : device->getActiveOutputChannels();
        int activeIndex = 0;
        for (int fullIndex = 0; fullIndex < names.size(); ++fullIndex)
        {
            if (! active[fullIndex])
                continue;
            if (activeIndex++ == channel)
                return names[fullIndex];
        }
    }
    return {};
}

} // namespace element
