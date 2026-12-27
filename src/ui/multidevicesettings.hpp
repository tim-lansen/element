// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <element/devices.hpp>
#include <element/juce.hpp>

namespace element {

/** Editor for independent physical and virtual input sources and output sinks. */
class MultiDeviceSettingsComponent : public juce::Component,
                                     private juce::ChangeListener
{
public:
    explicit MultiDeviceSettingsComponent (DeviceManager& manager);
    ~MultiDeviceSettingsComponent() override;

    void resized() override;

private:
    class DeviceRow;
    DeviceManager& devices;
    std::vector<AudioDeviceConfiguration> configurations;
    std::vector<bool> configurationInputs;
    juce::OwnedArray<DeviceRow> rows;
    juce::Component content;
    juce::Viewport viewport;
    juce::TextButton addInputButton { "Add input source" };
    juce::TextButton addOutputButton { "Add output sink" };
    juce::TextButton applyButton { "Apply" };
    juce::Label sampleRateLabel, bufferSizeLabel;
    juce::ComboBox sampleRateBox, bufferSizeBox;
    bool applying = false;

    void addPhysicalDevice (bool input);
    void applyChanges();
    void rebuildRows();
    void layoutRows();
    void refreshFromManager();
    void updateRow (int index);
    void removeRow (int index);
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MultiDeviceSettingsComponent)
};

} // namespace element
