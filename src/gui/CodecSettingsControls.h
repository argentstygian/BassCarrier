#pragma once

#include "Codec.h"

#include <juce_gui_basics/juce_gui_basics.h>

/** Scheme picker, symbol length and a strength (DPSK, multiband) or cutoff (bass) slider, with the resulting
    bit rate. Used by both tabs: the encode tab sets how to hide the message, the decode tab how to look for
    it, with "Detect automatically" as an extra choice. */
class CodecSettingsControls final : public juce::Component
{
public:
    enum class Purpose { encoding, decoding };

    explicit CodecSettingsControls (Purpose);

    /** Three rows of controls. */
    static constexpr int preferredHeight = 90;

    /** The settings to use. A symbol length left at the scheme's default comes back as 0, so that
        auto-detection gives each scheme its own default (see basscarrier::withDefaults). When detecting
        automatically, the scheme is the one to try first. */
    basscarrier::Settings getSettings() const;

    /** Decoding only: true when "Detect automatically" is chosen. */
    bool isAutoDetect() const;

    /** Shows these settings, for example the ones a file was just encoded with. 0 means the default. */
    void setSettings (basscarrier::Scheme scheme, int symbolLength);

    /** For the bits-per-second readout. */
    void setSampleRate (double rate);

    /** Sets this component's ID to id and its children's to id + ".symbolSlider" and so on. */
    void setIDs (const juce::String& id);

    std::function<void()> onChange;

    void resized() override;

private:
    basscarrier::Scheme shownScheme() const;
    void schemeChanged();
    void updateRate();
    void changed();

    const Purpose purpose;
    juce::Label schemeLabel { {}, "Scheme" }, symbolLabel { {}, "Samples per symbol" };
    juce::Label strengthLabel { {}, "Strength" }, cutoffLabel { {}, "Bass cutoff" }, rateLabel;
    juce::ComboBox schemeBox;
    juce::Slider symbolSlider, strengthSlider, cutoffSlider;
    double sampleRate = 44100.0;
    basscarrier::Scheme previousScheme = basscarrier::Scheme::dpsk;
};
