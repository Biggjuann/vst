#include "PluginProcessor.h"

#include "PerformancePanel.h"
#include "ui/KnobPanelEditor.h"
#include "ui/ParamHelpers.h"

using namespace flux;

FluxProcessor::FluxProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createParameterLayout())
{
    formats.registerBasicFormats();
}

juce::AudioProcessorValueTreeState::ParameterLayout FluxProcessor::createParameterLayout()
{
    using namespace sparams;
    juce::AudioProcessorValueTreeState::ParameterLayout l;
    auto boolParam = [] (const char* id, const char* name, bool def)
    {
        return std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id, 1 }, name, def);
    };
    auto bipolar = [] (const char* id, const char* name)
    {
        return makeFloat (id, name, -1.0f, 1.0f, 0.0f, bipolarPercent());
    };

    // Scene
    l.add (makeChoice ("scene_type", "Scene FX", SceneFx::typeNames(), 0));
    l.add (makeFloat ("scene_amount", "Scene Amount", 0.0f, 1.0f, 0.5f, percent()));
    l.add (makeFloat ("scene_sub1", "Scene Echo", 0.0f, 1.0f, 0.5f, percent()));
    l.add (bipolar ("scene_sub2", "Scene Mod/Reso"));

    // Isolate
    l.add (makeChoice ("iso_mode", "Isolate Mode", IsolateFx::modeNames(), 0));
    l.add (bipolar ("iso_low", "Low"));
    l.add (bipolar ("iso_mid", "Mid"));
    l.add (bipolar ("iso_hi", "Hi"));
    l.add (makeChoice ("iso_xlow", "Low/Mid Split", IsolateFx::lowXoverNames(), 1));
    l.add (makeChoice ("iso_xhi", "Mid/Hi Split", IsolateFx::highXoverNames(), 1));

    // Beat Pad
    juce::StringArray divisions;
    for (auto& d : padDivisions())
        divisions.add (d.first);
    l.add (makeChoice ("pad_sound", "Pad Sound", BeatPadFx::soundNames(), 0));
    for (auto [id, name, def] : { std::tuple { "pad1", "Pad 1", 8 }, std::tuple { "pad2", "Pad 2", 6 },
                                  std::tuple { "pad3", "Pad 3", 4 }, std::tuple { "pad4", "Pad 4", 2 } })
    {
        l.add (boolParam (id, name, false));
        l.add (makeChoice (juce::String (id) + "_div", juce::String (name) + " Beat", divisions, def));
    }
    l.add (makeFloat ("pad_level", "Pad Level", -24.0f, 6.0f, -3.0f, decibels()));
    l.add (makeFloat ("pad_pitch", "Pad Pitch", -12.0f, 12.0f, 0.0f, semitones()));
    l.add (makeChoice ("pad_decay", "Pad Decay", BeatPadFx::decayNames(), 1));
    l.add (makeChoice ("pad_rollmode", "Roll Mode", BeatPadFx::rollModeNames(), 0));

    // Release
    l.add (makeChoice ("rel_type", "Release FX", ReleaseFx::typeNames(), 0));
    l.add (makeChoice ("rel_length", "Release Beats", ReleaseFx::lengthNames(), 3));
    l.add (boolParam ("rel_lever", "Release", false));
    l.add (boolParam ("rel_keep_scene", "Keep Scene", false));
    l.add (boolParam ("rel_keep_isolate", "Keep Isolate", false));
    l.add (boolParam ("rel_keep_pad", "Keep Pads", false));

    // Global
    l.add (boolParam ("quantize", "Quantize", true));
    l.add (makeFloat ("bpm", "BPM (no host)", 60.0f, 200.0f, 125.0f,
                      Attr().withStringFromValueFunction ([] (float v, int) { return juce::String (v, 1) + " BPM"; })));
    return l;
}

bool FluxProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
        && layouts.getMainInputChannelSet() == juce::AudioChannelSet::stereo();
}

void FluxProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    sr = sampleRate;
    scene.prepare (sampleRate, samplesPerBlock);
    isolate.prepare (sampleRate, samplesPerBlock);
    pads.prepare (sampleRate);
    release.prepare (sampleRate);
    internalPpq = 0.0;
    if (! loadedSamples.empty())
        pads.setSample (loadedSamples.back(), loadedSamples.back()->getNumSamples() > 0 ? sampleRateOfLoaded : sampleRate);
}

void FluxProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    midi.clear();
    const int n = buffer.getNumSamples();
    if (n <= 0 || buffer.getNumChannels() < 2)
        return;

    // ---- Clock: Ableton's beat grid when it's playing, otherwise a free-running one ----
    Clock clock;
    clock.bpm = param ("bpm");
    bool hostPlaying = false;
    if (auto* host = getPlayHead())
        if (const auto pos = host->getPosition())
        {
            if (pos->getBpm().hasValue())
                clock.bpm = *pos->getBpm();
            if (pos->getIsPlaying() && pos->getPpqPosition().hasValue())
            {
                hostPlaying = true;
                clock.ppq = *pos->getPpqPosition();
            }
        }
    clock.samplesPerBeat = sr * 60.0 / juce::jlimit (20.0, 400.0, clock.bpm);
    if (! hostPlaying)
        clock.ppq = internalPpq;
    internalPpq = clock.ppq + n / clock.samplesPerBeat;
    uiBeat.store (clock.ppq);

    auto* left = buffer.getWritePointer (0);
    auto* right = buffer.getWritePointer (1);

    // ---- Beat Pad ----
    BeatPadFx::Settings ps;
    ps.sound = (int) param ("pad_sound");
    const char* padIds[] = { "pad1", "pad2", "pad3", "pad4" };
    for (int i = 3; i >= 0; --i) // lowest-numbered held pad wins
        if (param (padIds[i]) > 0.5f)
        {
            ps.heldPad = i;
            ps.division = padDivisions()[(size_t) param ((juce::String (padIds[i]) + "_div").toRawUTF8())].second;
        }
    ps.pitch = param ("pad_pitch");
    ps.levelDb = param ("pad_level");
    ps.decay = (int) param ("pad_decay");
    ps.rollMode = (int) param ("pad_rollmode");
    ps.quantize = param ("quantize") > 0.5f;
    pads.process (left, right, n, clock, ps);

    // ---- Isolate ----
    isolate.setParameters ((int) param ("iso_mode"), param ("iso_low"), param ("iso_mid"), param ("iso_hi"),
                           (int) param ("iso_xlow"), (int) param ("iso_xhi"));
    isolate.process (left, right, n, clock);

    // ---- Scene ----
    scene.setParameters ((int) param ("scene_type"), param ("scene_amount"), param ("scene_sub1"), param ("scene_sub2"));
    scene.process (left, right, n, clock);

    // ---- Release ----
    const bool lever = param ("rel_lever") > 0.5f;
    release.process (left, right, n, clock, lever, (int) param ("rel_type"), (int) param ("rel_length"));
    if (leverWasDown && ! lever)
        triggerAsyncUpdate();
    leverWasDown = lever;

    for (int ch = 2; ch < buffer.getNumChannels(); ++ch)
        buffer.clear (ch, 0, n);
}

void FluxProcessor::handleAsyncUpdate()
{
    // Release lever let go: drop back to the clean track (unless a section is set to Keep).
    auto set = [this] (const char* id, float value)
    {
        if (auto* p = apvts.getParameter (id))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 (value));
            p->endChangeGesture();
        }
    };
    if (param ("rel_keep_scene") < 0.5f)
        set ("scene_type", 0.0f);
    if (param ("rel_keep_isolate") < 0.5f)
        for (auto id : { "iso_low", "iso_mid", "iso_hi" })
            set (id, 0.0f);
    if (param ("rel_keep_pad") < 0.5f)
        for (auto id : { "pad1", "pad2", "pad3", "pad4" })
            set (id, 0.0f);
}

bool FluxProcessor::loadSample (const juce::File& file)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
        return false;
    const int length = (int) std::min<juce::int64> (reader->lengthInSamples, (juce::int64) (reader->sampleRate * 16.0)); // 16 s max
    auto buffer = std::make_shared<BeatPadFx::SampleBuffer> ((int) juce::jmin (2u, reader->numChannels), length);
    reader->read (buffer.get(), 0, length, 0, true, buffer->getNumChannels() > 1);
    sampleRateOfLoaded = reader->sampleRate;
    loadedSamples.push_back (buffer);
    pads.setSample (buffer, reader->sampleRate);
    samplePath = file.getFullPathName();
    return true;
}

juce::AudioProcessorEditor* FluxProcessor::createEditor()
{
    using namespace sui;
    std::vector<Row> rows {
        { { "Scene FX",  { "scene_type", "scene_amount", "scene_sub1", "scene_sub2" } },
          { "Isolate FX", { "iso_mode", "iso_low", "iso_mid", "iso_hi", "iso_xlow", "iso_xhi" } },
          { "Sync",      { "quantize", "bpm" } } },
        { { "Beat Pad",  { "pad_sound", "pad_level", "pad_pitch", "pad_decay", "pad_rollmode",
                           "pad1_div", "pad2_div", "pad3_div", "pad4_div" } },
          { "Release FX", { "rel_type", "rel_length", "rel_keep_scene", "rel_keep_isolate", "rel_keep_pad" } } },
    };
    EditorExtras extras;
    auto panel = std::make_unique<PerformancePanel> (*this);
    extras.footerHeight = PerformancePanel::preferredHeight;
    extras.footerMinWidth = PerformancePanel::minimumWidth;
    extras.footer = std::move (panel);
    return new KnobPanelEditor (*this, apvts, "FLUX  /  performance FX", std::move (rows), juce::Colour (0xff36c2ff), std::move (extras));
}

void FluxProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("samplePath", samplePath, nullptr);
    // Momentary controls never come back "held" when a set is reopened.
    if (auto xml = state.createXml())
    {
        for (auto* p : xml->getChildIterator())
        {
            const auto id = p->getStringAttribute ("id");
            if (id == "rel_lever" || id.matchesWildcard ("pad?", false))
                p->setAttribute ("value", 0.0);
        }
        copyXmlToBinary (*xml, destData);
    }
}

void FluxProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
        {
            auto state = juce::ValueTree::fromXml (*xml);
            apvts.replaceState (state);
            const juce::File file (state["samplePath"].toString());
            if (file.existsAsFile())
                loadSample (file);
        }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new FluxProcessor();
}
