#pragma once

#include "FluxDSP.h"

/**
    SCENE: one big "tension" effect at a time, driven by the Amount knob.

    Build-ups (add sound)          Break-downs (take sound away)
      BPF Echo   rising band-pass     HPF Echo     high-pass sweeps up, echo
      Echo       repeats get faster   LPF Echo     low-pass sweeps down, echo
      Noise      white-noise riser    Crush Echo   bit-crush deepens, echo
      Spiral Up  echo that climbs     Spiral Down  echo that sinks, music ducks
      Reverb Up  reverb swells        Reverb Down  music washes into reverb

    Like the hardware, turning Amount up walks the echo through four beat "zones"
    (e.g. 1 -> 1/2 -> 1/4 -> 1/8 beat), so a build-up accelerates on its own.
    Sub 1 is the echo/feedback (or noise width / reverb decay), Sub 2 is bipolar:
    left = synced filter modulation, right = filter resonance.
    Echo and reverb tails ring out after the effect is switched off.
*/
namespace flux
{
class SceneFx
{
public:
    enum Type { Off = 0, BpfEcho, Echo, Noise, SpiralUp, ReverbUp, HpfEcho, LpfEcho, CrushEcho, SpiralDown, ReverbDown, NumTypes };

    static juce::StringArray typeNames()
    {
        return { "Off", "BPF Echo", "Echo", "Noise", "Spiral Up", "Reverb Up",
                 "HPF Echo", "LPF Echo", "Crush Echo", "Spiral Down", "Reverb Down" };
    }

    void prepare (double sampleRate, int maxBlock)
    {
        sr = sampleRate;
        echo.prepare ((int) (sr * 10.0));
        for (auto& p : shifter) p.prepare (sr);
        reverb.reset();
        reverb.setSampleRate (sr);
        amount.setTime (0.03f, sr);
        send.setTime (0.01f, sr);
        echoTime.setTime (0.06f, sr);
        juce::ignoreUnused (maxBlock);
        reset();
    }

    void reset()
    {
        echo.clear();
        reverb.reset();
        for (auto* f : { &dryFilter[0], &dryFilter[1], &wetFilter[0], &wetFilter[1], &noiseFilter[0], &noiseFilter[1] })
            f->reset();
        amount.value = send.value = 0.0f;
        silentSamples = 0;
        idle = true;
    }

    void setParameters (int newType, float newAmount, float sub1, float sub2)
    {
        if (newType != Off)
            type = newType;          // keep the last type so its tail can ring out after "Off"
        active = newType != Off;
        amountTarget = newAmount;
        s1 = sub1;
        s2 = sub2;
    }

    bool isIdle() const { return idle; }

    void process (float* left, float* right, int numSamples, const Clock& clock)
    {
        if (! active && idle)
            return; // bit-exact pass-through when nothing is happening

        idle = false;
        const bool isBuild = type <= ReverbUp;
        float blockPeak = 0.0f;

        for (int i = 0; i < numSamples; ++i)
        {
            const float a = amount.next (active ? amountTarget : 0.0f);
            const float sendGain = send.next (active ? 1.0f : 0.0f);
            const double beat = clock.at (i);

            // Echo time walks through 4 zones as Amount rises.
            const float zoneTime = (float) (zoneBeats (a, isBuild) * clock.samplesPerBeat);
            const float delaySamples = echoTime.next (zoneTime);
            const float feedback = feedbackFor (a);

            // Sub 2: left = synced LFO on the filter, right = resonance.
            const float lfo = s2 < 0.0f ? (float) std::sin (sdsp::twoPi * std::fmod (beat * 0.5, 1.0)) * -s2 * 2.0f : 0.0f;
            const float q = s2 > 0.0f ? 0.7f + s2 * 7.0f : 0.9f;

            float in[2] = { left[i], right[i] };
            float out[2];
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = in[ch];
                float dry = x, wetIn = x * sendGain, wet = 0.0f;
                const float echoed = echo.tap (ch, juce::jmax (2.0f, delaySamples));

                switch (type)
                {
                    case BpfEcho:
                    {
                        wetFilter[ch].set (200.0f * std::exp2 (a * 6.0f + lfo), q + 0.6f, (float) sr);
                        wet = wetFilter[ch].bandpass (wetIn + echoed * feedback);
                        echoIn[ch] = wet;
                        wet *= 1.6f * a;
                        break;
                    }
                    case Echo:
                    {
                        wetFilter[ch].set (6000.0f * std::exp2 (lfo), q, (float) sr);
                        echoIn[ch] = wetFilter[ch].lowpass (wetIn + echoed * feedback);
                        wet = echoed * a;
                        break;
                    }
                    case Noise:
                    {
                        const float n = 0.7f * noise.next() * dbToGain (-30.0f + 30.0f * a) * a * sendGain;
                        noiseFilter[ch].set (150.0f * std::exp2 (a * 7.0f + lfo), 0.5f + (1.0f - s1) * 2.5f + (q - 0.9f), (float) sr);
                        wet = noiseFilter[ch].highpass (n);
                        echoIn[ch] = 0.0f;
                        break;
                    }
                    case SpiralUp:
                    case SpiralDown:
                    {
                        const float semis = (type == SpiralUp ? 1.0f : -1.0f) * (1.0f + 4.0f * a);
                        echoIn[ch] = wetIn + shifter[ch].process (echoed, semis) * juce::jmin (0.92f, feedback + 0.15f);
                        wet = echoed * juce::jmin (1.0f, a * 1.3f);
                        if (type == SpiralDown)
                            dry *= 1.0f - 0.8f * a;
                        break;
                    }
                    case ReverbUp:
                    case ReverbDown:
                    {
                        // Reverb is fed below; here just shape the dry path.
                        if (type == ReverbDown)
                        {
                            dryFilter[ch].set (20000.0f * std::exp2 (-a * 7.5f + lfo), q, (float) sr);
                            dry = dryFilter[ch].lowpass (x) * (1.0f - 0.85f * a);
                        }
                        echoIn[ch] = 0.0f;
                        break;
                    }
                    case HpfEcho:
                    {
                        dryFilter[ch].set (20.0f * std::exp2 (a * 9.3f + lfo), q, (float) sr);
                        dry = dryFilter[ch].highpass (x);
                        echoIn[ch] = dry * sendGain + echoed * feedback;
                        wet = echoed * a * 0.8f;
                        break;
                    }
                    case LpfEcho:
                    {
                        dryFilter[ch].set (20000.0f * std::exp2 (-a * 9.3f + lfo), q, (float) sr);
                        dry = dryFilter[ch].lowpass (x);
                        echoIn[ch] = dry * sendGain + echoed * feedback;
                        wet = echoed * a * 0.8f;
                        break;
                    }
                    case CrushEcho:
                    {
                        dry = crush (x, a, ch);
                        echoIn[ch] = dry * sendGain + echoed * feedback;
                        wet = echoed * a * 0.7f;
                        break;
                    }
                    default:
                        echoIn[ch] = echoed * 0.5f;
                        break;
                }

                // While an effect fades out, return the dry path to untouched audio.
                dry = x + (dry - x) * std::min (1.0f, a * 4.0f);
                out[ch] = dry + wet;
            }

            echo.push (echoIn[0], echoIn[1]);

            if (type == ReverbUp || type == ReverbDown)
            {
                const float decay = 0.55f + 0.44f * s1;
                if (! juce::exactlyEqual (decay, reverbParams.roomSize))
                {
                    reverbParams.roomSize = decay;
                    reverbParams.damping = 0.35f;
                    reverbParams.wetLevel = 1.0f;
                    reverbParams.dryLevel = 0.0f;
                    reverbParams.width = 1.0f;
                    reverb.setParameters (reverbParams);
                }
                // The reverb feed is high-passed (no muddy low end); Reverb Up raises that
                // high-pass as it builds, so the wash gets brighter and thinner.
                float l = in[0] * sendGain * a, r = in[1] * sendGain * a;
                const float feedHp = type == ReverbUp ? 120.0f * std::exp2 (a * 4.0f + lfo) : 150.0f;
                wetFilter[0].set (feedHp, q, (float) sr);
                wetFilter[1].set (feedHp, q, (float) sr);
                l = wetFilter[0].highpass (l);
                r = wetFilter[1].highpass (r);
                reverb.processStereo (&l, &r, 1);
                const float reverbGain = type == ReverbUp ? 1.0f : 0.45f;
                out[0] += l * reverbGain;
                out[1] += r * reverbGain;
            }

            blockPeak = std::max (blockPeak, std::max (std::abs (out[0] - in[0]), std::abs (out[1] - in[1])));
            left[i] = out[0];
            right[i] = out[1];
        }

        // Go back to exact pass-through once switched off and the tails have died away.
        if (! active)
        {
            silentSamples = blockPeak < 1.0e-5f ? silentSamples + numSamples : 0;
            if (silentSamples > (int) sr)
                reset();
        }
    }

private:
    /** Echo time in beats for the current Amount: four zones, faster for build-ups. */
    double zoneBeats (float a, bool build) const
    {
        static const double buildZones[] = { 1.0, 0.5, 0.25, 0.125 };
        static const double breakZones[] = { 0.75, 0.5, 0.5, 0.25 };
        const int zone = juce::jlimit (0, 3, (int) (a * 4.0f));
        return build ? buildZones[zone] : breakZones[zone];
    }

    float feedbackFor (float a) const { return juce::jlimit (0.0f, 0.9f, 0.25f + 0.55f * s1 + 0.1f * a); }

    float crush (float x, float a, int ch)
    {
        const float bits = 16.0f - a * 13.0f;
        const float steps = std::exp2 (bits - 1.0f);
        const int hold = 1 + (int) (a * a * 15.0f);
        if (++crushCount[ch] >= hold)
        {
            crushCount[ch] = 0;
            crushHeld[ch] = std::round (x * steps) / steps;
        }
        return crushHeld[ch];
    }

    double sr = 48000.0;
    int type = Echo;
    bool active = false, idle = true;
    float amountTarget = 0.0f, s1 = 0.5f, s2 = 0.0f;
    Ramp amount, send;
    Smooth echoTime;
    Ring echo;
    float echoIn[2] {};
    Svf dryFilter[2], wetFilter[2], noiseFilter[2];
    PitchShifter shifter[2];
    juce::Reverb reverb;
    juce::Reverb::Parameters reverbParams;
    sdsp::Noise noise { 0x5ce4e };
    int crushCount[2] {};
    float crushHeld[2] {};
    int silentSamples = 0;
};
} // namespace flux
