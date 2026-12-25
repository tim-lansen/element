// Copyright 2023 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <element/juce/audio_devices.hpp>
#include <element/audioengine.hpp>
#include <element/signals.hpp>
#include <vector>

namespace element {

enum class VirtualCableBackend {
    wasapi = 0,
    asio = 1
};

/** Describes one physical device or internal virtual cable in the aggregate device. */
struct AudioDeviceConfiguration {
    juce::String identifier;
    juce::String typeName;
    juce::String inputDeviceName;
    juce::String outputDeviceName;
    juce::BigInteger inputChannels;
    juce::BigInteger outputChannels;
    bool useDefaultInputChannels = true;
    bool useDefaultOutputChannels = true;
    bool enabled = true;
    int virtualChannels = 2;
    VirtualCableBackend virtualCableBackend = VirtualCableBackend::wasapi;

    bool isVirtual() const noexcept;
    bool isAsioCable() const noexcept;
    bool hasInput() const noexcept { return inputDeviceName.isNotEmpty(); }
    bool hasOutput() const noexcept { return outputDeviceName.isNotEmpty(); }
    juce::String getDisplayName() const;
    juce::String getVirtualCableIdentifier() const;
};

/** A system-wide ASIO or WASAPI cable. It does not appear in a graph until selected in Audio. */
struct VirtualCableConfiguration {
    juce::String identifier;
    juce::String name;
    int channels = 2;
    VirtualCableBackend backend = VirtualCableBackend::wasapi;
};

enum class AudioDeviceStatus {
    available = 0,
    missing = 1,
    disabled = 2
};

/** One source or sink exposed as a separate node in a root graph. */
struct AudioDeviceEndpoint {
    juce::String identifier;
    juce::String name;
    int channelOffset = 0;
    int numChannels = 0;
    AudioDeviceStatus status = AudioDeviceStatus::available;
};

class DeviceManager : public juce::AudioDeviceManager {
public:
    using AudioSettings = juce::AudioDeviceManager::AudioDeviceSetup;
    static const int maxAudioChannels;
    static const juce::String multiDeviceTypeName;
    static const juce::String multiDeviceName;
    static const juce::String virtualCableTypeName;

    DeviceManager();
    ~DeviceManager();

    void getAudioDrivers (juce::StringArray& drivers);
    void selectAudioDriver (const juce::String& name);
    void attach (AudioEnginePtr engine);

    /** Fires on the message thread whenever an audio device type reports that
        its device list changed, e.g. an interface was plugged in or removed —
        or, on Windows, when audio-class hardware arrived or was removed
        (ASIO cannot report this itself). */
    Signal<void()> sigDeviceListChanged;

    /** Checks whether a device is physically present in a device type's list.

        Unlike querying getAvailableDeviceTypes() directly, this always checks
        the real hardware list, ignoring the hold that keeps a disconnected
        device visible while it is still open (see WatchedDeviceType).

        @param typeName   The audio device type name (e.g. "CoreAudio")
        @param deviceName The device name to look for
        @param rescan     If true, rescan the type for devices before checking
        @return true if the device is present in the type's hardware list
    */
    bool isDevicePresent (const juce::String& typeName, const juce::String& deviceName, bool rescan);

    /** Returns the ordered devices exposed by the aggregate audio device. */
    const std::vector<AudioDeviceConfiguration>& getDeviceConfigurations() const noexcept;

    /** Replaces the aggregate configuration and restarts audio when necessary. */
    juce::String setDeviceConfigurations (const std::vector<AudioDeviceConfiguration>& configurations);

    /** Returns the system cable catalogue, independent of graph routing. */
    const std::vector<VirtualCableConfiguration>& getVirtualCableConfigurations() const noexcept;
    void setVirtualCableConfigurations (const std::vector<VirtualCableConfiguration>& cables);

    /** Adds a system cable without adding an audio endpoint to the graph. */
    juce::String addVirtualCable (const juce::String& name, int numChannels);

    /** Returns the active sources or sinks, including their aggregate channel ranges. */
    std::vector<AudioDeviceEndpoint> getAudioDeviceEndpoints (bool input) const;

    /** Returns configured endpoints, including disabled and unavailable devices. */
    std::vector<AudioDeviceEndpoint> getConfiguredAudioDeviceEndpoints (bool input) const;

    bool isMultiDeviceEnabled() const;
    juce::String initialise (int maxNumInputChannelsNeeded,
                             int maxNumOutputChannelsNeeded,
                             const juce::XmlElement* savedState,
                             bool selectDefaultDeviceOnFailure,
                             const juce::String& preferredDefaultDeviceName = juce::String(),
                             const AudioDeviceSetup* preferredSetupOptions = nullptr);
    juce::String initialiseWithDefaultDevices (int numInputChannelsNeeded,
                                               int numOutputChannelsNeeded);
    std::unique_ptr<juce::XmlElement> createStateXml() const;

#if KV_JACK_AUDIO
    kv::JackClient& getJackClient();
#endif

    void createAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>& list) override;

private:
    friend class World;
    class Private;
    std::unique_ptr<Private> impl;
};

} // namespace element
