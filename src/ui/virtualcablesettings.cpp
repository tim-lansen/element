// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui/virtualcablesettings.hpp"

#include <algorithm>

#if defined(JUCE_WINDOWS) && defined(ELEMENT_VIRTUAL_WASAPI)
#include "virtualcable/registration.hpp"
#endif

#if defined(JUCE_WINDOWS) && defined(ELEMENT_VIRTUAL_ASIO)
#include "virtualcable/asioregistration.hpp"
#endif

namespace element {

using namespace juce;

namespace {

#if defined(JUCE_WINDOWS) && (defined(ELEMENT_VIRTUAL_WASAPI) || defined(ELEMENT_VIRTUAL_ASIO))
std::vector<VirtualCableConfiguration> readSystemCables()
{
    std::vector<VirtualCableConfiguration> result;

    #if defined(ELEMENT_VIRTUAL_WASAPI)
    for (const auto& installed : virtualcable::readInstalledCables())
    {
        VirtualCableConfiguration cable;
        cable.identifier = installed.identifier.empty()
                               ? String (virtualcable::guidToString (installed.classId))
                               : String (installed.identifier);
        cable.name = String (installed.name.c_str());
        cable.channels = static_cast<int> (installed.channels);
        cable.backend = VirtualCableBackend::wasapi;
        result.push_back (std::move (cable));
    }
    #endif

    #if defined(ELEMENT_VIRTUAL_ASIO)
    for (const auto& installed : virtualcable::asio::readInstalledCables())
    {
        VirtualCableConfiguration cable;
        cable.identifier = installed.identifier.empty()
                               ? String (virtualcable::asio::guidToString (installed.classId))
                               : String (installed.identifier);
        cable.name = String (installed.name.c_str());
        cable.channels = static_cast<int> (installed.channels);
        cable.backend = VirtualCableBackend::asio;
        result.push_back (std::move (cable));
    }
    #endif

    return result;
}
#endif

} // namespace

class VirtualCableSettingsComponent::CableRow : public Component
{
public:
    CableRow (VirtualCableConfiguration& cableConfiguration, size_t index)
        : cable (cableConfiguration), configurationIndex (index)
    {
        addAndMakeVisible (nameEditor);
        nameEditor.setMultiLine (false);
        nameEditor.setText (cable.name, dontSendNotification);
        nameEditor.onTextChange = [this] { cable.name = nameEditor.getText(); };

        addAndMakeVisible (channelsSlider);
        channelsSlider.setRange (1.0, static_cast<double> (DeviceManager::maxAudioChannels), 1.0);
        channelsSlider.setSliderStyle (Slider::IncDecButtons);
        channelsSlider.setTextBoxStyle (Slider::TextBoxLeft, false, 64, 22);
        channelsSlider.setValue (cable.channels, dontSendNotification);
        channelsSlider.onValueChange = [this] { cable.channels = roundToInt (channelsSlider.getValue()); };

        addAndMakeVisible (backendLabel);
        backendLabel.setText (cable.backend == VirtualCableBackend::asio ? "ASIO" : "WASAPI",
                              dontSendNotification);
        backendLabel.setJustificationType (Justification::centred);

        addAndMakeVisible (removeButton);
        removeButton.setButtonText ("Remove");
        removeButton.onClick = [this] {
            if (onRemove)
                onRemove();
        };
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (4, 3);
        removeButton.setBounds (area.removeFromRight (76));
        area.removeFromRight (6);
        backendLabel.setBounds (area.removeFromRight (58));
        area.removeFromRight (6);
        channelsSlider.setBounds (area.removeFromRight (112));
        area.removeFromRight (6);
        nameEditor.setBounds (area);
    }

    std::function<void()> onRemove;
    const size_t configurationIndex;

private:
    VirtualCableConfiguration& cable;
    TextEditor nameEditor;
    Slider channelsSlider;
    Label backendLabel;
    TextButton removeButton;
};

VirtualCableSettingsComponent::VirtualCableSettingsComponent (DeviceManager& manager)
    : devices (manager)
{
    description.setText ("System ASIO and WASAPI cables. Add their input or output endpoints separately in Audio settings.",
                         dontSendNotification);
    description.setFont (FontOptions (13.0f));
    addAndMakeVisible (description);

    addAsioButton.onClick = [this] { addCable (VirtualCableBackend::asio); };
    addWasapiButton.onClick = [this] { addCable (VirtualCableBackend::wasapi); };
    applyButton.onClick = [this] { applyChanges(); };
    addAndMakeVisible (addAsioButton);
    addAndMakeVisible (addWasapiButton);
    addAndMakeVisible (applyButton);

    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);
    refreshFromManager();
}

VirtualCableSettingsComponent::~VirtualCableSettingsComponent()
{
    content.removeAllChildren();
    rows.clear();
}

void VirtualCableSettingsComponent::resized()
{
    auto area = getLocalBounds().reduced (8);
    description.setBounds (area.removeFromTop (36));
    area.removeFromTop (4);
    auto buttons = area.removeFromTop (26);
    addAsioButton.setBounds (buttons.removeFromLeft (130));
    buttons.removeFromLeft (6);
    addWasapiButton.setBounds (buttons.removeFromLeft (140));
    buttons.removeFromLeft (6);
    applyButton.setBounds (buttons.removeFromLeft (70));
    area.removeFromTop (8);
    viewport.setBounds (area);
    layoutRows();
}

void VirtualCableSettingsComponent::layoutRows()
{
    const auto width = jmax (400, viewport.getWidth() - viewport.getScrollBarThickness());
    int y = 0;
    for (auto* row : rows)
    {
        row->setBounds (0, y, width, 34);
        y += 36;
    }
    content.setSize (width, jmax (y, viewport.getHeight()));
}

void VirtualCableSettingsComponent::refreshFromManager()
{
#if defined(JUCE_WINDOWS) && (defined(ELEMENT_VIRTUAL_WASAPI) || defined(ELEMENT_VIRTUAL_ASIO))
    devices.setVirtualCableConfigurations (readSystemCables());
#endif
    cables = devices.getVirtualCableConfigurations();
    rebuildRows();
}

void VirtualCableSettingsComponent::rebuildRows()
{
    content.removeAllChildren();
    rows.clear();
    for (size_t index = 0; index < cables.size(); ++index)
    {
        const auto rowIndex = rows.size();
        auto* row = rows.add (new CableRow (cables[index], index));
        row->onRemove = [this, rowIndex] { removeRow (rowIndex); };
        content.addAndMakeVisible (row);
    }
    layoutRows();
}

void VirtualCableSettingsComponent::addCable (VirtualCableBackend backend)
{
    VirtualCableConfiguration cable;
    cable.identifier = Uuid().toString();
    cable.name = "Virtual Cable " + String (cables.size() + 1);
    cable.channels = 2;
    cable.backend = backend;
    cables.push_back (cable);
    rebuildRows();
}

void VirtualCableSettingsComponent::removeRow (int index)
{
    if (! isPositiveAndBelow (index, rows.size()))
        return;
    const auto configurationIndex = rows.getUnchecked (index)->configurationIndex;
    if (configurationIndex < cables.size())
        cables.erase (cables.begin() + static_cast<std::ptrdiff_t> (configurationIndex));
    rebuildRows();
}

void VirtualCableSettingsComponent::applyChanges()
{
    StringArray names;
    for (auto& cable : cables)
    {
        cable.name = cable.name.trim();
        cable.channels = jlimit (1, DeviceManager::maxAudioChannels, cable.channels);
        if (cable.name.isEmpty() || names.contains (cable.name, true))
        {
            AlertWindow::showMessageBoxAsync (AlertWindow::WarningIcon,
                                              "Virtual cable error",
                                              cable.name.isEmpty() ? "Virtual cable names cannot be empty"
                                                                   : "Virtual cable names must be unique: " + cable.name);
            return;
        }
        names.add (cable.name);
    }

#if defined(JUCE_WINDOWS) && defined(ELEMENT_VIRTUAL_WASAPI)
    for (const auto& cable : cables)
    {
        if (cable.backend == VirtualCableBackend::wasapi
            && ! virtualcable::guidFromString (cable.identifier.toStdString()).has_value())
        {
            AlertWindow::showMessageBoxAsync (AlertWindow::WarningIcon,
                                              "Virtual WASAPI cable error",
                                              "Invalid virtual cable identifier: " + cable.identifier);
            return;
        }
    }
#endif

#if defined(JUCE_WINDOWS) && defined(ELEMENT_VIRTUAL_ASIO)
    for (const auto& cable : cables)
    {
        if (cable.backend == VirtualCableBackend::asio
            && ! virtualcable::asio::guidFromString (cable.identifier.toStdString()).has_value())
        {
            AlertWindow::showMessageBoxAsync (AlertWindow::WarningIcon,
                                              "Virtual ASIO cable error",
                                              "Invalid virtual cable identifier: " + cable.identifier);
            return;
        }
    }
#endif

#if defined(JUCE_WINDOWS) && (defined(ELEMENT_VIRTUAL_WASAPI) || defined(ELEMENT_VIRTUAL_ASIO))
    const auto directory = File::getSpecialLocation (File::currentExecutableFile)
                               .getParentDirectory()
                               .getFullPathName();
    const auto& previous = devices.getVirtualCableConfigurations();
    for (const auto& cable : previous)
    {
        const auto stillPresent = std::find_if (cables.begin(), cables.end(), [&] (const auto& candidate) {
            return candidate.identifier == cable.identifier && candidate.backend == cable.backend;
        });
        if (stillPresent != cables.end())
            continue;

        if (cable.backend == VirtualCableBackend::asio)
        {
    #if defined(ELEMENT_VIRTUAL_ASIO)
            const auto classId = virtualcable::asio::guidFromString (cable.identifier.toStdString());
            std::string registrationError;
            if (classId.has_value()
                && ! virtualcable::removeAsioCableRegistration (*classId, directory.toWideCharPointer(), &registrationError))
            {
                AlertWindow::showMessageBoxAsync (AlertWindow::WarningIcon,
                                                  "Virtual ASIO cable error",
                                                  cable.name + ": " + String (registrationError));
                return;
            }
    #endif
        }
        else
        {
    #if defined(ELEMENT_VIRTUAL_WASAPI)
            const auto classId = virtualcable::guidFromString (cable.identifier.toStdString());
            std::string registrationError;
            if (classId.has_value()
                && ! virtualcable::removeCableRegistration (*classId, directory.toWideCharPointer(), &registrationError))
            {
                AlertWindow::showMessageBoxAsync (AlertWindow::WarningIcon,
                                                  "Virtual WASAPI cable error",
                                                  cable.name + ": " + String (registrationError));
                return;
            }
    #endif
        }
    }

    for (const auto& cable : cables)
    {
        if (cable.backend == VirtualCableBackend::asio)
        {
    #if defined(ELEMENT_VIRTUAL_ASIO)
            const auto classId = virtualcable::asio::guidFromString (cable.identifier.toStdString());
            virtualcable::asio::AsioCableConfiguration configuration;
            configuration.classId = *classId;
            configuration.identifier = cable.identifier.toStdString();
            configuration.name = cable.name.toWideCharPointer();
            configuration.channels = static_cast<std::uint32_t> (cable.channels);
            std::string registrationError;
            if (! virtualcable::ensureAsioCableRegistered (configuration, directory.toWideCharPointer(), &registrationError))
            {
                AlertWindow::showMessageBoxAsync (AlertWindow::WarningIcon,
                                                  "Virtual ASIO cable error",
                                                  cable.name + ": " + String (registrationError));
                return;
            }
    #endif
        }
        else
        {
    #if defined(ELEMENT_VIRTUAL_WASAPI)
            const auto classId = virtualcable::guidFromString (cable.identifier.toStdString());
            virtualcable::CableConfiguration configuration;
            configuration.classId = *classId;
            configuration.identifier = cable.identifier.toStdString();
            configuration.name = cable.name.toWideCharPointer();
            configuration.channels = static_cast<std::uint32_t> (cable.channels);
            std::string registrationError;
            if (! virtualcable::ensureCableRegistered (configuration, directory.toWideCharPointer(), &registrationError))
            {
                AlertWindow::showMessageBoxAsync (AlertWindow::WarningIcon,
                                                  "Virtual WASAPI cable error",
                                                  cable.name + ": " + String (registrationError));
                return;
            }
    #endif
        }
    }
#endif

    devices.setVirtualCableConfigurations (cables);
    refreshFromManager();
}

} // namespace element
