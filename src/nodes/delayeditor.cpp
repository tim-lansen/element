// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "nodes/delay.hpp"

namespace element {

class DelayProcessorEditor : public AudioProcessorEditor
{
public:
    explicit DelayProcessorEditor (DelayProcessor& processor)
        : AudioProcessorEditor (processor)
    {
        delayLabel.setText ("Delay", dontSendNotification);
        delayLabel.setJustificationType (Justification::centredRight);
        delayLabel.attachToComponent (&delaySlider, true);

        delaySlider.setSliderStyle (Slider::LinearHorizontal);
        delaySlider.setRange (0.0, DelayProcessor::maxDelayMs, 1.0);
        delaySlider.setTextBoxStyle (Slider::TextBoxRight, false, 90, 24);
        delaySlider.setNumDecimalPlacesToDisplay (0);

        addAndMakeVisible (delayLabel);
        addAndMakeVisible (delaySlider);

        if (auto* const parameter = dynamic_cast<AudioParameterFloat*> (processor.getParameters()[0]))
            attachment = std::make_unique<SliderParameterAttachment> (*parameter, delaySlider);

        delaySlider.valueFromTextFunction = [] (const String& text) {
            return text.getDoubleValue();
        };
        delaySlider.textFromValueFunction = [] (double value) {
            return String (roundToInt (value)) + " ms";
        };

        setSize (420, 80);
    }

    void resized() override
    {
        delaySlider.setBounds (86, 24, jmax (100, getWidth() - 106), 32);
    }

private:
    Label delayLabel;
    Slider delaySlider;
    std::unique_ptr<SliderParameterAttachment> attachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DelayProcessorEditor)
};

AudioProcessorEditor* DelayProcessor::createEditor()
{
    return new DelayProcessorEditor (*this);
}

} // namespace element
