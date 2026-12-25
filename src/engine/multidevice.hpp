// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <element/devices.hpp>
#include "engine/resamplingfifo.hpp"

namespace element {

/** Presents any number of system audio devices as one JUCE device. */
class MultiDeviceAudioIODevice final : public juce::AudioIODevice
{
public:
    MultiDeviceAudioIODevice (const std::vector<AudioDeviceConfiguration>& configurations,
                              const std::vector<juce::AudioIODeviceType*>& availableTypes);
    ~MultiDeviceAudioIODevice() override;

    juce::StringArray getOutputChannelNames() override { return outputNames; }
    juce::StringArray getInputChannelNames() override { return inputNames; }
    std::optional<juce::BigInteger> getDefaultOutputChannels() const override { return defaultOutputChannels; }
    std::optional<juce::BigInteger> getDefaultInputChannels() const override { return defaultInputChannels; }
    juce::Array<double> getAvailableSampleRates() override;
    juce::Array<int> getAvailableBufferSizes() override;
    int getDefaultBufferSize() override;
    juce::String open (const juce::BigInteger& inputChannels,
                       const juce::BigInteger& outputChannels,
                       double sampleRate,
                       int bufferSizeSamples) override;
    void close() override;
    bool isOpen() override { return opened; }
    void start (juce::AudioIODeviceCallback* callback) override;
    void stop() override;
    bool isPlaying() override { return playing; }
    juce::String getLastError() override;
    int getCurrentBufferSizeSamples() override { return currentBufferSize; }
    double getCurrentSampleRate() override { return currentSampleRate; }
    int getCurrentBitDepth() override;
    juce::BigInteger getActiveOutputChannels() const override { return activeOutputChannels; }
    juce::BigInteger getActiveInputChannels() const override { return activeInputChannels; }
    std::vector<AudioDeviceEndpoint> getAudioDeviceEndpoints (bool input) const;
    int getOutputLatencyInSamples() override;
    int getInputLatencyInSamples() override;
    juce::AudioWorkgroup getWorkgroup() const override;
    bool hasControlPanel() const override;
    bool showControlPanel() override;
    int getXRunCount() const noexcept override;

private:
    struct Slot;
    class SlotCallback;
    struct Route
    {
        Slot* slot = nullptr;
        int localChannel = 0;
    };

    std::vector<std::unique_ptr<Slot>> slots;
    std::vector<Route> inputRoutes, outputRoutes;
    juce::StringArray inputNames, outputNames;
    juce::BigInteger defaultInputChannels, defaultOutputChannels;
    juce::BigInteger activeInputChannels, activeOutputChannels;
    juce::Array<double> sampleRates;
    juce::Array<int> bufferSizes;
    Slot* master = nullptr;
    std::atomic<juce::AudioIODeviceCallback*> client { nullptr };
    std::vector<const float*> inputPointers;
    std::vector<float*> outputPointers;
    juce::String lastError;
    mutable juce::CriticalSection errorLock;
    double currentSampleRate = 48000.0;
    int currentBufferSize = 512;
    bool opened = false;
    bool playing = false;

    void processMaster (Slot& slot,
                        const float* const* inputs,
                        float* const* outputs,
                        int numSamples,
                        const juce::AudioIODeviceCallbackContext& context) noexcept;
    void processSecondary (Slot& slot,
                           const float* const* inputs,
                           int numInputs,
                           float* const* outputs,
                           int numOutputs,
                           int numSamples) noexcept;
    void reportError (const juce::String& error);
    void rebuildRoutes();
    static juce::BigInteger extractChannels (const juce::BigInteger& source, int offset, int count);
    static int compactChannelIndex (const juce::BigInteger& channels, int fullIndex);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MultiDeviceAudioIODevice)
};

/** Device type that creates the aggregate managed by DeviceManager. */
class MultiDeviceAudioIODeviceType final : public juce::AudioIODeviceType
{
public:
    MultiDeviceAudioIODeviceType (DeviceManager& manager,
                                  juce::OwnedArray<juce::AudioIODeviceType>& availableTypes);

    void scanForDevices() override;
    juce::StringArray getDeviceNames (bool wantInputNames = false) const override;
    int getDefaultDeviceIndex (bool forInput) const override;
    int getIndexOfDevice (juce::AudioIODevice* device, bool asInput) const override;
    bool hasSeparateInputsAndOutputs() const override { return true; }
    juce::AudioIODevice* createDevice (const juce::String& outputDeviceName,
                                       const juce::String& inputDeviceName) override;

private:
    DeviceManager& manager;
    std::vector<juce::AudioIODeviceType*> types;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MultiDeviceAudioIODeviceType)
};

} // namespace element
