// SPDX-FileCopyrightText: Copyright (C) Kushview, LLC.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <boost/test/unit_test.hpp>
#include "engine/multidevice.hpp"

using namespace element;
using namespace juce;

namespace {

class MockDevice final : public AudioIODevice {
public:
    MockDevice (String name, String type)
        : AudioIODevice (name, type) {}

    bool failOnOpen = false;

    StringArray getOutputChannelNames() override { return { "Out L", "Out R" }; }
    StringArray getInputChannelNames() override { return { "In L", "In R" }; }
    Array<double> getAvailableSampleRates() override { return { 44100.0, 48000.0 }; }
    Array<int> getAvailableBufferSizes() override { return { 64, 128, 256 }; }
    int getDefaultBufferSize() override { return 128; }

    String open (const BigInteger& inputs, const BigInteger& outputs, double rate, int size) override
    {
        if (failOnOpen)
            return "Device unavailable";
        activeInputs = inputs;
        activeOutputs = outputs;
        sampleRate = rate;
        bufferSize = size;
        opened = true;
        return {};
    }

    void close() override
    {
        stop();
        opened = false;
    }
    bool isOpen() override { return opened; }
    void start (AudioIODeviceCallback* newCallback) override
    {
        callback = newCallback;
        playing = true;
        callback->audioDeviceAboutToStart (this);
    }
    void stop() override
    {
        if (playing && callback != nullptr)
            callback->audioDeviceStopped();
        playing = false;
        callback = nullptr;
    }
    bool isPlaying() override { return playing; }
    String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return bufferSize; }
    double getCurrentSampleRate() override { return sampleRate; }
    int getCurrentBitDepth() override { return 32; }
    BigInteger getActiveOutputChannels() const override { return activeOutputs; }
    BigInteger getActiveInputChannels() const override { return activeInputs; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }

    void process (const float* const* inputs, float* const* outputs, int frames)
    {
        AudioIODeviceCallbackContext context;
        callback->audioDeviceIOCallbackWithContext (inputs, 2, outputs, 2, frames, context);
    }

private:
    AudioIODeviceCallback* callback = nullptr;
    BigInteger activeInputs, activeOutputs;
    double sampleRate = 48000.0;
    int bufferSize = 128;
    bool opened = false;
    bool playing = false;
};

class MockType final : public AudioIODeviceType {
public:
    explicit MockType (const String& name, bool separateDirections = true)
        : AudioIODeviceType (name), separateInputsAndOutputs (separateDirections) {}
    void scanForDevices() override {}
    StringArray getDeviceNames (bool inputs) const override { return { inputs ? "Input Device" : "Output Device" }; }
    int getDefaultDeviceIndex (bool) const override { return 0; }
    int getIndexOfDevice (AudioIODevice*, bool) const override { return 0; }
    bool hasSeparateInputsAndOutputs() const override { return separateInputsAndOutputs; }
    AudioIODevice* createDevice (const String& output, const String& input) override
    {
        auto* device = new MockDevice (output + " / " + input, getTypeName());
        created.push_back (device);
        return device;
    }

    std::vector<MockDevice*> created;

private:
    bool separateInputsAndOutputs = true;
};

class CaptureCallback final : public AudioIODeviceCallback {
public:
    void audioDeviceIOCallbackWithContext (const float* const* inputs,
                                           int numInputs,
                                           float* const* outputs,
                                           int numOutputs,
                                           int frames,
                                           const AudioIODeviceCallbackContext&) override
    {
        capturedInputs.assign (numInputs, std::vector<float> (frames, 0.0f));
        for (int channel = 0; channel < numInputs; ++channel)
            for (int frame = 0; frame < frames; ++frame)
                capturedInputs[channel][frame] = inputs[channel][frame];
        for (int channel = 0; channel < numOutputs; ++channel)
            for (int frame = 0; frame < frames; ++frame)
                outputs[channel][frame] = static_cast<float> (100 + channel);
    }
    void audioDeviceAboutToStart (AudioIODevice*) override {}
    void audioDeviceStopped() override {}

    std::vector<std::vector<float>> capturedInputs;
};

AudioDeviceConfiguration physical (const String& type)
{
    AudioDeviceConfiguration configuration;
    configuration.identifier = type;
    configuration.typeName = type;
    configuration.inputDeviceName = "Input Device";
    configuration.outputDeviceName = "Output Device";
    return configuration;
}

class TestDeviceManager final : public DeviceManager {
public:
    void createAudioDeviceTypes (OwnedArray<AudioIODeviceType>& list) override
    {
        list.add (new MockType ("ASIO"));
        list.add (new MockType ("Windows Audio"));
        list.add (new MultiDeviceAudioIODeviceType (*this, list));
    }
};

} // namespace

BOOST_AUTO_TEST_SUITE (MultiDeviceTests)

BOOST_AUTO_TEST_CASE (MixesDriversAndRoutesWasapiCable)
{
    OwnedArray<AudioIODeviceType> types;
    types.add (new MockType ("ASIO"));
    types.add (new MockType ("Windows Audio"));

    auto cable = physical (DeviceManager::virtualCableTypeName);
    cable.identifier = "cable";
    cable.inputDeviceName = cable.outputDeviceName = "Test Cable";
    cable.virtualChannels = 2;

    MultiDeviceAudioIODevice device ({ physical ("ASIO"), physical ("Windows Audio"), cable },
                                     { types[0], types[1] });
    BOOST_REQUIRE_EQUAL (device.getInputChannelNames().size(), 6);
    BOOST_REQUIRE_EQUAL (device.getOutputChannelNames().size(), 6);
    BOOST_CHECK (device.getInputChannelNames()[0].startsWith ("ASIO"));
    BOOST_CHECK (device.getInputChannelNames()[2].startsWith ("Windows Audio"));
    BOOST_CHECK (device.getInputChannelNames()[4].startsWith ("Test Cable"));

    const auto error = device.open (*device.getDefaultInputChannels(),
                                    *device.getDefaultOutputChannels(),
                                    48000.0,
                                    128);
    BOOST_REQUIRE (error.isEmpty());

    CaptureCallback capture;
    device.start (&capture);

    constexpr int frames = 16;
    float masterLeft[frames] = { 10.0f };
    float masterRight[frames] = { 11.0f };
    float secondaryLeft[frames] = { 20.0f };
    float secondaryRight[frames] = { 21.0f };
    float masterOutputs[2][frames] = {};
    float secondaryOutputs[2][frames] = {};
    const float* secondaryInputs[] = { secondaryLeft, secondaryRight };
    float* secondaryOutputPointers[] = { secondaryOutputs[0], secondaryOutputs[1] };

    auto* master = static_cast<MockType*> (types[0])->created.front();
    auto* secondary = static_cast<MockType*> (types[1])->created[0];
    auto* cableDevice = static_cast<MockType*> (types[1])->created[1];
    secondary->process (secondaryInputs, secondaryOutputPointers, frames);

    const float* masterInputs[] = { masterLeft, masterRight };
    float* masterOutputPointers[] = { masterOutputs[0], masterOutputs[1] };
    master->process (masterInputs, masterOutputPointers, frames);

    BOOST_REQUIRE_EQUAL (capture.capturedInputs.size(), 6);
    BOOST_CHECK_EQUAL (capture.capturedInputs[0][0], 10.0f);
    BOOST_CHECK_EQUAL (capture.capturedInputs[1][0], 11.0f);
    BOOST_CHECK_EQUAL (capture.capturedInputs[2][0], 20.0f);
    BOOST_CHECK_EQUAL (capture.capturedInputs[3][0], 21.0f);
    BOOST_CHECK_EQUAL (capture.capturedInputs[4][0], 0.0f);
    BOOST_CHECK_EQUAL (capture.capturedInputs[5][0], 0.0f);

    float cableLeft[frames] = { 30.0f };
    float cableRight[frames] = { 31.0f };
    float cableOutputs[2][frames] = {};
    const float* cableInputs[] = { cableLeft, cableRight };
    float* cableOutputPointers[] = { cableOutputs[0], cableOutputs[1] };
    cableDevice->process (cableInputs, cableOutputPointers, frames);
    BOOST_CHECK_EQUAL (cableOutputs[0][0], 104.0f);
    BOOST_CHECK_EQUAL (cableOutputs[1][0], 105.0f);

    secondary->process (secondaryInputs, secondaryOutputPointers, frames);
    BOOST_CHECK_EQUAL (secondaryOutputs[0][0], 102.0f);
    BOOST_CHECK_EQUAL (secondaryOutputs[1][0], 103.0f);

    master->process (masterInputs, masterOutputPointers, frames);
    BOOST_CHECK_EQUAL (capture.capturedInputs[4][0], 30.0f);
    BOOST_CHECK_EQUAL (capture.capturedInputs[5][0], 31.0f);
    device.stop();
}

BOOST_AUTO_TEST_CASE (RoutesAsioCableWithInternalLoopback)
{
    OwnedArray<AudioIODeviceType> types;
    types.add (new MockType ("ASIO"));
    types.add (new MockType ("Windows Audio"));

    auto cable = physical (DeviceManager::virtualCableTypeName);
    cable.identifier = "asio-loopback-" + Uuid().toString();
    cable.inputDeviceName = cable.outputDeviceName = "ASIO Loopback";
    cable.virtualChannels = 2;
    cable.virtualCableBackend = VirtualCableBackend::asio;

    MultiDeviceAudioIODevice device ({ physical ("ASIO"), cable }, { types[0], types[1] });
    BOOST_REQUIRE_EQUAL (device.getInputChannelNames().size(), 4);
    BOOST_REQUIRE_EQUAL (device.getOutputChannelNames().size(), 4);
    BOOST_REQUIRE (device.open (*device.getDefaultInputChannels(),
                                *device.getDefaultOutputChannels(),
                                48000.0,
                                128)
                       .isEmpty());

    CaptureCallback capture;
    device.start (&capture);

    constexpr int frames = 16;
    float masterLeft[frames] = {};
    float masterRight[frames] = {};
    float masterOutputs[2][frames] = {};
    const float* masterInputs[] = { masterLeft, masterRight };
    float* masterOutputPointers[] = { masterOutputs[0], masterOutputs[1] };
    auto* master = static_cast<MockType*> (types[0])->created.front();

    master->process (masterInputs, masterOutputPointers, frames);
    BOOST_REQUIRE_EQUAL (capture.capturedInputs.size(), 4);
    BOOST_CHECK_EQUAL (capture.capturedInputs[2][0], 0.0f);
    BOOST_CHECK_EQUAL (capture.capturedInputs[3][0], 0.0f);

    master->process (masterInputs, masterOutputPointers, frames);
    BOOST_CHECK_EQUAL (capture.capturedInputs[2][0], 102.0f);
    BOOST_CHECK_EQUAL (capture.capturedInputs[3][0], 103.0f);
    device.stop();
}

BOOST_AUTO_TEST_CASE (MergesIndependentAsioEndpointsWithoutLosingGraphIdentifiers)
{
    OwnedArray<AudioIODeviceType> types;
    types.add (new MockType ("ASIO", false));
    types.add (new MockType ("Windows Audio"));

    auto input = physical ("ASIO");
    input.identifier = "asio-input";
    input.inputDeviceName = "ASIO Device";
    input.outputDeviceName.clear();
    auto output = physical ("ASIO");
    output.identifier = "asio-output";
    output.outputDeviceName = "ASIO Device";
    output.inputDeviceName.clear();
    auto wasapi = physical ("Windows Audio");
    wasapi.identifier = "wasapi";

    MultiDeviceAudioIODevice device ({ input, output, wasapi }, { types[0], types[1] });
    BOOST_REQUIRE_EQUAL (static_cast<MockType*> (types[0])->created.size(), 1);
    BOOST_REQUIRE (device.open (*device.getDefaultInputChannels(),
                                *device.getDefaultOutputChannels(),
                                48000.0,
                                128)
                       .isEmpty());

    const auto inputs = device.getAudioDeviceEndpoints (true);
    BOOST_REQUIRE_EQUAL (inputs.size(), 2);
    BOOST_CHECK_EQUAL (inputs[0].identifier, "asio-input");
    BOOST_CHECK_EQUAL (inputs[0].name, "ASIO Device");
    BOOST_CHECK_EQUAL (inputs[0].channelOffset, 0);
    BOOST_CHECK_EQUAL (inputs[0].numChannels, 2);
    BOOST_CHECK_EQUAL (inputs[1].identifier, "wasapi");
    BOOST_CHECK_EQUAL (inputs[1].channelOffset, 2);

    const auto outputs = device.getAudioDeviceEndpoints (false);
    BOOST_REQUIRE_EQUAL (outputs.size(), 2);
    BOOST_CHECK_EQUAL (outputs[0].identifier, "asio-output");
    BOOST_CHECK_EQUAL (outputs[0].name, "ASIO Device");
    BOOST_CHECK_EQUAL (outputs[0].channelOffset, 0);
    BOOST_CHECK_EQUAL (outputs[0].numChannels, 2);
    BOOST_CHECK_EQUAL (outputs[1].identifier, "wasapi");
    BOOST_CHECK_EQUAL (outputs[1].channelOffset, 2);
    device.close();

    OwnedArray<AudioIODeviceType> reversedTypes;
    reversedTypes.add (new MockType ("ASIO", false));
    reversedTypes.add (new MockType ("Windows Audio"));
    MultiDeviceAudioIODevice reversed ({ output, input, wasapi }, { reversedTypes[0], reversedTypes[1] });
    BOOST_REQUIRE_EQUAL (static_cast<MockType*> (reversedTypes[0])->created.size(), 1);
    BOOST_REQUIRE (reversed.open (*reversed.getDefaultInputChannels(),
                                 *reversed.getDefaultOutputChannels(),
                                 48000.0,
                                 128)
                       .isEmpty());
    reversed.close();
}

BOOST_AUTO_TEST_CASE (SeparatesInputSourcesAndOutputSinks)
{
    OwnedArray<AudioIODeviceType> types;
    types.add (new MockType ("ASIO"));
    types.add (new MockType ("Windows Audio"));

    auto input = physical ("ASIO");
    input.identifier = "microphone";
    input.outputDeviceName.clear();
    auto output = physical ("Windows Audio");
    output.identifier = "speakers";
    output.inputDeviceName.clear();
    auto cable = physical (DeviceManager::virtualCableTypeName);
    cable.identifier = "cable";
    cable.inputDeviceName = cable.outputDeviceName = "Test Cable";

    MultiDeviceAudioIODevice device ({ input, output, cable }, { types[0], types[1] });
    BOOST_REQUIRE (device.open (*device.getDefaultInputChannels(),
                                *device.getDefaultOutputChannels(),
                                48000.0,
                                128)
                       .isEmpty());

    const auto inputs = device.getAudioDeviceEndpoints (true);
    BOOST_REQUIRE_EQUAL (inputs.size(), 2);
    BOOST_CHECK_EQUAL (inputs[0].identifier, "microphone");
    BOOST_CHECK_EQUAL (inputs[0].name, "Input Device");
    BOOST_CHECK_EQUAL (inputs[0].channelOffset, 0);
    BOOST_CHECK_EQUAL (inputs[0].numChannels, 2);
    BOOST_CHECK_EQUAL (inputs[1].identifier, "cable");
    BOOST_CHECK_EQUAL (inputs[1].name, "Test Cable in");
    BOOST_CHECK_EQUAL (inputs[1].channelOffset, 2);
    BOOST_CHECK_EQUAL (inputs[1].numChannels, 2);

    const auto outputs = device.getAudioDeviceEndpoints (false);
    BOOST_REQUIRE_EQUAL (outputs.size(), 2);
    BOOST_CHECK_EQUAL (outputs[0].identifier, "speakers");
    BOOST_CHECK_EQUAL (outputs[0].name, "Output Device");
    BOOST_CHECK_EQUAL (outputs[0].channelOffset, 0);
    BOOST_CHECK_EQUAL (outputs[0].numChannels, 2);
    BOOST_CHECK_EQUAL (outputs[1].identifier, "cable");
    BOOST_CHECK_EQUAL (outputs[1].name, "Test Cable out");
    BOOST_CHECK_EQUAL (outputs[1].channelOffset, 2);
    BOOST_CHECK_EQUAL (outputs[1].numChannels, 2);
}

BOOST_AUTO_TEST_CASE (PersistsAndRestoresAggregateWithoutChannelTotalLimit)
{
    TestDeviceManager devices;
    auto error = devices.initialiseWithDefaultDevices (2, 2);
    BOOST_REQUIRE_MESSAGE (error.isEmpty(), error.toStdString());
    BOOST_CHECK (devices.isMultiDeviceEnabled());

    auto configurations = devices.getDeviceConfigurations();
    for (int index = 0; index < 130; ++index)
    {
        auto wideDevice = physical ("Windows Audio");
        wideDevice.identifier = "wide-device-" + String (index);
        configurations.push_back (wideDevice);
    }
    auto cable = physical (DeviceManager::virtualCableTypeName);
    cable.identifier = "wide-cable";
    cable.inputDeviceName = cable.outputDeviceName = "Wide Cable";
    cable.virtualChannels = 2;
    configurations.push_back (cable);

    error = devices.setDeviceConfigurations (configurations);
    BOOST_REQUIRE_MESSAGE (error.isEmpty(), error.toStdString());
    BOOST_REQUIRE (devices.getCurrentAudioDevice() != nullptr);
    BOOST_CHECK_EQUAL (devices.getCurrentAudioDevice()->getActiveInputChannels().countNumberOfSetBits(), 264);
    BOOST_CHECK_EQUAL (devices.getCurrentAudioDevice()->getActiveOutputChannels().countNumberOfSetBits(), 264);

    const auto state = devices.createStateXml();
    BOOST_REQUIRE (state != nullptr);
    BOOST_CHECK (state->hasTagName ("ELEMENT_DEVICES"));
    BOOST_CHECK_EQUAL (state->getStringAttribute ("deviceType"), DeviceManager::multiDeviceTypeName);
    BOOST_CHECK_EQUAL (state->getStringAttribute ("audioInputDeviceName"), DeviceManager::multiDeviceName);
    BOOST_CHECK_EQUAL (state->getStringAttribute ("audioOutputDeviceName"), DeviceManager::multiDeviceName);
    BOOST_CHECK (state->hasAttribute ("audioDeviceInChans"));
    BOOST_CHECK (state->hasAttribute ("audioDeviceOutChans"));

    TestDeviceManager restored;
    error = restored.initialise (1024, 1024, state.get(), false);
    BOOST_REQUIRE_MESSAGE (error.isEmpty(), error.toStdString());
    BOOST_REQUIRE_EQUAL (restored.getDeviceConfigurations().size(), 132);
    BOOST_CHECK_EQUAL (restored.getDeviceConfigurations()[131].virtualChannels, 2);
    BOOST_REQUIRE (restored.getCurrentAudioDevice() != nullptr);
    BOOST_CHECK_EQUAL (restored.getCurrentAudioDevice()->getActiveInputChannels().countNumberOfSetBits(), 264);
    BOOST_CHECK_EQUAL (restored.getCurrentAudioDevice()->getActiveOutputChannels().countNumberOfSetBits(), 264);
    const auto configuredInputs = restored.getConfiguredAudioDeviceEndpoints (true);
    const auto configuredOutputs = restored.getConfiguredAudioDeviceEndpoints (false);
    BOOST_REQUIRE_EQUAL (configuredInputs.size(), 132);
    BOOST_REQUIRE_EQUAL (configuredOutputs.size(), 132);
    BOOST_CHECK_EQUAL (configuredInputs.back().name, "Wide Cable in");
    BOOST_CHECK_EQUAL (configuredOutputs.back().name, "Wide Cable out");
}

BOOST_AUTO_TEST_CASE (UnavailableDeviceDoesNotStopOtherDevices)
{
    OwnedArray<AudioIODeviceType> types;
    types.add (new MockType ("ASIO"));
    types.add (new MockType ("Windows Audio"));

    MultiDeviceAudioIODevice device ({ physical ("ASIO"), physical ("Windows Audio") },
                                     { types[0], types[1] });
    static_cast<MockType*> (types[1])->created.front()->failOnOpen = true;
    const auto error = device.open (*device.getDefaultInputChannels(),
                                    *device.getDefaultOutputChannels(),
                                    48000.0,
                                    128);
    BOOST_REQUIRE_MESSAGE (error.isEmpty(), error.toStdString());
    BOOST_CHECK (device.getLastError().isEmpty());
    BOOST_CHECK (device.isOpen());
    const auto inputs = device.getAudioDeviceEndpoints (true);
    BOOST_REQUIRE_EQUAL (inputs.size(), 1);
    BOOST_CHECK_EQUAL (inputs[0].identifier, "ASIO");
    BOOST_CHECK_EQUAL (inputs[0].numChannels, 2);
    BOOST_CHECK_EQUAL (device.getAudioDeviceEndpoints (false).size(), 1);
    device.close();
}

BOOST_AUTO_TEST_CASE (CableCatalogueDoesNotAddGraphEndpoints)
{
    TestDeviceManager devices;
    auto error = devices.initialiseWithDefaultDevices (2, 2);
    BOOST_REQUIRE_MESSAGE (error.isEmpty(), error.toStdString());
    const auto audioConfigurations = devices.getDeviceConfigurations().size();

    devices.setVirtualCableConfigurations ({ { "catalogue-cable", "Catalogue Cable", 12 } });
    BOOST_CHECK_EQUAL (devices.getDeviceConfigurations().size(), audioConfigurations);
    BOOST_CHECK_EQUAL (devices.getCurrentAudioDevice()->getActiveInputChannels().countNumberOfSetBits(), 2);
    BOOST_CHECK_EQUAL (devices.getCurrentAudioDevice()->getActiveOutputChannels().countNumberOfSetBits(), 2);

    const auto state = devices.createStateXml();
    TestDeviceManager restored;
    error = restored.initialise (1024, 1024, state.get(), false);
    BOOST_REQUIRE_MESSAGE (error.isEmpty(), error.toStdString());
    BOOST_REQUIRE_EQUAL (restored.getVirtualCableConfigurations().size(), 1);
    BOOST_CHECK_EQUAL (restored.getVirtualCableConfigurations()[0].channels, 12);
    BOOST_CHECK_EQUAL (restored.getDeviceConfigurations().size(), audioConfigurations);
}

BOOST_AUTO_TEST_CASE (PersistsBothVirtualCableBackends)
{
    TestDeviceManager devices;
    auto error = devices.initialiseWithDefaultDevices (2, 2);
    BOOST_REQUIRE_MESSAGE (error.isEmpty(), error.toStdString());

    devices.setVirtualCableConfigurations ({
        { "wasapi-cable", "WASAPI Cable", 4, VirtualCableBackend::wasapi },
        { "asio-cable", "ASIO Cable", 8, VirtualCableBackend::asio }
    });
    const auto state = devices.createStateXml();
    BOOST_REQUIRE (state != nullptr);

    TestDeviceManager restored;
    error = restored.initialise (1024, 1024, state.get(), false);
    BOOST_REQUIRE_MESSAGE (error.isEmpty(), error.toStdString());
    const auto& cables = restored.getVirtualCableConfigurations();
    BOOST_REQUIRE_EQUAL (cables.size(), 2);
    BOOST_CHECK (cables[0].backend == VirtualCableBackend::wasapi);
    BOOST_CHECK_EQUAL (cables[0].channels, 4);
    BOOST_CHECK (cables[1].backend == VirtualCableBackend::asio);
    BOOST_CHECK_EQUAL (cables[1].channels, 8);
}

BOOST_AUTO_TEST_CASE (MigratesLegacyFullDuplexCableToCatalogueOnly)
{
    XmlElement state ("ELEMENT_DEVICES");
    state.setAttribute ("version", 1);
    state.setAttribute ("sampleRate", 48000.0);
    state.setAttribute ("bufferSize", 128);

    auto* physicalXml = state.createNewChildElement ("DEVICE");
    physicalXml->setAttribute ("id", "physical");
    physicalXml->setAttribute ("type", "ASIO");
    physicalXml->setAttribute ("input", "Input Device");
    physicalXml->setAttribute ("output", "Output Device");

    auto* cableXml = state.createNewChildElement ("DEVICE");
    cableXml->setAttribute ("id", "legacy-vc01");
    cableXml->setAttribute ("type", DeviceManager::virtualCableTypeName);
    cableXml->setAttribute ("input", "VC01");
    cableXml->setAttribute ("output", "VC01");
    cableXml->setAttribute ("channels", 8);

    TestDeviceManager restored;
    const auto error = restored.initialise (1024, 1024, &state, false);
    BOOST_REQUIRE_MESSAGE (error.isEmpty(), error.toStdString());
    BOOST_REQUIRE_EQUAL (restored.getDeviceConfigurations().size(), 1);
    BOOST_CHECK_EQUAL (restored.getDeviceConfigurations()[0].identifier, "physical");
    BOOST_REQUIRE_EQUAL (restored.getVirtualCableConfigurations().size(), 1);
    BOOST_CHECK_EQUAL (restored.getVirtualCableConfigurations()[0].identifier, "legacy-vc01");
    BOOST_CHECK_EQUAL (restored.getVirtualCableConfigurations()[0].name, "VC01");
    BOOST_CHECK_EQUAL (restored.getVirtualCableConfigurations()[0].channels, 8);
    BOOST_CHECK (restored.getVirtualCableConfigurations()[0].backend == VirtualCableBackend::asio);
}

BOOST_AUTO_TEST_SUITE_END()
