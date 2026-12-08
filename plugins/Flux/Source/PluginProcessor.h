#pragma once

#include <juce_audio_utils/juce_audio_utils.h>

#include "BeatPadFx.h"
#include "IsolateFx.h"
#include "ReleaseFx.h"
#include "SceneFx.h"

/**
    Flux: a beat-synced performance effect for the master bus, in the spirit of DJ "remix
    station" boxes. Signal flow:  BEAT PAD -> ISOLATE -> SCENE -> RELEASE.
    Zero latency, and bit-exact pass-through whenever nothing is engaged.
*/
class FluxProcessor final : public juce::AudioProcessor, private juce::AsyncUpdater
{
public:
    FluxProcessor();
    ~FluxProcessor() override { cancelPendingUpdate(); }

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 10.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    /** Load a WAV/AIFF for the Beat Pad sampler (message thread). */
    bool loadSample (const juce::File& file);
    juce::String getSampleName() const { return samplePath.isEmpty() ? juce::String() : juce::File (samplePath).getFileName(); }

    /** Beat position for the UI (pads flash on the beat). */
    std::atomic<double> uiBeat { 0.0 };

    juce::AudioProcessorValueTreeState apvts;

private:
    void handleAsyncUpdate() override; // clears sections after the Release lever is let go
    float param (const char* id) const { return apvts.getRawParameterValue (id)->load(); }

    flux::BeatPadFx pads;
    flux::IsolateFx isolate;
    flux::SceneFx scene;
    flux::ReleaseFx release;

    double sr = 48000.0, internalPpq = 0.0;
    bool leverWasDown = false;

    std::vector<std::shared_ptr<flux::BeatPadFx::SampleBuffer>> loadedSamples; // keeps old buffers alive
    juce::String samplePath;
    double sampleRateOfLoaded = 48000.0;
    juce::AudioFormatManager formats;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FluxProcessor)
};
