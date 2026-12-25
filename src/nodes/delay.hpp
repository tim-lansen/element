// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "nodes/baseprocessor.hpp"

namespace element {

class DelayProcessor : public BaseProcessor
{
public:
    static constexpr float maxDelayMs = 5000.0f;

    explicit DelayProcessor (int channels = 2)
        : BaseProcessor (BusesProperties()
                             .withInput ("Main", AudioChannelSet::canonicalChannelSet (channels), true)
                             .withOutput ("Main", AudioChannelSet::canonicalChannelSet (channels), true)),
          numChannels (channels)
    {
        jassert (channels == 1 || channels == 2 || channels == 4 || channels == 6);
        addLegacyParameter (delayMs = new AudioParameterFloat (
                                juce::ParameterID ("delayMs", 1),
                                "Delay [ms]",
                                NormalisableRange<float> (0.0f, maxDelayMs, 1.0f),
                                0.0f));
    }

    ~DelayProcessor() override
    {
        delayMs = nullptr;
    }

    const String getName() const override
    {
        return "Delay " + String (numChannels) + "ch";
    }

    void fillInPluginDescription (PluginDescription& desc) const override
    {
        desc.name = getName();
        desc.fileOrIdentifier = String (EL_NODE_ID_DELAY) + "." + String (numChannels) + "ch";
        desc.descriptiveName = desc.name;
        desc.numInputChannels = numChannels;
        desc.numOutputChannels = numChannels;
        desc.hasSharedContainer = false;
        desc.isInstrument = false;
        desc.category = "Effect";
        desc.manufacturerName = EL_NODE_FORMAT_AUTHOR;
        desc.pluginFormatName = EL_NODE_FORMAT_NAME;
        desc.version = "1.0.0";
    }

    void prepareToPlay (double sampleRate, int maximumExpectedSamplesPerBlock) override
    {
        setPlayConfigDetails (numChannels, numChannels, sampleRate, maximumExpectedSamplesPerBlock);
        const int maxDelaySamples = static_cast<int> (std::ceil (sampleRate * maxDelayMs / 1000.0));
        delayBuffer.setSize (numChannels, jmax (1, maxDelaySamples + 1), false, false, true);
        reset();
    }

    void releaseResources() override {}

    void reset() override
    {
        delayBuffer.clear();
        writePosition = 0;
    }

    void processBlock (AudioBuffer<float>& buffer, MidiBuffer&) override
    {
        const int numSamples = buffer.getNumSamples();
        const int channelsToProcess = jmin (numChannels, buffer.getNumChannels());
        const int bufferSize = delayBuffer.getNumSamples();
        if (bufferSize == 0)
            return;

        const auto delaySamples = jlimit (0,
                                         bufferSize - 1,
                                         roundToInt ((float) *delayMs * getSampleRate() / 1000.0f));

        for (int i = 0; i < numSamples; ++i)
        {
            const int readPosition = (writePosition - delaySamples + bufferSize) % bufferSize;
            for (int channel = 0; channel < channelsToProcess; ++channel)
            {
                auto* const delayData = delayBuffer.getWritePointer (channel);
                auto* const data = buffer.getWritePointer (channel);
                delayData[writePosition] = data[i];
                data[i] = delayData[readPosition];
            }
            writePosition = (writePosition + 1) % bufferSize;
        }
    }

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    double getTailLengthSeconds() const override { return *delayMs / 1000.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 1; }
    void setCurrentProgram (int index) override { ignoreUnused (index); }
    const String getProgramName (int index) override
    {
        ignoreUnused (index);
        return "Parameter";
    }
    void changeProgramName (int index, const String& newName) override { ignoreUnused (index, newName); }

    void getStateInformation (juce::MemoryBlock& destData) override
    {
        ValueTree state (tags::state);
        state.setProperty ("delayMs", (float) *delayMs, nullptr);
        if (auto xml = state.createXml())
            AudioProcessor::copyXmlToBinary (*xml, destData);
    }

    void setStateInformation (const void* data, int sizeInBytes) override
    {
        if (auto xml = AudioProcessor::getXmlFromBinary (data, sizeInBytes))
        {
            const auto state = ValueTree::fromXml (*xml);
            if (state.isValid())
                *delayMs = (float) state.getProperty ("delayMs", (float) *delayMs);
        }
    }

protected:
    bool isBusesLayoutSupported (const BusesLayout& layout) const override
    {
        if (layout.inputBuses.size() != 1 || layout.outputBuses.size() != 1)
            return false;
        return layout.getMainInputChannels() == numChannels
               && layout.getMainOutputChannels() == numChannels;
    }

    bool canApplyBusCountChange (bool, bool, BusProperties&) override { return false; }

private:
    const int numChannels;
    AudioParameterFloat* delayMs = nullptr;
    AudioBuffer<float> delayBuffer;
    int writePosition = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DelayProcessor)
};

} // namespace element
