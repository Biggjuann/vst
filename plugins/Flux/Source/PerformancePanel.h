#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "PluginProcessor.h"

/**
    A pad bound to a parameter. Two behaviours:
      - momentary (pads, Release): on while the mouse is held. Right-click latches it on/off.
      - choice selector (Scene FX buttons): click selects that choice, click again turns it off.
    It reads the parameter back, so MIDI-mapped hardware lights it up too.
*/
class PerformancePad : public juce::Component, private juce::Timer
{
public:
    PerformancePad (juce::RangedAudioParameter& p, juce::Colour c, int choiceIndex = -1)
        : param (p), colour (c), choice (choiceIndex)
    {
        startTimerHz (30);
    }

    std::function<juce::String()> label;
    std::function<juce::String()> sublabel;

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (3.0f);
        const bool on = isOn();
        g.setColour (on ? colour : juce::Colour (0xff23272e));
        g.fillRoundedRectangle (r, 6.0f);
        if (on)
        {
            g.setColour (colour.withAlpha (0.35f));
            g.drawRoundedRectangle (r.expanded (2.0f), 8.0f, 3.0f);
        }
        g.setColour (colour.withAlpha (on ? 1.0f : 0.5f));
        g.drawRoundedRectangle (r, 6.0f, 1.0f);

        g.setColour (on ? juce::Colours::black : juce::Colours::white.withAlpha (0.9f));
        auto text = r.toNearestInt();
        if (sublabel != nullptr)
        {
            g.setFont (juce::FontOptions (11.0f));
            g.drawText (sublabel(), text.removeFromBottom (text.getHeight() / 3), juce::Justification::centred);
        }
        g.setFont (juce::FontOptions (latched ? 13.0f : 14.0f, juce::Font::bold));
        g.drawText ((label ? label() : juce::String()) + (latched ? juce::String::fromUTF8 (" \xe2\x80\xa2") : juce::String()),
                    text, juce::Justification::centred);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (choice >= 0)
        {
            // Selector: pick this effect, or turn it off if it's already on.
            set (isOn() ? 0.0f : (float) choice);
            return;
        }
        if (e.mods.isPopupMenu())
        {
            latched = ! latched;
            set (latched ? 1.0f : 0.0f);
            return;
        }
        latched = false;
        param.beginChangeGesture();
        param.setValueNotifyingHost (1.0f);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (choice >= 0 || e.mods.isPopupMenu() || latched)
            return;
        param.setValueNotifyingHost (0.0f);
        param.endChangeGesture();
    }

private:
    bool isOn() const
    {
        const float v = param.convertFrom0to1 (param.getValue());
        return choice >= 0 ? juce::roundToInt (v) == choice : v > 0.5f;
    }

    void set (float value)
    {
        param.beginChangeGesture();
        param.setValueNotifyingHost (param.convertTo0to1 (value));
        param.endChangeGesture();
    }

    void timerCallback() override
    {
        const bool on = isOn();
        if (! on) latched = false;
        if (on != wasOn) { wasOn = on; repaint(); }
    }

    juce::RangedAudioParameter& param;
    juce::Colour colour;
    int choice;
    bool latched = false, wasOn = false;
};

/** The hands-on part: Scene FX buttons, the four beat pads, sampler loading and the Release lever. */
class PerformancePanel : public juce::Component, private juce::Timer
{
public:
    static constexpr int preferredHeight = 190;
    static constexpr int minimumWidth = 1100;

    explicit PerformancePanel (FluxProcessor& p) : proc (p)
    {
        auto& s = proc.apvts;
        const juce::Colour build (0xff36c2ff), breakdown (0xffff6b8b), pad (0xffffc145), rel (0xffb6ff5c);

        // Scene FX: build-ups on top, break-downs below (choice indices match SceneFx::Type).
        auto* sceneParam = s.getParameter ("scene_type");
        const auto names = flux::SceneFx::typeNames();
        for (int t = 1; t < names.size(); ++t)
        {
            auto* b = sceneButtons.add (new PerformancePad (*sceneParam, t <= 5 ? build : breakdown, t));
            b->label = [n = names[t]] { return n; };
            addAndMakeVisible (b);
        }

        // Beat pads
        const char* padIds[] = { "pad1", "pad2", "pad3", "pad4" };
        for (int i = 0; i < 4; ++i)
        {
            auto* b = beatPads.add (new PerformancePad (*s.getParameter (padIds[i]), pad));
            auto* div = s.getParameter (juce::String (padIds[i]) + "_div");
            auto* sound = s.getParameter ("pad_sound");
            b->label = [div] { return div->getCurrentValueAsText() + (div->getCurrentValueAsText().contains ("/") ? "" : " beat"); };
            b->sublabel = [sound] { return sound->getCurrentValueAsText(); };
            addAndMakeVisible (b);
        }

        releasePad = std::make_unique<PerformancePad> (*s.getParameter ("rel_lever"), rel);
        auto* relType = s.getParameter ("rel_type");
        auto* relLen = s.getParameter ("rel_length");
        releasePad->label = [] { return juce::String ("RELEASE"); };
        releasePad->sublabel = [relType, relLen] { return relType->getCurrentValueAsText() + " / " + relLen->getCurrentValueAsText() + " beat"; };
        addAndMakeVisible (*releasePad);

        sampleButton.onClick = [this] { chooseSample(); };
        sampleButton.setTooltip ("Load a WAV/AIFF for the Sampler pad sound (up to 16 s)");
        addAndMakeVisible (sampleButton);

        startTimerHz (10);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (juce::Colour (0xff181b20));
        g.fillRoundedRectangle (getLocalBounds().toFloat(), 8.0f);
        g.setColour (juce::Colour (0xff36c2ff).withAlpha (0.22f));
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 8.0f, 1.0f);

        g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        g.setColour (juce::Colour (0xff36c2ff));
        g.drawText ("BUILD UP", sceneArea.getX(), 6, 120, 16, juce::Justification::centredLeft);
        g.setColour (juce::Colour (0xffff6b8b));
        g.drawText ("BREAK DOWN", sceneArea.getX(), sceneArea.getCentreY() + 2, 120, 16, juce::Justification::centredLeft);
        g.setColour (juce::Colour (0xffffc145));
        g.drawText ("BEAT PADS  (hold - right-click to latch)", padArea.getX(), 6, 300, 16, juce::Justification::centredLeft);
        g.setColour (juce::Colour (0xffb6ff5c));
        g.drawText ("RELEASE", releaseArea.getX(), 6, 120, 16, juce::Justification::centredLeft);

        // Beat lights: one per beat of the bar
        const double beat = proc.uiBeat.load();
        const int current = (int) std::floor (std::fmod (beat, 4.0) + 4.0) % 4;
        for (int i = 0; i < 4; ++i)
        {
            g.setColour (i == current ? juce::Colours::white : juce::Colours::white.withAlpha (0.15f));
            g.fillEllipse ((float) (releaseArea.getRight() - 70 + i * 16), 9.0f, 9.0f, 9.0f);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10, 8);
        const int w = r.getWidth();
        sceneArea = r.removeFromLeft ((int) (w * 0.5));
        r.removeFromLeft (14);
        releaseArea = r.removeFromRight (170);
        r.removeFromRight (14);
        padArea = r;

        // Scene buttons: 2 rows of 5 under their labels
        auto top = sceneArea.withTrimmedTop (20).withHeight ((sceneArea.getHeight() - 40) / 2);
        auto bottom = top.translated (0, top.getHeight() + 20);
        for (int i = 0; i < 5; ++i)
        {
            const int bw = top.getWidth() / 5;
            sceneButtons[i]->setBounds (top.getX() + i * bw, top.getY(), bw, top.getHeight());
            sceneButtons[i + 5]->setBounds (bottom.getX() + i * bw, bottom.getY(), bw, bottom.getHeight());
        }

        auto pads = padArea.withTrimmedTop (20);
        sampleButton.setBounds (pads.removeFromBottom (26).removeFromLeft (180));
        pads.removeFromBottom (6);
        const int pw = pads.getWidth() / 4;
        for (int i = 0; i < 4; ++i)
            beatPads[i]->setBounds (pads.getX() + i * pw, pads.getY(), pw, pads.getHeight());

        releasePad->setBounds (releaseArea.withTrimmedTop (20));
    }

private:
    void chooseSample()
    {
        chooser = std::make_unique<juce::FileChooser> ("Load a sample for the Beat Pads",
                                                       juce::File::getSpecialLocation (juce::File::userMusicDirectory), "*.wav;*.aif;*.aiff;*.flac");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  const auto f = fc.getResult();
                                  if (f.existsAsFile() && proc.loadSample (f))
                                      if (auto* sound = proc.apvts.getParameter ("pad_sound"))
                                          sound->setValueNotifyingHost (sound->convertTo0to1 ((float) flux::BeatPadFx::Sampler));
                              });
    }

    void timerCallback() override
    {
        const auto name = proc.getSampleName();
        sampleButton.setButtonText (name.isEmpty() ? juce::String ("Load sample...") : "Sample: " + name);
        for (auto* p : beatPads) p->repaint();
        releasePad->repaint();
        repaint (releaseArea.getRight() - 70, 0, 70, 22);
    }

    FluxProcessor& proc;
    juce::OwnedArray<PerformancePad> sceneButtons, beatPads;
    std::unique_ptr<PerformancePad> releasePad;
    juce::TextButton sampleButton { "Load sample..." };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> sceneArea, padArea, releaseArea;
};
