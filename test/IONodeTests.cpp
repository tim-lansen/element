// SPDX-FileCopyrightText: Copyright (C) Kushview, LLC.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <boost/test/unit_test.hpp>
#include <element/context.hpp>
#include "engine/graphnode.hpp"
#include "engine/rootgraph.hpp"
#include "engine/ionode.hpp"
#include "testutil.hpp"

using namespace element;

BOOST_AUTO_TEST_SUITE (IONodeTests)

BOOST_AUTO_TEST_CASE (Basics)
{
}

BOOST_AUTO_TEST_CASE (RoutesIndependentDeviceChannelRanges)
{
    GraphNode graph (*element::test::context());
    graph.setNumPorts (PortType::Audio, 4, true, false);
    graph.setNumPorts (PortType::Audio, 4, false, false);

    auto* firstInput = new IONode (IONode::audioInputNode);
    graph.addNode (firstInput);
    firstInput->configureAudioDevice ("first-input", "First Input", 0, 2);

    auto* secondInput = new IONode (IONode::audioInputNode);
    graph.addNode (secondInput);
    secondInput->configureAudioDevice ("second-input", "Second Input", 2, 2);

    auto* firstOutput = new IONode (IONode::audioOutputNode);
    graph.addNode (firstOutput);
    firstOutput->configureAudioDevice ("first-output", "First Output", 0, 2);

    auto* secondOutput = new IONode (IONode::audioOutputNode);
    graph.addNode (secondOutput);
    secondOutput->configureAudioDevice ("second-output", "Second Output", 2, 2);

    BOOST_CHECK_EQUAL (firstInput->getNumAudioOutputs(), 2);
    BOOST_CHECK_EQUAL (secondInput->getNumAudioOutputs(), 2);
    BOOST_CHECK_EQUAL (firstOutput->getNumAudioInputs(), 2);
    BOOST_CHECK_EQUAL (secondOutput->getNumAudioInputs(), 2);
    BOOST_CHECK_EQUAL (secondInput->getName(), "Second Input");

    for (int channel = 0; channel < 2; ++channel) {
        BOOST_REQUIRE (graph.addConnection (secondInput->nodeId,
                                            secondInput->getPortForChannel (PortType::Audio, channel, false),
                                            firstOutput->nodeId,
                                            firstOutput->getPortForChannel (PortType::Audio, channel, true)));
        BOOST_REQUIRE (graph.addConnection (firstInput->nodeId,
                                            firstInput->getPortForChannel (PortType::Audio, channel, false),
                                            secondOutput->nodeId,
                                            secondOutput->getPortForChannel (PortType::Audio, channel, true)));
    }

    graph.prepareToRender (48000.0, 16);
    graph.rebuild();

    AudioSampleBuffer audio (4, 16);
    audio.clear();
    for (int frame = 0; frame < 16; ++frame)
        for (int channel = 0; channel < 4; ++channel)
            audio.setSample (channel, frame, static_cast<float> (10 * (channel + 1)));

    MidiBuffer midi;
    RenderContext context (audio, audio, midi, 16);
    graph.render (context);

    BOOST_CHECK_EQUAL (audio.getSample (0, 0), 30.0f);
    BOOST_CHECK_EQUAL (audio.getSample (1, 0), 40.0f);
    BOOST_CHECK_EQUAL (audio.getSample (2, 0), 10.0f);
    BOOST_CHECK_EQUAL (audio.getSample (3, 0), 20.0f);
    graph.clear();
}

BOOST_AUTO_TEST_CASE (UnavailableDevicesKeepPortsAndRenderSilence)
{
    RootGraph graph (*element::test::context());
    graph.setNumPorts (PortType::Audio, 0, true, false);
    graph.setNumPorts (PortType::Audio, 0, false, false);

    auto* input = new IONode (IONode::audioInputNode);
    graph.addNode (input);
    input->configureAudioDevice ("missing", "Missing Input", 12, 6);
    input->setAudioDeviceStatus (AudioDeviceStatus::missing);

    auto* output = new IONode (IONode::audioOutputNode);
    graph.addNode (output);
    output->configureAudioDevice ("disabled", "Disabled Output", 20, 4);
    output->setAudioDeviceStatus (AudioDeviceStatus::disabled);

    BOOST_CHECK_EQUAL (input->getNumAudioOutputs(), 6);
    BOOST_CHECK_EQUAL (output->getNumAudioInputs(), 4);
    BOOST_CHECK_EQUAL (graph.getNumPorts (PortType::Audio, true), 0);
    BOOST_CHECK_EQUAL (graph.getNumPorts (PortType::Audio, false), 0);

    graph.prepareToRender (48000.0, 16);
    AudioSampleBuffer audio (6, 16);
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        for (int frame = 0; frame < audio.getNumSamples(); ++frame)
            audio.setSample (channel, frame, 1.0f);
    MidiBuffer midi;
    RenderContext context (audio, audio, midi, 16);
    input->render (context);
    output->render (context);
    BOOST_CHECK (audio.getMagnitude (0, audio.getNumSamples()) == 0.0f);
    graph.clear();
}

BOOST_AUTO_TEST_SUITE_END()
