// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <boost/test/unit_test.hpp>
#include "nodes/delay.hpp"

using namespace element;
using namespace juce;

BOOST_AUTO_TEST_SUITE (DelayProcessorTests)

namespace {

void setDelayMs (DelayProcessor& processor, float delayMs)
{
    auto* const parameter = processor.getParameters()[0];
    BOOST_REQUIRE (parameter != nullptr);
    parameter->setValueNotifyingHost (delayMs / DelayProcessor::maxDelayMs);
}

float getDelayMs (const DelayProcessor& processor)
{
    return processor.getParameters()[0]->getValue() * DelayProcessor::maxDelayMs;
}

void verifyDelay (DelayProcessor& processor, int delaySamples)
{
    constexpr int blockSize = 64;
    constexpr int numBlocks = 32;
    const int channels = processor.getTotalNumInputChannels();
    AudioBuffer<float> buffer (channels, blockSize);
    MidiBuffer midi;

    for (int block = 0; block < numBlocks; ++block)
    {
        const int firstSample = block * blockSize;
        for (int channel = 0; channel < channels; ++channel)
            for (int i = 0; i < blockSize; ++i)
                buffer.setSample (channel, i, static_cast<float> (1000 * channel + firstSample + i));

        processor.processBlock (buffer, midi);

        for (int channel = 0; channel < channels; ++channel)
        {
            for (int i = 0; i < blockSize; ++i)
            {
                const int globalSample = firstSample + i;
                const float expected = globalSample >= delaySamples
                                           ? static_cast<float> (1000 * channel + globalSample - delaySamples)
                                           : 0.0f;
                BOOST_REQUIRE_EQUAL (buffer.getSample (channel, i), expected);
            }
        }
    }
}

} // namespace

BOOST_AUTO_TEST_CASE (ChannelConfigurationsAndZeroDelay)
{
    for (const int channels : { 1, 2, 4, 6 })
    {
        DelayProcessor processor (channels);
        PluginDescription desc;
        processor.fillInPluginDescription (desc);

        BOOST_CHECK_EQUAL (processor.getName(), "Delay " + String (channels) + "ch");
        BOOST_CHECK_EQUAL (desc.fileOrIdentifier,
                           String (EL_NODE_ID_DELAY) + "." + String (channels) + "ch");
        BOOST_CHECK_EQUAL (desc.numInputChannels, channels);
        BOOST_CHECK_EQUAL (desc.numOutputChannels, channels);
        BOOST_CHECK_EQUAL (processor.getTotalNumInputChannels(), channels);
        BOOST_CHECK_EQUAL (processor.getTotalNumOutputChannels(), channels);

        processor.prepareToPlay (48000.0, 64);
        verifyDelay (processor, 0);
    }
}

BOOST_AUTO_TEST_CASE (TenMillisecondsAcrossBlocks)
{
    for (const int channels : { 1, 2, 4, 6 })
    {
        DelayProcessor processor (channels);
        processor.prepareToPlay (48000.0, 64);
        setDelayMs (processor, 10.0f);
        verifyDelay (processor, 480);
    }
}

BOOST_AUTO_TEST_CASE (EditorAcceptsTypedDelay)
{
    DelayProcessor processor (2);
    auto editor = std::unique_ptr<AudioProcessorEditor> (processor.createEditor());
    BOOST_REQUIRE (editor != nullptr);

    Slider* slider = nullptr;
    for (auto* const child : editor->getChildren())
        if ((slider = dynamic_cast<Slider*> (child)) != nullptr)
            break;

    BOOST_REQUIRE (slider != nullptr);
    BOOST_CHECK_EQUAL (slider->getValueFromText ("1234 ms"), 1234.0);
    BOOST_CHECK_EQUAL (slider->getTextFromValue (1234.0), "1234 ms");

    slider->setValue (slider->getValueFromText ("1234 ms"), sendNotificationSync);
    BOOST_CHECK_EQUAL (getDelayMs (processor), 1234.0f);
}

BOOST_AUTO_TEST_CASE (MaximumDelayAndState)
{
    DelayProcessor processor (2);
    setDelayMs (processor, 1250.0f);
    BOOST_CHECK_EQUAL (getDelayMs (processor), 1250.0f);
    BOOST_CHECK_EQUAL (processor.getTailLengthSeconds(), 1.25);

    MemoryBlock state;
    processor.getStateInformation (state);

    DelayProcessor restored (2);
    BOOST_CHECK_EQUAL (getDelayMs (restored), 0.0f);
    restored.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    BOOST_CHECK_EQUAL (getDelayMs (restored), 1250.0f);

    setDelayMs (restored, DelayProcessor::maxDelayMs);
    BOOST_CHECK_EQUAL (getDelayMs (restored), DelayProcessor::maxDelayMs);
    BOOST_CHECK_EQUAL (restored.getTailLengthSeconds(), 5.0);
}

BOOST_AUTO_TEST_SUITE_END()
