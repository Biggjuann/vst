#pragma once

#include "BeatRepeat.h"
#include "Kit909.h"

#include <memory>

/**
    BEAT PAD: four hold-to-play pads, each set to a beat length (1/32 beat ... 8 beats).
    While a pad is held, the chosen SOUND repeats on that beat grid on top of the music:
      Kick, Snare, Clap, Hi-Hat - synthesized drum hits (shared with Nona)
      Sampler                   - your own WAV, one-shot per hit
      Roll                      - beat-repeat of the music itself (Roll, or Divide Roll which
                                  halves on every repeat)
    Pitch bends the hits / sample / roll by +-12 semitones. With Quantize on, the first
    hit waits for the next grid line; otherwise it fires immediately.
*/
namespace flux
{
class BeatPadFx
{
public:
    enum Sound { Kick = 0, Snare, Clap, HiHat, Sampler, Roll };
    static juce::StringArray soundNames() { return { "Kick", "Snare", "Clap", "Hi-Hat", "Sampler", "Roll" }; }
    static juce::StringArray rollModeNames() { return { "Roll", "Divide Roll" }; }
    static juce::StringArray decayNames() { return { "Short", "Default", "Long" }; }

    using SampleBuffer = juce::AudioBuffer<float>;

    void prepare (double newSampleRate)
    {
        sr = newSampleRate;
        kit.prepare (sr);
        roll.prepare (sr, 20.0);
        sampleFade.setTime (0.003f, sr);
        heldPad = -1;
    }

    struct Settings
    {
        int sound = Kick;
        int heldPad = -1;            // -1 = none
        double division = 0.25;       // beats, for the held pad
        float pitch = 0.0f;           // semitones
        float levelDb = 0.0f;
        int decay = 1;
        int rollMode = 0;
        bool quantize = true;
    };

    void setSample (std::shared_ptr<SampleBuffer> buffer, double fileRate)
    {
        std::atomic_store (&pendingSample, std::move (buffer));
        pendingRate.store (fileRate);
    }

    void process (float* left, float* right, int numSamples, const Clock& clock, const Settings& s)
    {
        // Pick up a newly loaded sample (the old one is kept alive by the processor).
        if (auto incoming = std::atomic_load (&pendingSample); incoming != sample)
        {
            sample = std::move (incoming);
            sampleRate = pendingRate.load();
            samplePos = -1.0;
        }

        updateKit (s);
        const float level = dbToGain (s.levelDb);

        // Pad pressed / changed: decide when the first hit lands.
        if (s.heldPad != heldPad)
        {
            heldPad = s.heldPad;
            if (heldPad >= 0)
            {
                nextHit = s.quantize ? std::ceil (clock.ppq / s.division - 1.0e-9) * s.division : clock.ppq;
                lastDivision = s.division;
            }
        }
        if (heldPad >= 0 && ! juce::exactlyEqual (s.division, lastDivision))
        {
            // Changed length while holding: keep going on the new grid.
            nextHit = std::ceil (clock.ppq / s.division - 1.0e-9) * s.division;
            lastDivision = s.division;
        }

        const bool rolling = s.sound == Roll && heldPad >= 0;
        const float speed = std::exp2 (s.pitch / 12.0f);
        const double minSlice = clock.samplesPerBeat / 32.0;

        for (int i = 0; i < numSamples; ++i)
        {
            const double beat = clock.at (i);

            if (heldPad >= 0 && s.sound != Roll && beat >= nextHit - 1.0e-9)
            {
                trigger (s.sound);
                nextHit += s.division;
                if (nextHit <= beat) // fell behind (e.g. huge block): resync
                    nextHit = std::ceil (beat / s.division) * s.division + s.division;
            }

            float l = left[i], r = right[i];

            // Roll: replaces the music while held.
            const double div = s.division;
            const double sinceGrid = (beat - std::floor (beat / div) * div) * clock.samplesPerBeat;
            roll.process (l, r, rolling, div * clock.samplesPerBeat, sinceGrid, speed, s.rollMode == 1, minSlice);

            // Drum hits and sample are added on top.
            const float hit = kit.render() + renderSample (speed);
            left[i] = l + hit * level;
            right[i] = r + hit * level;
        }
    }

    bool isIdle() const { return heldPad < 0 && ! roll.isActive(); }

private:
    void updateKit (const Settings& s)
    {
        kit909::Params p;
        for (auto& lv : p.level) lv = 0.8f;
        static const float decays[] = { 0.15f, 0.45f, 0.85f };
        const float decay = decays[juce::jlimit (0, 2, s.decay)];
        const float tune = juce::jlimit (0.0f, 1.0f, 0.5f + s.pitch / (12.0f * 0.8f) * 0.5f);
        p.bdDecay = decay; p.bdTune = tune; p.bdAttack = 0.6f;
        p.sdTune = tune; p.sdTone = 0.55f; p.sdSnappy = 0.4f + decay * 0.5f;
        p.chDecay = decay * 0.7f; p.ohDecay = decay;
        kit.setParams (p);
    }

    void trigger (int sound)
    {
        switch (sound)
        {
            case Kick:   kit.trigger (kit909::BD, 1.0f, 0.0f); break;
            case Snare:  kit.trigger (kit909::SD, 1.0f, 0.0f); break;
            case Clap:   kit.trigger (kit909::CP, 1.0f, 0.0f); break;
            case HiHat:  kit.trigger (kit909::CH, 1.0f, 0.0f); break;
            case Sampler: samplePos = 0.0; break;
            default: break;
        }
    }

    float renderSample (float speed)
    {
        if (sample == nullptr || samplePos < 0.0)
            return 0.0f;
        const int len = sample->getNumSamples();
        if (samplePos >= len - 1)
        {
            samplePos = -1.0;
            return 0.0f;
        }
        const int i0 = (int) samplePos;
        const float frac = (float) (samplePos - i0);
        float out = 0.0f;
        for (int ch = 0; ch < juce::jmin (2, sample->getNumChannels()); ++ch)
        {
            const float* d = sample->getReadPointer (ch);
            out += d[i0] + (d[i0 + 1] - d[i0]) * frac;
        }
        if (sample->getNumChannels() > 1)
            out *= 0.5f;
        samplePos += speed * sampleRate / sr;
        return out;
    }

    double sr = 48000.0;
    kit909::Kit kit;
    BeatRepeat roll;
    Ramp sampleFade;
    int heldPad = -1;
    double nextHit = 0.0, lastDivision = 0.0;

    std::shared_ptr<SampleBuffer> sample, pendingSample;
    std::atomic<double> pendingRate { 48000.0 };
    double sampleRate = 48000.0, samplePos = -1.0;
};
} // namespace flux
