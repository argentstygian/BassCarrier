#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <type_traits>

/** Runs work() on the pool, then done(result) on the message thread, but only if owner still exists. */
template <typename Work, typename Done>
void runInBackground (juce::ThreadPool& pool, juce::Component* owner, Work work, Done done)
{
    using Result = std::invoke_result_t<Work&>;

    pool.addJob ([safeOwner = juce::Component::SafePointer<juce::Component> (owner), work, done]() mutable
    {
        auto result = std::make_shared<Result> (work());

        juce::MessageManager::callAsync ([safeOwner, result, done]() mutable
        {
            if (safeOwner != nullptr)
                done (*result);
        });
    });
}

/** Status line text and colour. The label wraps onto as many lines as its height allows instead of squashing the text. */
inline void setStatus (juce::Label& label, const juce::String& text, bool isError = false)
{
    label.setMinimumHorizontalScale (1.0f);
    label.setText (text, juce::dontSendNotification);
    label.setColour (juce::Label::textColourId, isError ? juce::Colour (0xffff7b6b) : juce::Colour (0xffb8c4d6));
}
