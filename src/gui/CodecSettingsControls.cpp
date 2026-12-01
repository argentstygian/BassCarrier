#include "CodecSettingsControls.h"

CodecSettingsControls::CodecSettingsControls()
{
    for (auto* label : { &symbolLabel, &cutoffLabel, &rateLabel })
        addAndMakeVisible (label);

    rateLabel.setColour (juce::Label::textColourId, juce::Colour (0xff8a96a8));

    symbolSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    symbolSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 22);
    symbolSlider.setRange (dubstep::minSymbolLength, 22050, 1);
    symbolSlider.setSkewFactorFromMidPoint (dubstep::defaultSymbolLength);
    symbolSlider.setValue (dubstep::defaultSymbolLength, juce::dontSendNotification);
    symbolSlider.setDoubleClickReturnValue (true, dubstep::defaultSymbolLength);
    symbolSlider.setTooltip ("How many samples each bit lasts. Longer is more robust but holds less. "
                             "Decode with the same value you encoded with.");
    symbolSlider.onValueChange = [this]
    {
        updateRate();

        if (onChange)
            onChange();
    };
    addAndMakeVisible (symbolSlider);

    cutoffSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    cutoffSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 22);
    cutoffSlider.setRange (40.0, 300.0, 1.0);
    cutoffSlider.setTextValueSuffix (" Hz");
    cutoffSlider.setValue (dubstep::defaultCutoffHz, juce::dontSendNotification);
    cutoffSlider.setDoubleClickReturnValue (true, dubstep::defaultCutoffHz);
    cutoffSlider.setTooltip ("Everything below this frequency carries the data.");
    cutoffSlider.onValueChange = [this]
    {
        if (onChange)
            onChange();
    };
    addAndMakeVisible (cutoffSlider);

    updateRate();
}

dubstep::Settings CodecSettingsControls::getSettings() const
{
    return { (int) symbolSlider.getValue(), cutoffSlider.getValue() };
}

void CodecSettingsControls::setSymbolLength (int samples)
{
    symbolSlider.setValue (samples, juce::sendNotificationSync);
}

void CodecSettingsControls::setSampleRate (double rate)
{
    sampleRate = rate;
    updateRate();
}

void CodecSettingsControls::updateRate()
{
    const auto bitsPerSecond = sampleRate / symbolSlider.getValue();
    rateLabel.setText (juce::String::fromUTF8 ("\xe2\x89\x88 ") + juce::String (bitsPerSecond, 1) + " bits/s at "
                           + juce::String ((int) sampleRate) + " Hz",
                       juce::dontSendNotification);
}

void CodecSettingsControls::resized()
{
    auto area = getLocalBounds();
    constexpr int labelWidth = 120, rowHeight = 26, gap = 6;

    auto row = area.removeFromTop (rowHeight);
    symbolLabel.setBounds (row.removeFromLeft (labelWidth));
    rateLabel.setBounds (row.removeFromRight (190));
    symbolSlider.setBounds (row.withTrimmedRight (gap));

    area.removeFromTop (gap);
    row = area.removeFromTop (rowHeight);
    cutoffLabel.setBounds (row.removeFromLeft (labelWidth));
    cutoffSlider.setBounds (row.withTrimmedRight (190 + gap));
}
