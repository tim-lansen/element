// SPDX-FileCopyrightText: Copyright (C) Kushview, LLC.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <boost/test/unit_test.hpp>

#include <element/context.hpp>

#include "engine/rootgraph.hpp"
#include "engine/graphmanager.hpp"
#include "utils.hpp"

using namespace element;

struct DummyAudioDeviceSetup : DeviceManager::AudioDeviceSetup {
    explicit DummyAudioDeviceSetup (int numIns = 4, int numOuts = 4)
    {
        inputDeviceName = outputDeviceName = "Dummy";
        inputChannels.setRange (0, numIns, true);
        outputChannels.setRange (0, numOuts, true);
        sampleRate = 44100.0;
        bufferSize = 1024;
    }
};

BOOST_AUTO_TEST_SUITE (RootGraphTests)

BOOST_AUTO_TEST_CASE (Layout)
{
    Context context (RunMode::Standalone);
    {
        RootGraph root (context);
        DummyAudioDeviceSetup setup;
        root.setPlayConfigFor (setup);
        BOOST_REQUIRE (root.getSampleRate() == setup.sampleRate);
        BOOST_REQUIRE (root.getBlockSize() == setup.bufferSize);
        root.clear();
    }
}

class TestRootGraph : public RootGraph {
public:
    explicit TestRootGraph (Context& context) : RootGraph (context) {}

    std::vector<AudioDeviceEndpoint> getAudioDeviceEndpoints (bool input) const override
    {
        return input ? inputs : outputs;
    }

    std::vector<AudioDeviceEndpoint> getConfiguredAudioDeviceEndpoints (bool input) const override
    {
        const auto& configured = input ? configuredInputs : configuredOutputs;
        return configured.empty() ? getAudioDeviceEndpoints (input) : configured;
    }

    std::vector<AudioDeviceEndpoint> inputs {
        { "input-a", "Windows Audio (Exclusive Mode) / VBMatrix Out 1 (VB-Audio Matrix VAIO)", 0, 2 },
        { "input-b", "Input B", 2, 2 }
    };
    std::vector<AudioDeviceEndpoint> outputs {
        { "output-a", "ASIO / Speakers (2- Realtek Audio)", 0, 2 },
        { "output-b", "Output B", 2, 2 }
    };
    std::vector<AudioDeviceEndpoint> configuredInputs, configuredOutputs;
};

BOOST_AUTO_TEST_CASE (CreatesDeviceNodes)
{
    Context context (RunMode::Standalone);
    auto* root = new TestRootGraph (context);
    ProcessorPtr rootOwner (root);
    root->setNumPorts (PortType::Audio, 4, true, false);
    root->setNumPorts (PortType::Audio, 4, false, false);
    RootGraphManager manager (*root, context.plugins());

    auto model = Node::createDefaultGraph ("Test");
    manager.setNodeModel (model);

    ProcessorPtr firstInput, firstOutput, secondInput, secondOutput;
    int numInputs = 0, numOutputs = 0;
    for (int i = 0; i < root->getNumNodes(); ++i) {
        auto node = root->getNode (i);
        if (auto* io = dynamic_cast<IONode*> (node)) {
            if (io->getType() == IONode::audioInputNode) {
                ++numInputs;
                if (io->getAudioDeviceIdentifier() == "input-a")
                    firstInput = node;
                if (io->getAudioDeviceIdentifier() == "input-b")
                    secondInput = node;
            } else if (io->getType() == IONode::audioOutputNode) {
                ++numOutputs;
                if (io->getAudioDeviceIdentifier() == "output-a")
                    firstOutput = node;
                if (io->getAudioDeviceIdentifier() == "output-b")
                    secondOutput = node;
            }
        }
    }

    BOOST_CHECK_EQUAL (numInputs, 2);
    BOOST_CHECK_EQUAL (numOutputs, 2);
    BOOST_REQUIRE (firstInput != nullptr);
    BOOST_REQUIRE (firstOutput != nullptr);
    BOOST_REQUIRE (secondInput != nullptr);
    BOOST_REQUIRE (secondOutput != nullptr);
    BOOST_CHECK_EQUAL (firstInput->getName(), "VBMatrix Out 1");
    BOOST_CHECK_EQUAL (firstOutput->getName(), "Speakers");
    BOOST_CHECK_EQUAL (secondInput->getNumAudioOutputs(), 2);
    BOOST_CHECK_EQUAL (secondOutput->getNumAudioInputs(), 2);
    BOOST_CHECK_EQUAL (root->getNumConnections(), 0);

    const auto savedInput = manager.getNodeModelForId (secondInput->nodeId);
    BOOST_CHECK_EQUAL (savedInput.getProperty ("audioDevice").toString(), "input-b");
    BOOST_CHECK_EQUAL (static_cast<int> (savedInput.getProperty ("audioDeviceOffset")), 2);
    BOOST_CHECK_EQUAL (static_cast<int> (savedInput.getProperty ("audioDeviceChannels")), 2);
    BOOST_CHECK (static_cast<bool> (savedInput.getProperty ("audioDeviceAutoLayout", false)));
}

BOOST_AUTO_TEST_CASE (KeepsDevicePortsWhileAggregateChannelCountCatchesUp)
{
    Context context (RunMode::Standalone);
    auto* root = new TestRootGraph (context);
    ProcessorPtr rootOwner (root);
    root->outputs.clear();
    root->setNumPorts (PortType::Audio, 4, true, false);
    root->setNumPorts (PortType::Audio, 0, false, false);

    RootGraphManager manager (*root, context.plugins());
    manager.setNodeModel (Node::createDefaultGraph ("Test"));

    // A newly opened endpoint can be synchronized before AudioEngine updates
    // the root graph's aggregate channel count from four to six.
    root->inputs.push_back ({ "input-c", "Input C", 4, 2 });
    manager.setNodeModel (manager.getGraphModel());

    ProcessorPtr thirdInput;
    for (int i = 0; i < root->getNumNodes(); ++i)
    {
        auto node = root->getNode (i);
        if (auto* io = dynamic_cast<IONode*> (node))
            if (io->getAudioDeviceIdentifier() == "input-c")
                thirdInput = node;
    }

    BOOST_REQUIRE (thirdInput != nullptr);
    BOOST_CHECK_EQUAL (thirdInput->getNumAudioOutputs(), 2);
    BOOST_CHECK_EQUAL (root->getNumPorts (PortType::Audio, true), 4);

    root->setNumPorts (PortType::Audio, 6, true, false);
    BOOST_CHECK_EQUAL (thirdInput->getNumAudioOutputs(), 2);
    BOOST_CHECK_EQUAL (root->getNumPorts (PortType::Audio, true), 6);
}

BOOST_AUTO_TEST_CASE (KeepsMissingAndDisabledDeviceNodesWithoutActiveChannels)
{
    Context context (RunMode::Standalone);
    auto* root = new TestRootGraph (context);
    ProcessorPtr rootOwner (root);
    root->inputs.clear();
    root->outputs.clear();
    root->configuredInputs = {
        { "missing-input", "Windows Audio / Missing Microphone", 0, 6, AudioDeviceStatus::missing },
        { "disabled-input", "Disabled Input", 6, 4, AudioDeviceStatus::disabled }
    };
    root->configuredOutputs = {
        { "missing-output", "ASIO / Missing Speakers", 0, 8, AudioDeviceStatus::missing }
    };
    root->setNumPorts (PortType::Audio, 0, true, false);
    root->setNumPorts (PortType::Audio, 0, false, false);

    RootGraphManager manager (*root, context.plugins());
    manager.setNodeModel (Node::createDefaultGraph ("Test"));

    ProcessorPtr missingInput, disabledInput, missingOutput;
    for (int i = 0; i < root->getNumNodes(); ++i)
    {
        auto node = root->getNode (i);
        if (auto* io = dynamic_cast<IONode*> (node))
        {
            if (io->getAudioDeviceIdentifier() == "missing-input")
                missingInput = node;
            else if (io->getAudioDeviceIdentifier() == "disabled-input")
                disabledInput = node;
            else if (io->getAudioDeviceIdentifier() == "missing-output")
                missingOutput = node;
        }
    }

    BOOST_REQUIRE (missingInput != nullptr);
    BOOST_REQUIRE (disabledInput != nullptr);
    BOOST_REQUIRE (missingOutput != nullptr);
    BOOST_CHECK_EQUAL (missingInput->getNumAudioOutputs(), 6);
    BOOST_CHECK_EQUAL (disabledInput->getNumAudioOutputs(), 4);
    BOOST_CHECK_EQUAL (missingOutput->getNumAudioInputs(), 8);
    BOOST_CHECK_EQUAL (root->getNumPorts (PortType::Audio, true), 0);
    BOOST_CHECK_EQUAL (root->getNumPorts (PortType::Audio, false), 0);

    const auto missingModel = manager.getNodeModelForId (missingInput->nodeId);
    BOOST_CHECK_EQUAL (static_cast<int> (missingModel.getProperty ("audioDeviceStatus")),
                       static_cast<int> (AudioDeviceStatus::missing));
    const auto disabledModel = manager.getNodeModelForId (disabledInput->nodeId);
    BOOST_CHECK_EQUAL (static_cast<int> (disabledModel.getProperty ("audioDeviceStatus")),
                       static_cast<int> (AudioDeviceStatus::disabled));

    auto* inputNode = dynamic_cast<IONode*> (missingInput.get());
    auto* outputNode = dynamic_cast<IONode*> (missingOutput.get());
    BOOST_REQUIRE (manager.addConnection (missingInput->nodeId,
                                          inputNode->getPortForChannel (PortType::Audio, 0, false),
                                          missingOutput->nodeId,
                                          outputNode->getPortForChannel (PortType::Audio, 0, true)));
    manager.setNodeModel (manager.getGraphModel());
    BOOST_CHECK_EQUAL (manager.getNumConnections(), 1);

    root->configuredInputs.erase (root->configuredInputs.begin());
    manager.setNodeModel (manager.getGraphModel());
    BOOST_CHECK (manager.getNodeForId (missingInput->nodeId) == nullptr);
    BOOST_CHECK (manager.getNodeForId (disabledInput->nodeId) != nullptr);
    BOOST_CHECK_EQUAL (manager.getNumConnections(), 0);
}

BOOST_AUTO_TEST_SUITE_END()
