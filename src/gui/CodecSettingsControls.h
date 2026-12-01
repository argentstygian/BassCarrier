#pragma once

#include "DubstepCodec.h"

#include <juce_gui_basics/juce_gui_basics.h>

/** Symbol length and cutoff sliders, with the resulting bit rate. Used by both the encode and decode tabs. */
class CodecSettingsControls final : public juce::Component
{
public:
    CodecSettingsControls();

    dubstep::Settings getSettings() const;
    void setSymbolLength (int samples);

    /** For the bits-per-second readout. */
    void setSampleRate (double rate);

    std::function<void()> onChange;

    void resized() override;

private:
    void updateRate();

    juce::Label symbolLabel { {}, "Samples per bit" }, cutoffLabel { {}, "Bass cutoff" }, rateLabel;
    juce::Slider symbolSlider, cutoffSlider;
    double sampleRate = 44100.0;
};
