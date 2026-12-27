// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui/multidevicesettings.hpp"

#include <algorithm>

namespace element {

using namespace juce;

class MultiDeviceSettingsComponent::DeviceRow : public Component
{
public:
    enum class Kind
    {
        input,
        output
    };

    DeviceRow (DeviceManager& manager, AudioDeviceConfiguration& deviceConfiguration, Kind rowKind, size_t index)
        : kind (rowKind), configurationIndex (index), devices (manager), configuration (deviceConfiguration)
    {
        addAndMakeVisible (enabledButton);
        enabledButton.setButtonText ("Enabled");
        enabledButton.setClickingTogglesState (true);
        enabledButton.onClick = [this] { configuration.enabled = enabledButton.getToggleState(); };

        addAndMakeVisible (directionLabel);
        directionLabel.setText (kind == Kind::input ? "Source" : "Sink", dontSendNotification);
        directionLabel.setFont (FontOptions (13.0f, Font::bold));

        addAndMakeVisible (driverBox);
        driverBox.onChange = [this] {
            if (updating)
                return;
            updateDriver();
            if (onChanged)
                onChanged();
        };

        addAndMakeVisible (deviceBox);
        deviceBox.setTextWhenNothingSelected (kind == Kind::output ? "Output device" : "Input device");
        deviceBox.onChange = [this] {
            if (updating)
                return;
            if (configuration.isVirtual())
                selectCable (deviceBox.getSelectedId() - 2);
            else
                deviceName() = deviceBox.getSelectedId() > 1 ? deviceBox.getText() : String();
        };

        addAndMakeVisible (removeButton);
        removeButton.setButtonText ("Remove");
        removeButton.onClick = [this] {
            if (onRemove)
                onRemove();
        };

        refresh();
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (4, 3);
        auto first = area.removeFromTop (24);
        enabledButton.setBounds (first.removeFromLeft (76));
        first.removeFromLeft (4);
        directionLabel.setBounds (first.removeFromLeft (54));
        first.removeFromLeft (4);
        removeButton.setBounds (first.removeFromRight (70));
        first.removeFromRight (4);
        driverBox.setBounds (first);

        area.removeFromTop (4);
        deviceBox.setBounds (area.removeFromTop (24));
    }

    void refresh()
    {
        const ScopedValueSetter<bool> guard (updating, true);
        enabledButton.setToggleState (configuration.enabled, dontSendNotification);

        driverBox.clear (dontSendNotification);
        int selectedDriver = -1;
        int itemId = 1;
        for (auto* type : devices.getAvailableDeviceTypes())
        {
            if (type == nullptr || type->getTypeName() == DeviceManager::multiDeviceTypeName)
                continue;
            driverBox.addItem (type->getTypeName(), itemId);
            if (configuration.typeName == type->getTypeName())
                selectedDriver = itemId;
            ++itemId;
        }
        driverBox.addItem ("Virtual Cable", itemId);
        if (configuration.isVirtual())
            selectedDriver = itemId;
        driverBox.setSelectedId (selectedDriver, dontSendNotification);
        refreshDeviceBox();
    }

    std::function<void()> onChanged;
    std::function<void()> onRemove;
    const Kind kind;
    const size_t configurationIndex;

private:
    DeviceManager& devices;
    AudioDeviceConfiguration& configuration;
    ToggleButton enabledButton;
    Label directionLabel;
    ComboBox driverBox, deviceBox;
    TextButton removeButton;
    bool updating = false;

    String& deviceName()
    {
        return kind == Kind::output ? configuration.outputDeviceName : configuration.inputDeviceName;
    }

    AudioIODeviceType* currentType() const
    {
        for (auto* type : devices.getAvailableDeviceTypes())
            if (type != nullptr && type->getTypeName() == configuration.typeName)
                return type;
        return nullptr;
    }

    int virtualDriverId() const
    {
        int itemId = 1;
        for (auto* type : devices.getAvailableDeviceTypes())
            if (type != nullptr && type->getTypeName() != DeviceManager::multiDeviceTypeName)
                ++itemId;
        return itemId;
    }

    void selectCable (int index)
    {
        const auto& cables = devices.getVirtualCableConfigurations();
        if (! isPositiveAndBelow (index, static_cast<int> (cables.size())))
        {
            deviceName().clear();
            return;
        }

        const auto& cable = cables[static_cast<size_t> (index)];
        configuration.identifier = cable.identifier + (kind == Kind::output ? ":output" : "");
        configuration.virtualChannels = cable.channels;
        configuration.virtualCableBackend = cable.backend;
        deviceName() = cable.name;
    }

    void updateDriver()
    {
        const auto selected = driverBox.getSelectedId();
        if (selected == virtualDriverId())
        {
            configuration.typeName = DeviceManager::virtualCableTypeName;
            const auto& cables = devices.getVirtualCableConfigurations();
            const auto current = std::find_if (cables.begin(), cables.end(), [this] (const auto& cable) {
                return cable.identifier == configuration.getVirtualCableIdentifier();
            });
            selectCable (current != cables.end() ? static_cast<int> (std::distance (cables.begin(), current)) : 0);
            return;
        }

        int itemId = 1;
        for (auto* type : devices.getAvailableDeviceTypes())
        {
            if (type == nullptr || type->getTypeName() == DeviceManager::multiDeviceTypeName)
                continue;
            if (itemId++ != selected)
                continue;

            if (configuration.isVirtual())
                configuration.identifier = Uuid().toString();
            type->scanForDevices();
            configuration.typeName = type->getTypeName();
            const auto names = type->getDeviceNames (kind == Kind::input);
            const auto index = jlimit (0, jmax (0, names.size() - 1), type->getDefaultDeviceIndex (kind == Kind::input));
            deviceName() = names.isEmpty() ? String() : names[index];
            return;
        }
    }

    void refreshDeviceBox()
    {
        deviceBox.clear (dontSendNotification);
        deviceBox.addItem ("None", 1);

        if (configuration.isVirtual())
        {
            int itemId = 2;
            for (const auto& cable : devices.getVirtualCableConfigurations())
                deviceBox.addItem (cable.name + (cable.backend == VirtualCableBackend::asio ? " [ASIO]" : " [WASAPI]"),
                                   itemId++);
        }
        else if (auto* type = currentType())
        {
            type->scanForDevices();
            int itemId = 2;
            for (const auto& name : type->getDeviceNames (kind == Kind::input))
                deviceBox.addItem (name, itemId++);
        }

        if (deviceName().isEmpty())
            deviceBox.setSelectedId (1, dontSendNotification);
        else
            deviceBox.setText (deviceName(), dontSendNotification);
    }
};

static std::vector<AudioDeviceConfiguration> separateDirections (const std::vector<AudioDeviceConfiguration>& source)
{
    std::vector<AudioDeviceConfiguration> result;
    for (const auto& configuration : source)
    {
        if (! configuration.hasInput() || ! configuration.hasOutput())
        {
            result.push_back (configuration);
            continue;
        }

        auto input = configuration;
        input.outputDeviceName.clear();
        input.outputChannels.clear();
        result.push_back (input);

        auto output = configuration;
        output.identifier << ":output";
        output.inputDeviceName.clear();
        output.inputChannels.clear();
        result.push_back (output);
    }
    return result;
}

MultiDeviceSettingsComponent::MultiDeviceSettingsComponent (DeviceManager& manager)
    : devices (manager)
{
    addAndMakeVisible (addInputButton);
    addAndMakeVisible (addOutputButton);
    addAndMakeVisible (applyButton);
    addInputButton.onClick = [this] { addPhysicalDevice (true); };
    addOutputButton.onClick = [this] { addPhysicalDevice (false); };
    applyButton.onClick = [this] { applyChanges(); };

    sampleRateLabel.setText ("Sample rate", dontSendNotification);
    sampleRateLabel.attachToComponent (&sampleRateBox, true);
    bufferSizeLabel.setText ("Buffer", dontSendNotification);
    bufferSizeLabel.attachToComponent (&bufferSizeBox, true);
    addAndMakeVisible (sampleRateLabel);
    addAndMakeVisible (bufferSizeLabel);
    addAndMakeVisible (sampleRateBox);
    addAndMakeVisible (bufferSizeBox);

    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, true);
    addAndMakeVisible (viewport);
    devices.addChangeListener (this);
    refreshFromManager();
}

MultiDeviceSettingsComponent::~MultiDeviceSettingsComponent()
{
    devices.removeChangeListener (this);
    content.removeAllChildren();
    rows.clear();
}

void MultiDeviceSettingsComponent::resized()
{
    auto area = getLocalBounds().reduced (4);
    auto buttons = area.removeFromTop (26);
    addInputButton.setBounds (buttons.removeFromLeft (124));
    buttons.removeFromLeft (4);
    addOutputButton.setBounds (buttons.removeFromLeft (116));
    buttons.removeFromLeft (4);
    applyButton.setBounds (buttons.removeFromLeft (70));

    area.removeFromTop (4);
    auto format = area.removeFromTop (24);
    format.removeFromLeft (80);
    sampleRateLabel.setBounds (format.removeFromLeft (76));
    sampleRateBox.setBounds (format.removeFromLeft (100));
    format.removeFromLeft (8);
    bufferSizeLabel.setBounds (format.removeFromLeft (48));
    bufferSizeBox.setBounds (format.removeFromLeft (100));

    area.removeFromTop (4);
    viewport.setBounds (area);
    layoutRows();
}

void MultiDeviceSettingsComponent::layoutRows()
{
    const auto width = jmax (440, viewport.getWidth() - viewport.getScrollBarThickness());
    int y = 0;
    for (auto* row : rows)
    {
        row->setBounds (0, y, width, 60);
        y += 62;
    }
    content.setSize (width, jmax (y, viewport.getHeight()));
}

void MultiDeviceSettingsComponent::refreshFromManager()
{
    configurations = separateDirections (devices.getDeviceConfigurations());
    configurationInputs.clear();
    for (const auto& configuration : configurations)
        configurationInputs.push_back (configuration.hasInput());
    rebuildRows();

    sampleRateBox.clear (dontSendNotification);
    bufferSizeBox.clear (dontSendNotification);
    const auto setup = devices.getAudioDeviceSetup();
    if (auto* device = devices.getCurrentAudioDevice())
    {
        for (const auto rate : device->getAvailableSampleRates())
            sampleRateBox.addItem (String (roundToInt (rate)) + " Hz", roundToInt (rate));
        for (const auto size : device->getAvailableBufferSizes())
            bufferSizeBox.addItem (String (size), size);
        sampleRateBox.setSelectedId (roundToInt (device->getCurrentSampleRate()), dontSendNotification);
        bufferSizeBox.setSelectedId (device->getCurrentBufferSizeSamples(), dontSendNotification);
    }
    if (sampleRateBox.getNumItems() == 0)
        sampleRateBox.addItem (String (roundToInt (setup.sampleRate)) + " Hz", roundToInt (setup.sampleRate));
    if (bufferSizeBox.getNumItems() == 0)
        bufferSizeBox.addItem (String (setup.bufferSize), setup.bufferSize);
    sampleRateBox.setSelectedId (roundToInt (setup.sampleRate), dontSendNotification);
    bufferSizeBox.setSelectedId (setup.bufferSize, dontSendNotification);
}

void MultiDeviceSettingsComponent::rebuildRows()
{
    content.removeAllChildren();
    rows.clear();

    for (auto kind : { DeviceRow::Kind::input, DeviceRow::Kind::output })
    {
        for (size_t index = 0; index < configurations.size(); ++index)
        {
            auto& configuration = configurations[index];
            jassert (configurationInputs.size() == configurations.size());
            const bool matches = configurationInputs[index] == (kind == DeviceRow::Kind::input);
            if (! matches)
                continue;

            const auto rowIndex = rows.size();
            auto* row = rows.add (new DeviceRow (devices, configuration, kind, index));
            row->onChanged = [this, rowIndex] { updateRow (rowIndex); };
            row->onRemove = [this, rowIndex] { removeRow (rowIndex); };
            content.addAndMakeVisible (row);
        }
    }
    layoutRows();
}

void MultiDeviceSettingsComponent::updateRow (int index)
{
    if (isPositiveAndBelow (index, rows.size()))
        rows.getUnchecked (index)->refresh();
}

void MultiDeviceSettingsComponent::removeRow (int index)
{
    if (! isPositiveAndBelow (index, rows.size()))
        return;

    auto* row = rows.getUnchecked (index);
    const auto configurationIndex = row->configurationIndex;
    if (configurationIndex >= configurations.size())
        return;

    auto& configuration = configurations[configurationIndex];
    if (row->kind == DeviceRow::Kind::input)
    {
        configuration.inputDeviceName.clear();
        configuration.inputChannels.clear();
    }
    else
    {
        configuration.outputDeviceName.clear();
        configuration.outputChannels.clear();
    }

    if (! configuration.hasInput() && ! configuration.hasOutput())
    {
        configurations.erase (configurations.begin() + static_cast<std::ptrdiff_t> (configurationIndex));
        configurationInputs.erase (configurationInputs.begin() + static_cast<std::ptrdiff_t> (configurationIndex));
    }
    rebuildRows();
}

void MultiDeviceSettingsComponent::addPhysicalDevice (bool input)
{
    AudioDeviceConfiguration configuration;
    configuration.identifier = Uuid().toString();
    for (auto* type : devices.getAvailableDeviceTypes())
    {
        if (type == nullptr || type->getTypeName() == DeviceManager::multiDeviceTypeName)
            continue;
        type->scanForDevices();
        const auto names = type->getDeviceNames (input);
        if (names.isEmpty())
            continue;

        configuration.typeName = type->getTypeName();
        break;
    }
    if (configuration.typeName.isNotEmpty())
    {
        configurations.push_back (configuration);
        configurationInputs.push_back (input);
        rebuildRows();
    }
}

void MultiDeviceSettingsComponent::applyChanges()
{
    const ScopedValueSetter<bool> guard (applying, true);
    std::vector<AudioDeviceConfiguration> selectedConfigurations;
    for (const auto& configuration : configurations)
        if (configuration.hasInput() || configuration.hasOutput())
            selectedConfigurations.push_back (configuration);
    auto error = devices.setDeviceConfigurations (selectedConfigurations);
    auto setup = devices.getAudioDeviceSetup();
    if (sampleRateBox.getSelectedId() > 0)
        setup.sampleRate = sampleRateBox.getSelectedId();
    if (bufferSizeBox.getSelectedId() > 0)
        setup.bufferSize = bufferSizeBox.getSelectedId();
    const auto formatError = devices.setAudioDeviceSetup (setup, true);
    if (error.isEmpty())
        error = formatError;
    if (error.isNotEmpty())
        AlertWindow::showMessageBoxAsync (AlertWindow::WarningIcon, "Audio device error", error);
    refreshFromManager();
}

void MultiDeviceSettingsComponent::changeListenerCallback (ChangeBroadcaster*)
{
    if (! applying)
        refreshFromManager();
}

} // namespace element
