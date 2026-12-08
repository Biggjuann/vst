#pragma once

#include "BeatRepeat.h"

/**
    ISOLATE: three bipolar knobs (LOW / MID / HI) that each work on their own frequency band,
    split by a phase-coherent Linkwitz-Riley crossover. Centre = untouched. Four modes:

      ISOLATOR    left: cut the band (to silence)        right: boost it (up to +6 dB)
      CUT / ADD   left: cut - LOW ducks the kick, MID and HI sweep a resonant filter
                  right: add a beat-synced multi-tap echo of that band
      TRANS/ROLL  left: TRANS - chop the band on the beat (faster as you turn)
                  right: ROLL - beat-repeat just that band (shorter as you turn)
      GATE/DRIVE  left: GATE - tighten the band to its transients
                  right: DRIVE - saturate the band

    With all knobs centred the section switches itself out (bit-exact pass-through).
*/
namespace flux
{
class IsolateFx
{
public:
    enum Mode { Isolator = 0, CutAdd, TransRoll, GateDrive };
    static juce::StringArray modeNames() { return { "Isolator", "Cut / Add", "Trans / Roll", "Gate / Drive" }; }
    static juce::StringArray lowXoverNames() { return { "Low (180 Hz)", "Default (300 Hz)", "Hi (500 Hz)" }; }
    static juce::StringArray highXoverNames() { return { "Low (2 kHz)", "Default (3.2 kHz)", "Hi (5 kHz)" }; }

    void prepare (double sampleRate, int maxBlock)
    {
        sr = sampleRate;
        juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) maxBlock, 2 };
        for (auto* f : { &lp1, &hp1, &lp2, &hp2, &ap2 })
            f->prepare (spec);
        lp1.setType (juce::dsp::LinkwitzRileyFilterType::lowpass);
        hp1.setType (juce::dsp::LinkwitzRileyFilterType::highpass);
        lp2.setType (juce::dsp::LinkwitzRileyFilterType::lowpass);
        hp2.setType (juce::dsp::LinkwitzRileyFilterType::highpass);
        ap2.setType (juce::dsp::LinkwitzRileyFilterType::allpass);
        for (int b = 0; b < 3; ++b)
        {
            roll[b].prepare (sampleRate, 4.0);
            echo[b].prepare ((int) (sampleRate * 6.0));
            gainSmooth[b].setTime (0.003f, sampleRate);
            for (auto& k : knob[b]) k.setTime (0.02f, sampleRate);
        }
        mix.setTime (0.03f, sampleRate);
        envAttack = 1.0f - std::exp (-1.0f / (0.001f * (float) sr));
        envFastRelease = 1.0f - std::exp (-1.0f / (0.03f * (float) sr));
        envSlowRelease = 1.0f - std::exp (-1.0f / (0.25f * (float) sr));
        setCrossovers (1, 1);
        resetState();
    }

    void setParameters (int newMode, float low, float mid, float high, int lowX, int highX)
    {
        if (newMode != mode)
        {
            mode = newMode;
            for (auto& b : bandFilter) for (auto& f : b) f.reset();
        }
        target[0] = low; target[1] = mid; target[2] = high;
        setCrossovers (lowX, highX);
    }

    void process (float* left, float* right, int numSamples, const Clock& clock)
    {
        const bool engaged = std::abs (target[0]) > 0.01f || std::abs (target[1]) > 0.01f || std::abs (target[2]) > 0.01f;
        if (! engaged && mix.value <= 0.0f && ! roll[0].isActive() && ! roll[1].isActive() && ! roll[2].isActive())
        {
            if (! idle)
                resetState();
            return; // bit-exact pass-through
        }
        idle = false;

        for (int i = 0; i < numSamples; ++i)
        {
            const float m = mix.next (engaged ? 1.0f : 0.0f);
            const double beat = clock.at (i);
            float io[2] = { left[i], right[i] };
            float band[3][2];

            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = io[ch];
                const float low = lp1.processSample (ch, x);
                const float rest = hp1.processSample (ch, x);
                band[0][ch] = ap2.processSample (ch, low);
                band[1][ch] = lp2.processSample (ch, rest);
                band[2][ch] = hp2.processSample (ch, rest);
            }

            for (int b = 0; b < 3; ++b)
            {
                const float k = knob[b][0].next (target[b]);
                processBand (b, k, band[b][0], band[b][1], beat, clock.samplesPerBeat);
            }

            for (int ch = 0; ch < 2; ++ch)
            {
                const float processed = band[0][ch] + band[1][ch] + band[2][ch];
                io[ch] = io[ch] + (processed - io[ch]) * m;
            }
            left[i] = io[0];
            right[i] = io[1];
        }
    }

private:
    void resetState()
    {
        for (auto* f : { &lp1, &hp1, &lp2, &hp2, &ap2 })
            f->reset();
        for (int b = 0; b < 3; ++b)
        {
            echo[b].clear();
            envFast[b] = envSlow[b] = 0.0f;
            for (auto& f : bandFilter[b]) f.reset();
        }
        mix.value = 0.0f;
        idle = true;
    }

    void setCrossovers (int lowX, int highX)
    {
        static const float lows[] = { 180.0f, 300.0f, 500.0f };
        static const float highs[] = { 2000.0f, 3200.0f, 5000.0f };
        const float f1 = lows[juce::jlimit (0, 2, lowX)], f2 = highs[juce::jlimit (0, 2, highX)];
        if (! juce::exactlyEqual (f1, xover1)) { xover1 = f1; lp1.setCutoffFrequency (f1); hp1.setCutoffFrequency (f1); }
        if (! juce::exactlyEqual (f2, xover2)) { xover2 = f2; lp2.setCutoffFrequency (f2); hp2.setCutoffFrequency (f2); ap2.setCutoffFrequency (f2); }
    }

    /** Divisions for TRANS / ROLL as the knob turns: 1/2, 1/4, 1/8, 1/16 beat. */
    static double divisionFor (float amount)
    {
        static const double d[] = { 0.5, 0.25, 0.125, 0.0625 };
        return d[juce::jlimit (0, 3, (int) (amount * 4.0f))];
    }

    void processBand (int b, float k, float& l, float& r, double beat, double samplesPerBeat)
    {
        const float a = std::abs (k);
        float gain = 1.0f;

        // Envelopes for the dynamics-based modes
        const float level = std::max (std::abs (l), std::abs (r));
        envFast[b] += (level - envFast[b]) * (level > envFast[b] ? envAttack : envFastRelease);
        envSlow[b] += (level - envSlow[b]) * (level > envSlow[b] ? envAttack * 0.1f : envSlowRelease);

        switch (mode)
        {
            case Isolator:
                gain = k < 0.0f ? (1.0f + k) * (1.0f + k) : 1.0f + k;
                break;

            case CutAdd:
                if (k < 0.0f)
                {
                    if (b == 0)
                    {
                        // Duck the kick: pull the band down whenever a hit rises above its average.
                        const float hit = juce::jlimit (0.0f, 1.0f, (envFast[b] - envSlow[b]) / (envSlow[b] + 1.0e-4f));
                        gain = 1.0f - a * (0.3f + 0.7f * hit);
                    }
                    else
                    {
                        const float hz = b == 1 ? 300.0f * std::exp2 (a * 3.3f) : 16000.0f * std::exp2 (-a * 2.5f);
                        for (int ch = 0; ch < 2; ++ch)
                            bandFilter[b][ch].set (hz, 0.7f + a * 4.0f, (float) sr);
                        l = b == 1 ? bandFilter[b][0].highpass (l) : bandFilter[b][0].lowpass (l);
                        r = b == 1 ? bandFilter[b][1].highpass (r) : bandFilter[b][1].lowpass (r);
                        gain = 1.0f - 0.3f * a;
                    }
                }
                else
                {
                    // Multi-tap echo of the band (taps at 3/4 and 1 1/2 beats).
                    echo[b].push (l, r);
                    const double t1 = 0.75 * samplesPerBeat, t2 = 1.5 * samplesPerBeat;
                    l += a * (0.6f * echo[b].tap (0, t1) + 0.35f * echo[b].tap (0, t2));
                    r += a * (0.6f * echo[b].tap (1, t1) + 0.35f * echo[b].tap (1, t2));
                }
                break;

            case TransRoll:
            {
                const double div = divisionFor (a);
                if (k < -0.02f)
                {
                    const bool open = std::fmod (beat, div) < div * 0.5;
                    gain = gainSmooth[b].next (open ? 1.0f : 1.0f - std::min (1.0f, a * 1.5f));
                }
                else
                    gain = gainSmooth[b].next (1.0f);

                const bool rolling = k > 0.02f;
                const double sinceGrid = (beat - std::floor (beat / div) * div) * samplesPerBeat;
                roll[b].process (l, r, rolling, div * samplesPerBeat, sinceGrid);
                break;
            }

            case GateDrive:
                if (k < 0.0f)
                {
                    const float ratio = juce::jlimit (0.0f, 1.0f, envFast[b] / (envSlow[b] * 1.5f + 1.0e-5f));
                    gain = std::pow (ratio, a * 3.0f);
                }
                else
                {
                    const float drive = 1.0f + a * 10.0f;
                    l = softClip (l * drive) / std::sqrt (drive);
                    r = softClip (r * drive) / std::sqrt (drive);
                }
                break;

            default: break;
        }

        l *= gain;
        r *= gain;
    }

    double sr = 48000.0;
    int mode = Isolator;
    bool idle = true;
    float target[3] {};
    float xover1 = 0.0f, xover2 = 0.0f;
    juce::dsp::LinkwitzRileyFilter<float> lp1, hp1, lp2, hp2, ap2;
    Smooth knob[3][1];
    Smooth gainSmooth[3];
    Ramp mix;
    BeatRepeat roll[3];
    Ring echo[3];
    Svf bandFilter[3][2];
    float envFast[3] {}, envSlow[3] {};
    float envAttack = 0.5f, envFastRelease = 0.01f, envSlowRelease = 0.001f;
};
} // namespace flux
