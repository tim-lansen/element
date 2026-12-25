// Copyright 2014-2023 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <element/devices.hpp>
#include "engine/jack.hpp"
#include "engine/multidevice.hpp"

#include <algorithm>

namespace element {

using namespace juce;

const int DeviceManager::maxAudioChannels = 256;
const String DeviceManager::multiDeviceTypeName = "Element Multi-Device";
const String DeviceManager::multiDeviceName = "Multi-Device";
const String DeviceManager::virtualCableTypeName = "Element Virtual Cable";

bool AudioDeviceConfiguration::isVirtual() const noexcept
{
    return typeName == DeviceManager::virtualCableTypeName;
}

bool AudioDeviceConfiguration::isAsioCable() const noexcept
{
    return isVirtual() && virtualCableBackend == VirtualCableBackend::asio;
}

String AudioDeviceConfiguration::getDisplayName() const
{
    if (isVirtual())
    {
        const auto name = outputDeviceName.isNotEmpty() ? outputDeviceName : inputDeviceName;
        return name.isNotEmpty() ? name : String ("Virtual Cable");
    }

    String device = outputDeviceName;
    if (inputDeviceName.isNotEmpty() && inputDeviceName != device)
        device << (device.isNotEmpty() ? " / " : "") << inputDeviceName;
    return typeName + " / " + device;
}

String AudioDeviceConfiguration::getVirtualCableIdentifier() const
{
    return identifier.endsWith (":output") ? identifier.dropLastCharacters (7) : identifier;
}

class DeviceManager::Private
{
public:
    Private (DeviceManager& o) : owner (o) {}
    ~Private() {}

    DeviceManager& owner;
    AudioEnginePtr engine;
    std::vector<AudioDeviceConfiguration> configurations;
    std::vector<VirtualCableConfiguration> virtualCables;
#if ELEMENT_USE_JACK
    JackClient jack { "Element", 2, "main_in_", 2, "main_out_" };
#endif

    juce::ReferenceCountedArray<DeviceManager::LevelMeter> levelsIn, levelsOut;
};

DeviceManager::DeviceManager()
{
    impl = std::make_unique<Private> (*this);
}

DeviceManager::~DeviceManager()
{
    closeAudioDevice();
    attach (nullptr);
}

void DeviceManager::attach (AudioEnginePtr engine)
{
    if (impl->engine == engine)
        return;

    auto old = impl->engine;

    if (old != nullptr)
    {
        removeAudioCallback (&old->getAudioIODeviceCallback());
    }

    if (engine)
    {
        addAudioCallback (&engine->getAudioIODeviceCallback());
    }
    else
    {
        closeAudioDevice();
    }

    impl->engine = engine;
}

static void addIfNotNull (OwnedArray<AudioIODeviceType>& list, AudioIODeviceType* const device)
{
    if (device != nullptr)
        list.add (device);
}

void DeviceManager::createAudioDeviceTypes (OwnedArray<AudioIODeviceType>& list)
{
#if JUCE_ALSA
    addIfNotNull (list, AudioIODeviceType::createAudioIODeviceType_ALSA());
#endif
#if ELEMENT_USE_JACK
    addIfNotNull (list, Jack::createAudioIODeviceType (impl->jack));
#endif

    addIfNotNull (list, AudioIODeviceType::createAudioIODeviceType_ASIO());
    addIfNotNull (list, AudioIODeviceType::createAudioIODeviceType_WASAPI (WASAPIDeviceMode::shared));
    addIfNotNull (list, AudioIODeviceType::createAudioIODeviceType_WASAPI (WASAPIDeviceMode::exclusive));
    addIfNotNull (list, AudioIODeviceType::createAudioIODeviceType_WASAPI (WASAPIDeviceMode::sharedLowLatency));
    addIfNotNull (list, AudioIODeviceType::createAudioIODeviceType_DirectSound());

    addIfNotNull (list, AudioIODeviceType::createAudioIODeviceType_CoreAudio());

    addIfNotNull (list, AudioIODeviceType::createAudioIODeviceType_iOSAudio());

    addIfNotNull (list, AudioIODeviceType::createAudioIODeviceType_OpenSLES());
    addIfNotNull (list, AudioIODeviceType::createAudioIODeviceType_Android());

    list.add (new MultiDeviceAudioIODeviceType (*this, list));
}

void DeviceManager::getAudioDrivers (StringArray& drivers)
{
    const OwnedArray<AudioIODeviceType>& types (getAvailableDeviceTypes());
    for (int i = 0; i < types.size(); ++i)
        drivers.add (types.getUnchecked (i)->getTypeName());
}

void DeviceManager::selectAudioDriver (const String& name)
{
    setCurrentAudioDeviceType (name, true);
}

const std::vector<AudioDeviceConfiguration>& DeviceManager::getDeviceConfigurations() const noexcept
{
    return impl->configurations;
}

static String canonicalAudioDeviceIdentifier (String identifier)
{
    return identifier.endsWith (":output") ? identifier.dropLastCharacters (7) : identifier;
}

static void addCableIfMissing (std::vector<VirtualCableConfiguration>& cables,
                               const VirtualCableConfiguration& cable)
{
    const auto found = std::find_if (cables.begin(), cables.end(), [&] (const auto& existing) {
        return existing.identifier == cable.identifier;
    });
    if (found == cables.end())
        cables.push_back (cable);
}

const std::vector<VirtualCableConfiguration>& DeviceManager::getVirtualCableConfigurations() const noexcept
{
    return impl->virtualCables;
}

void DeviceManager::setVirtualCableConfigurations (const std::vector<VirtualCableConfiguration>& cables)
{
    impl->virtualCables = cables;
    for (auto& configuration : impl->configurations)
    {
        if (! configuration.isVirtual())
            continue;
        const auto cable = std::find_if (cables.begin(), cables.end(), [&] (const auto& candidate) {
            return candidate.identifier == configuration.getVirtualCableIdentifier();
        });
        if (cable == cables.end())
            continue;

        configuration.virtualChannels = cable->channels;
        configuration.virtualCableBackend = cable->backend;
        if (configuration.hasInput())
            configuration.inputDeviceName = cable->name;
        if (configuration.hasOutput())
            configuration.outputDeviceName = cable->name;
    }
    sendChangeMessage();
}

bool DeviceManager::isMultiDeviceEnabled() const
{
    return getCurrentAudioDeviceType() == multiDeviceTypeName;
}

static String applyMultiDeviceSetup (DeviceManager& devices, AudioDeviceManager::AudioDeviceSetup setup)
{
    auto error = devices.AudioDeviceManager::setAudioDeviceSetup (setup, true);
    if (error.isNotEmpty())
        return error;

    auto* device = devices.getCurrentAudioDevice();
    if (device == nullptr)
        return error;

    setup = devices.getAudioDeviceSetup();
    if (const auto channels = device->getDefaultInputChannels(); channels.has_value())
    {
        setup.inputChannels = *channels;
        setup.useDefaultInputChannels = false;
    }
    if (const auto channels = device->getDefaultOutputChannels(); channels.has_value())
    {
        setup.outputChannels = *channels;
        setup.useDefaultOutputChannels = false;
    }
    return devices.AudioDeviceManager::setAudioDeviceSetup (setup, true);
}

String DeviceManager::setDeviceConfigurations (const std::vector<AudioDeviceConfiguration>& configurations)
{
    for (const auto& configuration : configurations)
        if (configuration.isVirtual())
            addCableIfMissing (impl->virtualCables,
                               { configuration.getVirtualCableIdentifier(),
                                 configuration.getDisplayName(),
                                 configuration.virtualChannels,
                                 configuration.virtualCableBackend });

    impl->configurations = configurations;
    if (! isMultiDeviceEnabled())
        return {};

    auto setup = getAudioDeviceSetup();
    setup.inputDeviceName = multiDeviceName;
    setup.outputDeviceName = multiDeviceName;
    setup.useDefaultInputChannels = true;
    setup.useDefaultOutputChannels = true;
    closeAudioDevice();
    return applyMultiDeviceSetup (*this, setup);
}

std::vector<AudioDeviceEndpoint> DeviceManager::getAudioDeviceEndpoints (bool input) const
{
    std::vector<AudioDeviceEndpoint> endpoints;
    if (auto* device = getCurrentAudioDevice())
    {
        if (auto* multi = dynamic_cast<MultiDeviceAudioIODevice*> (device))
            return multi->getAudioDeviceEndpoints (input);

        const auto count = (input ? device->getActiveInputChannels()
                                  : device->getActiveOutputChannels())
                               .countNumberOfSetBits();
        if (count > 0)
            endpoints.push_back ({ "default", input ? "Audio Inputs" : "Audio Outputs", 0, count });
    }
    return endpoints;
}

std::vector<AudioDeviceEndpoint> DeviceManager::getConfiguredAudioDeviceEndpoints (bool input) const
{
    std::vector<AudioDeviceEndpoint> endpoints;
    const auto active = getAudioDeviceEndpoints (input);
    int channelOffset = 0;

    for (const auto& configuration : impl->configurations)
    {
        if (input ? ! configuration.hasInput() : ! configuration.hasOutput())
            continue;

        const auto identifier = configuration.identifier;
        const auto canonical = canonicalAudioDeviceIdentifier (identifier);
        const auto isActive = std::any_of (active.begin(), active.end(), [&] (const auto& endpoint) {
            return canonicalAudioDeviceIdentifier (endpoint.identifier) == canonical;
        });

        auto channels = 2;
        if (configuration.isVirtual())
        {
            channels = jlimit (1, maxAudioChannels, configuration.virtualChannels);
        }
        else
        {
            const auto& selection = input ? configuration.inputChannels : configuration.outputChannels;
            const auto useDefault = input ? configuration.useDefaultInputChannels : configuration.useDefaultOutputChannels;
            if (! useDefault && selection.countNumberOfSetBits() > 0)
                channels = selection.countNumberOfSetBits();
        }

        auto status = configuration.enabled ? AudioDeviceStatus::missing : AudioDeviceStatus::disabled;
        if (configuration.enabled && isActive)
            status = AudioDeviceStatus::available;
        if (configuration.isVirtual())
        {
            const auto cable = std::find_if (impl->virtualCables.begin(), impl->virtualCables.end(), [&] (const auto& candidate) {
                return candidate.identifier == configuration.getVirtualCableIdentifier();
            });
            if (cable == impl->virtualCables.end())
                status = AudioDeviceStatus::missing;
        }

        endpoints.push_back ({ identifier,
                               configuration.isVirtual()
                                   ? configuration.getDisplayName() + (input ? " in" : " out")
                                   : (input ? configuration.inputDeviceName : configuration.outputDeviceName),
                               channelOffset,
                               channels,
                               status });
        channelOffset += channels;
    }
    return endpoints;
}

String DeviceManager::addVirtualCable (const String& name, int numChannels)
{
    VirtualCableConfiguration cable;
    cable.identifier = Uuid().toString();
    cable.name = name.isNotEmpty() ? name : String ("Virtual Cable");
    cable.channels = jlimit (1, maxAudioChannels, numChannels);
    addCableIfMissing (impl->virtualCables, cable);
    sendChangeMessage();
    return {};
}

static AudioDeviceConfiguration readDeviceConfiguration (const XmlElement& xml)
{
    AudioDeviceConfiguration configuration;
    configuration.identifier = xml.getStringAttribute ("id", Uuid().toString());
    configuration.typeName = xml.getStringAttribute ("type");
    configuration.inputDeviceName = xml.getStringAttribute ("input");
    configuration.outputDeviceName = xml.getStringAttribute ("output");
    configuration.useDefaultInputChannels = xml.getBoolAttribute ("defaultInputs", true);
    configuration.useDefaultOutputChannels = xml.getBoolAttribute ("defaultOutputs", true);
    configuration.enabled = xml.getBoolAttribute ("enabled", true);
    configuration.virtualChannels = xml.getIntAttribute ("channels", 2);
    configuration.virtualCableBackend = xml.getStringAttribute ("backend").equalsIgnoreCase ("asio")
                                            ? VirtualCableBackend::asio
                                            : VirtualCableBackend::wasapi;
    configuration.inputChannels.parseString (xml.getStringAttribute ("inputChannels", "0"), 16);
    configuration.outputChannels.parseString (xml.getStringAttribute ("outputChannels", "0"), 16);
    return configuration;
}

static void writeDeviceConfiguration (XmlElement& xml, const AudioDeviceConfiguration& configuration)
{
    xml.setAttribute ("id", configuration.identifier);
    xml.setAttribute ("type", configuration.typeName);
    xml.setAttribute ("input", configuration.inputDeviceName);
    xml.setAttribute ("output", configuration.outputDeviceName);
    xml.setAttribute ("defaultInputs", configuration.useDefaultInputChannels);
    xml.setAttribute ("defaultOutputs", configuration.useDefaultOutputChannels);
    xml.setAttribute ("enabled", configuration.enabled);
    xml.setAttribute ("channels", configuration.virtualChannels);
    xml.setAttribute ("backend", configuration.virtualCableBackend == VirtualCableBackend::asio ? "asio" : "wasapi");
    xml.setAttribute ("inputChannels", configuration.inputChannels.toString (16));
    xml.setAttribute ("outputChannels", configuration.outputChannels.toString (16));
}

static VirtualCableConfiguration readVirtualCableConfiguration (const XmlElement& xml)
{
    VirtualCableConfiguration cable;
    cable.identifier = xml.getStringAttribute ("id", Uuid().toString());
    cable.name = xml.getStringAttribute ("name", "Virtual Cable");
    cable.channels = xml.getIntAttribute ("channels", 2);
    // Cable catalogues existed only for ASIO before the backend attribute was introduced.
    cable.backend = xml.getStringAttribute ("backend").equalsIgnoreCase ("wasapi")
                        ? VirtualCableBackend::wasapi
                        : VirtualCableBackend::asio;
    return cable;
}

static void writeVirtualCableConfiguration (XmlElement& xml, const VirtualCableConfiguration& cable)
{
    xml.setAttribute ("id", cable.identifier);
    xml.setAttribute ("name", cable.name);
    xml.setAttribute ("channels", cable.channels);
    xml.setAttribute ("backend", cable.backend == VirtualCableBackend::asio ? "asio" : "wasapi");
}

std::unique_ptr<XmlElement> DeviceManager::createStateXml() const
{
    if (! isMultiDeviceEnabled())
        return AudioDeviceManager::createStateXml();

    const auto setup = getAudioDeviceSetup();
    auto xml = std::make_unique<XmlElement> ("ELEMENT_DEVICES");
    xml->setAttribute ("version", 2);
    xml->setAttribute ("sampleRate", setup.sampleRate);
    xml->setAttribute ("bufferSize", setup.bufferSize);
    for (const auto& configuration : impl->configurations)
    {
        auto* child = xml->createNewChildElement ("DEVICE");
        writeDeviceConfiguration (*child, configuration);
    }
    for (const auto& cable : impl->virtualCables)
    {
        auto* child = xml->createNewChildElement ("CABLE");
        writeVirtualCableConfiguration (*child, cable);
    }
    return xml;
}

static String convertCurrentDeviceToMulti (DeviceManager& devices)
{
    if (devices.isMultiDeviceEnabled())
        return {};

    auto* device = devices.getCurrentAudioDevice();
    auto* type = devices.getCurrentDeviceTypeObject();
    if (device == nullptr || type == nullptr)
        return "No physical audio device is available";

    AudioDeviceConfiguration configuration;
    configuration.identifier = Uuid().toString();
    configuration.typeName = type->getTypeName();
    const auto current = devices.getAudioDeviceSetup();
    configuration.inputDeviceName = current.inputDeviceName;
    configuration.outputDeviceName = current.outputDeviceName;
    configuration.inputChannels = current.inputChannels;
    configuration.outputChannels = current.outputChannels;
    configuration.useDefaultInputChannels = current.useDefaultInputChannels;
    configuration.useDefaultOutputChannels = current.useDefaultOutputChannels;

    std::vector<AudioDeviceConfiguration> configurations { configuration };
    devices.setDeviceConfigurations (configurations);

    AudioDeviceManager::AudioDeviceSetup setup;
    setup.inputDeviceName = DeviceManager::multiDeviceName;
    setup.outputDeviceName = DeviceManager::multiDeviceName;
    setup.sampleRate = device->getCurrentSampleRate();
    setup.bufferSize = device->getCurrentBufferSizeSamples();
    devices.setCurrentAudioDeviceType (DeviceManager::multiDeviceTypeName, true);
    return applyMultiDeviceSetup (devices, setup);
}

String DeviceManager::initialise (int maxNumInputChannelsNeeded,
                                  int maxNumOutputChannelsNeeded,
                                  const XmlElement* savedState,
                                  bool selectDefaultDeviceOnFailure,
                                  const String& preferredDefaultDeviceName,
                                  const AudioDeviceSetup* preferredSetupOptions)
{
    if (savedState != nullptr && savedState->hasTagName ("ELEMENT_DEVICES"))
    {
        const auto stateVersion = savedState->getIntAttribute ("version", 1);
        std::vector<AudioDeviceConfiguration> configurations;
        for (auto* child = savedState->getFirstChildElement(); child != nullptr; child = child->getNextElement())
        {
            if (child->hasTagName ("CABLE"))
            {
                addCableIfMissing (impl->virtualCables, readVirtualCableConfiguration (*child));
                continue;
            }
            if (! child->hasTagName ("DEVICE"))
                continue;

            auto configuration = readDeviceConfiguration (*child);
            if (configuration.isVirtual())
            {
                if (stateVersion < 2)
                    configuration.virtualCableBackend = VirtualCableBackend::asio;
                addCableIfMissing (impl->virtualCables,
                                   { configuration.getVirtualCableIdentifier(),
                                     configuration.getDisplayName(),
                                     configuration.virtualChannels,
                                     configuration.virtualCableBackend });
                if (stateVersion < 2 && configuration.hasInput() && configuration.hasOutput())
                    continue; // Legacy cables were automatically inserted into every graph.
            }
            configurations.push_back (std::move (configuration));
        }
        impl->configurations = std::move (configurations);

        AudioDeviceSetup setup;
        setup.inputDeviceName = multiDeviceName;
        setup.outputDeviceName = multiDeviceName;
        setup.sampleRate = savedState->getDoubleAttribute ("sampleRate", 48000.0);
        setup.bufferSize = savedState->getIntAttribute ("bufferSize", 512);
        getAvailableDeviceTypes();
        setCurrentAudioDeviceType (multiDeviceTypeName, true);
        auto error = applyMultiDeviceSetup (*this, setup);
        if (error.isNotEmpty() && selectDefaultDeviceOnFailure)
            error = initialiseWithDefaultDevices (maxNumInputChannelsNeeded, maxNumOutputChannelsNeeded);
        return error;
    }

    auto error = AudioDeviceManager::initialise (maxNumInputChannelsNeeded,
                                                 maxNumOutputChannelsNeeded,
                                                 savedState,
                                                 selectDefaultDeviceOnFailure,
                                                 preferredDefaultDeviceName,
                                                 preferredSetupOptions);
    if (error.isEmpty())
        error = convertCurrentDeviceToMulti (*this);
    return error;
}

String DeviceManager::initialiseWithDefaultDevices (int numInputChannelsNeeded, int numOutputChannelsNeeded)
{
    auto error = AudioDeviceManager::initialiseWithDefaultDevices (numInputChannelsNeeded,
                                                                   numOutputChannelsNeeded);
    if (error.isEmpty())
        error = convertCurrentDeviceToMulti (*this);
    return error;
}

#if KV_JACK_AUDIO
kv::JackClient& DeviceManager::getJackClient()
{
    return impl->jack;
}
#endif

} // namespace element
