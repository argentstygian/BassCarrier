#include "CodecSettingsControls.h"

namespace
{
    // Combo box ids. Detect is only offered on the decode tab.
    constexpr int detectId = 1, dpskId = 2, multibandId = 3, bassId = 4;

    int idFor (basscarrier::Scheme scheme)
    {
        switch (scheme)
        {
            case basscarrier::Scheme::multiband: return multibandId;
            case basscarrier::Scheme::bass:      return bassId;
            case basscarrier::Scheme::dpsk:      break;
        }

        return dpskId;
    }
}

CodecSettingsControls::CodecSettingsControls (Purpose p) : purpose (p)
{
    for (auto* label : { &schemeLabel, &symbolLabel, &strengthLabel, &cutoffLabel, &rateLabel })
        addAndMakeVisible (label);

    rateLabel.setColour (juce::Label::textColourId, juce::Colour (0xff8a96a8));

    if (purpose == Purpose::decoding)
        schemeBox.addItem ("Detect automatically", detectId);

    schemeBox.addItem ("DPSK (recommended)", dpskId);
    schemeBox.addItem ("Multiband", multibandId);
    schemeBox.addItem ("Classic bass flip", bassId);
    schemeBox.setSelectedId (purpose == Purpose::decoding ? detectId : dpskId, juce::dontSendNotification);
    schemeBox.setTooltip ("DPSK nudges the phase of the track's own 50-240 Hz content from one half-second to the next: "
                          "barely audible, and it survives filters, lossy codecs and small speed changes. "
                          "Multiband adds quiet noise-like carriers in four bass bands. "
                          "Classic bass flips the sign of the whole bassline, as the original tool did: robust "
                          "to noise but clearly audible.");
    schemeBox.onChange = [this] { schemeChanged(); };
    addAndMakeVisible (schemeBox);

    symbolSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    symbolSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 22);
    symbolSlider.setRange (basscarrier::minSymbolLength, 65536, 1);
    symbolSlider.setSkewFactorFromMidPoint (11025);
    symbolSlider.setValue (basscarrier::schemeDefaultSymbolLength (basscarrier::Scheme::dpsk), juce::dontSendNotification);
    symbolSlider.setTooltip ("How many samples each symbol lasts (4 bits for DPSK and multiband, 1 for classic bass). "
                             "Longer is more robust and quieter but holds less. Decode with the value you encoded with; "
                             "double-click for the scheme's default.");
    symbolSlider.onValueChange = [this] { changed(); };
    addAndMakeVisible (symbolSlider);

    strengthSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    strengthSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 22);
    strengthSlider.setRange (-40.0, 0.0, 1.0);
    strengthSlider.setTextValueSuffix (" dB");
    strengthSlider.setValue (basscarrier::schemeDefaultStrengthDb (basscarrier::Scheme::dpsk), juce::dontSendNotification);
    strengthSlider.setDoubleClickReturnValue (true, basscarrier::schemeDefaultStrengthDb (basscarrier::Scheme::dpsk));
    strengthSlider.setTooltip ("How hard to push. Higher survives noise and lossy codecs better; lower changes the "
                               "track less. -10 dB is the tested default, -20 dB is quieter still.");
    strengthSlider.onValueChange = [this] { changed(); };
    addChildComponent (strengthSlider);
    addChildComponent (strengthLabel);

    cutoffSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    cutoffSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 22);
    cutoffSlider.setRange (40.0, 300.0, 1.0);
    cutoffSlider.setTextValueSuffix (" Hz");
    cutoffSlider.setValue (basscarrier::defaultCutoffHz, juce::dontSendNotification);
    cutoffSlider.setDoubleClickReturnValue (true, basscarrier::defaultCutoffHz);
    cutoffSlider.setTooltip ("Everything below this frequency carries the data.");
    cutoffSlider.onValueChange = [this] { changed(); };
    addChildComponent (cutoffSlider);
    addChildComponent (cutoffLabel);

    schemeChanged();
}

basscarrier::Scheme CodecSettingsControls::shownScheme() const
{
    switch (schemeBox.getSelectedId())
    {
        case multibandId: return basscarrier::Scheme::multiband;
        case bassId:      return basscarrier::Scheme::bass;
        default:          return basscarrier::Scheme::dpsk;  // DPSK, or the first one auto-detection tries.
    }
}

bool CodecSettingsControls::isAutoDetect() const
{
    return schemeBox.getSelectedId() == detectId;
}

basscarrier::Settings CodecSettingsControls::getSettings() const
{
    basscarrier::Settings settings;
    settings.scheme = shownScheme();
    settings.cutoffHz = cutoffSlider.getValue();

    const auto symbolLength = (int) symbolSlider.getValue();
    settings.symbolLength = symbolLength == basscarrier::schemeDefaultSymbolLength (settings.scheme) ? 0 : symbolLength;

    if (purpose == Purpose::encoding && settings.scheme != basscarrier::Scheme::bass)
        settings.strengthDb = strengthSlider.getValue();

    return settings;
}

void CodecSettingsControls::setSettings (basscarrier::Scheme scheme, int symbolLength)
{
    schemeBox.setSelectedId (idFor (scheme), juce::sendNotificationSync);

    if (symbolLength > 0)
        symbolSlider.setValue (symbolLength, juce::sendNotificationSync);
}

void CodecSettingsControls::setSampleRate (double rate)
{
    sampleRate = rate;
    updateRate();
}

void CodecSettingsControls::schemeChanged()
{
    const auto scheme = shownScheme();
    const auto newDefault = basscarrier::schemeDefaultSymbolLength (scheme);

    // Follow the scheme's default unless the length had been set to something else on purpose.
    if ((int) symbolSlider.getValue() == basscarrier::schemeDefaultSymbolLength (previousScheme))
        symbolSlider.setValue (newDefault, juce::dontSendNotification);

    symbolSlider.setDoubleClickReturnValue (true, newDefault);
    previousScheme = scheme;

    const auto bass = scheme == basscarrier::Scheme::bass && ! isAutoDetect();
    const auto showStrength = purpose == Purpose::encoding && ! bass;
    strengthLabel.setVisible (showStrength);
    strengthSlider.setVisible (showStrength);
    cutoffLabel.setVisible (bass);
    cutoffSlider.setVisible (bass);

    changed();
}

void CodecSettingsControls::changed()
{
    updateRate();

    if (onChange)
        onChange();
}

void CodecSettingsControls::setIDs (const juce::String& id)
{
    setComponentID (id);
    schemeLabel.setComponentID (id + ".schemeLabel");
    schemeBox.setComponentID (id + ".schemeBox");
    symbolLabel.setComponentID (id + ".symbolLabel");
    symbolSlider.setComponentID (id + ".symbolSlider");
    rateLabel.setComponentID (id + ".rateLabel");
    strengthLabel.setComponentID (id + ".strengthLabel");
    strengthSlider.setComponentID (id + ".strengthSlider");
    cutoffLabel.setComponentID (id + ".cutoffLabel");
    cutoffSlider.setComponentID (id + ".cutoffSlider");
}

void CodecSettingsControls::updateRate()
{
    const auto bitsPerSecond = sampleRate / symbolSlider.getValue() * basscarrier::bitsPerSymbol (shownScheme());
    rateLabel.setText (juce::String::fromUTF8 ("\xe2\x89\x88 ") + juce::String (bitsPerSecond, 1) + " bits/s at "
                           + juce::String ((int) sampleRate) + " Hz",
                       juce::dontSendNotification);
}

void CodecSettingsControls::resized()
{
    auto area = getLocalBounds();
    constexpr int labelWidth = 140, rowHeight = 26, gap = 6, rateWidth = 190;

    auto row = area.removeFromTop (rowHeight);
    schemeLabel.setBounds (row.removeFromLeft (labelWidth));
    rateLabel.setBounds (row.removeFromRight (rateWidth));
    schemeBox.setBounds (row.removeFromLeft (std::min (row.getWidth() - gap, 240)));

    area.removeFromTop (gap);
    row = area.removeFromTop (rowHeight);
    symbolLabel.setBounds (row.removeFromLeft (labelWidth));
    symbolSlider.setBounds (row.withTrimmedRight (rateWidth + gap));

    area.removeFromTop (gap);
    row = area.removeFromTop (rowHeight);
    const auto labelArea = row.removeFromLeft (labelWidth);
    const auto sliderArea = row.withTrimmedRight (rateWidth + gap);
    strengthLabel.setBounds (labelArea);
    cutoffLabel.setBounds (labelArea);
    strengthSlider.setBounds (sliderArea);
    cutoffSlider.setBounds (sliderArea);
}
