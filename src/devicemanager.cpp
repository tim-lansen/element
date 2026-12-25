// Copyright 2014-2023 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <functional>

#include <element/devices.hpp>
#include "engine/jack.hpp"
#include "win32.hpp"
#include "engine/multidevice.hpp"

#if JUCE_WINDOWS
#include <dbt.h>
#endif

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

namespace {

/** Wraps a native AudioIODeviceType so Element controls disconnect policy.

    While a device of this type is open, its name stays in the reported device
    lists even after the hardware disappears. AudioDeviceManager's internal
    availability check then still passes, so it never closes the device and
    auto-substitutes another one. Element's audio device monitor owns the
    close / wait / restore policy instead.
*/
class WatchedDeviceType : public AudioIODeviceType,
                          private AudioIODeviceType::Listener
{
public:
    WatchedDeviceType (std::unique_ptr<AudioIODeviceType> innerType, DeviceManager& dm)
        : AudioIODeviceType (innerType->getTypeName()),
          owner (dm),
          inner (std::move (innerType))
    {
        inner->addListener (this);
    }

    ~WatchedDeviceType() override { inner->removeListener (this); }

    void scanForDevices() override { inner->scanForDevices(); }

    StringArray getDeviceNames (bool wantInputNames) const override
    {
        auto names = inner->getDeviceNames (wantInputNames);

        if (auto* const device = owner.getCurrentAudioDevice())
        {
            if (device->getTypeName() == getTypeName())
            {
                const auto setup = owner.getAudioDeviceSetup();
                const auto& held = wantInputNames ? setup.inputDeviceName
                                                  : setup.outputDeviceName;
                if (held.isNotEmpty() && ! names.contains (held))
                    names.add (held);
            }
        }

        return names;
    }

    int getDefaultDeviceIndex (bool forInput) const override
    {
        return inner->getDefaultDeviceIndex (forInput);
    }

    int getIndexOfDevice (AudioIODevice* device, bool asInput) const override
    {
        return inner->getIndexOfDevice (device, asInput);
    }

    bool hasSeparateInputsAndOutputs() const override
    {
        return inner->hasSeparateInputsAndOutputs();
    }

    AudioIODevice* createDevice (const String& outputDeviceName,
                                 const String& inputDeviceName) override
    {
        return inner->createDevice (outputDeviceName, inputDeviceName);
    }

    /** Checks the unwrapped hardware list for a device name. */
    bool innerHasDevice (const String& name, bool rescan)
    {
        if (rescan)
            inner->scanForDevices();
        return inner->getDeviceNames (true).contains (name)
               || inner->getDeviceNames (false).contains (name);
    }

private:
    void audioDeviceListChanged() override
    {
        callDeviceChangeListeners();
        owner.sigDeviceListChanged();
    }

    DeviceManager& owner;
    std::unique_ptr<AudioIODeviceType> inner;
};

#if JUCE_WINDOWS

/** Watches WM_DEVICECHANGE for audio-class hardware arrival and removal.

    ASIO device types never report list changes on hot plug — their scan only
    reads the registry — so this is the sole signal that ASIO hardware
    actually appeared or disappeared. Registration is filtered to
    KSCATEGORY_AUDIO device interfaces so unrelated hardware (USB sticks,
    mice) does not trigger callbacks.

    The window is created on the message thread and JUCE pumps all messages
    there, so the WndProc and the debounced callback both run on the message
    thread; no cross-thread marshalling is needed.

    A hidden top-level window is required: message-only (HWND_MESSAGE)
    windows never receive WM_DEVICECHANGE broadcasts.
*/
class AudioHardwareWatcher : private Timer
{
public:
    explicit AudioHardwareWatcher (std::function<void()> callback)
        : onChange (std::move (callback))
    {
        JUCE_ASSERT_MESSAGE_THREAD

        const auto className = "ElementHWWatch_"
                               + String::toHexString (Time::getHighResolutionTicks());
        instance = (HINSTANCE) Process::getCurrentModuleInstanceHandle();

        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof (wc);
        wc.lpfnWndProc = wndProc;
        wc.hInstance = instance;
        wc.lpszClassName = className.toWideCharPointer();
        atom = RegisterClassExW (&wc);
        if (atom == 0)
            return;

        hwnd = CreateWindowExW (0, className.toWideCharPointer(), L"", 0, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
        if (hwnd == nullptr)
            return;

        SetWindowLongPtrW (hwnd, GWLP_USERDATA, (LONG_PTR) this);

        // KSCATEGORY_AUDIO: the device interface class registered by audio
        // hardware drivers.
        static const GUID kscategoryAudio = {
            0x6994AD04, 0x93EF, 0x11D0, { 0xA3, 0xCC, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 }
        };

        DEV_BROADCAST_DEVICEINTERFACE_W filter = {};
        filter.dbcc_size = sizeof (filter);
        filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        filter.dbcc_classguid = kscategoryAudio;
        notify = RegisterDeviceNotificationW (hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    }

    ~AudioHardwareWatcher() override
    {
        stopTimer();
        if (notify != nullptr)
            UnregisterDeviceNotification (notify);
        if (hwnd != nullptr)
            DestroyWindow (hwnd);
        if (atom != 0)
            UnregisterClassW ((LPCWSTR) MAKEINTATOM (atom), instance);
    }

private:
    static LRESULT CALLBACK wndProc (HWND h, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_DEVICECHANGE
            && (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE))
        {
            // Restarting the timer coalesces bursts, e.g. composite devices
            // exposing several interfaces.
            if (auto* const self = reinterpret_cast<AudioHardwareWatcher*> (
                    GetWindowLongPtrW (h, GWLP_USERDATA)))
                self->startTimer (500);
        }

        return DefWindowProcW (h, message, wParam, lParam);
    }

    void timerCallback() override
    {
        stopTimer();
        onChange();
    }

    std::function<void()> onChange;
    HINSTANCE instance {};
    ATOM atom {};
    HWND hwnd {};
    HDEVNOTIFY notify {};
};

#endif // JUCE_WINDOWS

} // namespace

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

    // Owned by the base class' device type list. Kept for direct access to
    // the unwrapped hardware lists (see isDevicePresent).
    juce::Array<WatchedDeviceType*> watched;

#if JUCE_WINDOWS
    std::unique_ptr<AudioHardwareWatcher> hardwareWatcher;
#endif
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

[[maybe_unused]] static void addIfNotNull (OwnedArray<AudioIODeviceType>& list, AudioIODeviceType* const device)
{
    if (device != nullptr)
        list.add (device);
}

void DeviceManager::createAudioDeviceTypes (OwnedArray<AudioIODeviceType>& list)
{
    impl->watched.clearQuick();

    // Wrap each native type so disconnect policy stays under Element's
    // control. JACK is left unwrapped: its lifecycle is server based.
    auto addWatched = [&] (AudioIODeviceType* const type) {
        if (type == nullptr)
            return;
        auto watchedType = std::make_unique<WatchedDeviceType> (
            std::unique_ptr<AudioIODeviceType> (type), *this);
        impl->watched.add (watchedType.get());
        list.add (watchedType.release());
    };

#if JUCE_ALSA
    addWatched (AudioIODeviceType::createAudioIODeviceType_ALSA());
#endif
#if ELEMENT_USE_JACK
    addIfNotNull (list, Jack::createAudioIODeviceType (impl->jack));
#endif

    addWatched (AudioIODeviceType::createAudioIODeviceType_ASIO());

#if JUCE_WINDOWS
    // ASIO cannot report hot plug itself; watch the OS instead.
    if (impl->hardwareWatcher == nullptr)
        impl->hardwareWatcher = std::make_unique<AudioHardwareWatcher> (
            [this] { sigDeviceListChanged(); });
#endif

    addWatched (AudioIODeviceType::createAudioIODeviceType_WASAPI (WASAPIDeviceMode::shared));
    addWatched (AudioIODeviceType::createAudioIODeviceType_WASAPI (WASAPIDeviceMode::exclusive));
    addWatched (AudioIODeviceType::createAudioIODeviceType_WASAPI (WASAPIDeviceMode::sharedLowLatency));
    addWatched (AudioIODeviceType::createAudioIODeviceType_DirectSound());

    addWatched (AudioIODeviceType::createAudioIODeviceType_CoreAudio());
    addWatched (AudioIODeviceType::createAudioIODeviceType_iOSAudio());
    addWatched (AudioIODeviceType::createAudioIODeviceType_OpenSLES());
    addWatched (AudioIODeviceType::createAudioIODeviceType_Android());

    list.add (new MultiDeviceAudioIODeviceType (*this, list));
}

bool DeviceManager::isDevicePresent (const String& typeName, const String& deviceName, bool rescan)
{
    if (typeName.isEmpty() || deviceName.isEmpty())
        return false;

    for (auto* const type : impl->watched)
        if (type->getTypeName() == typeName)
            return type->innerHasDevice (deviceName, rescan);

    // Unwrapped types (e.g. JACK).
    for (auto* const type : getAvailableDeviceTypes())
    {
        if (type->getTypeName() != typeName)
            continue;
        if (rescan)
            type->scanForDevices();
        return type->getDeviceNames (true).contains (deviceName)
               || type->getDeviceNames (false).contains (deviceName);
    }

    return false;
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

    // Keep the standard fields alongside the aggregate configuration. The
    // device monitor uses them to identify and restore the current device.
    xml->setAttribute ("deviceType", multiDeviceTypeName);
    xml->setAttribute ("audioInputDeviceName", multiDeviceName);
    xml->setAttribute ("audioOutputDeviceName", multiDeviceName);
    xml->setAttribute ("audioDeviceRate", setup.sampleRate);
    xml->setAttribute ("audioDeviceBufferSize", setup.bufferSize);
    xml->setAttribute ("audioDeviceInChans", setup.inputChannels.toString (2));
    xml->setAttribute ("audioDeviceOutChans", setup.outputChannels.toString (2));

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
