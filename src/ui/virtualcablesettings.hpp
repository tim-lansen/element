// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <element/devices.hpp>
#include <element/juce.hpp>

namespace element {

/** Manages the system ASIO and WASAPI cable catalogue without changing graph routing. */
class VirtualCableSettingsComponent : public juce::Component
{
public:
    explicit VirtualCableSettingsComponent (DeviceManager& manager);
    ~VirtualCableSettingsComponent() override;

    void resized() override;

private:
    class CableRow;
    DeviceManager& devices;
    std::vector<VirtualCableConfiguration> cables;
    juce::OwnedArray<CableRow> rows;
    juce::Component content;
    juce::Viewport viewport;
    juce::Label description;
    juce::TextButton addAsioButton { "Add ASIO cable" };
    juce::TextButton addWasapiButton { "Add WASAPI cable" };
    juce::TextButton applyButton { "Apply" };

    void addCable (VirtualCableBackend backend);
    void applyChanges();
    void rebuildRows();
    void refreshFromManager();
    void layoutRows();
    void removeRow (int index);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VirtualCableSettingsComponent)
};

} // namespace element
