#pragma once

#include "FluxDSP.h"

/**
    RELEASE: the "lever". While it's held, the whole mix (music + effects) is taken away by
    one of three moves, timed in beats:
      Vinyl Brake  the turntable slows to a stop
      Echo         the music cuts and an echo of it trails off
      Back Spin    the record is spun backwards and runs down
    Letting go brings the music straight back; the processor then clears the other
    sections (unless their "keep" switches are on) - the hardware's "drop it back clean" move.
*/
namespace flux
{
class ReleaseFx
{
public:
    enum Type { VinylBrake = 0, Echo, BackSpin };
    static juce::StringArray typeNames() { return { "Vinyl Brake", "Echo", "Back Spin" }; }
    static juce::StringArray lengthNames() { return { "1/4", "1/2", "3/4", "1", "2", "4", "8", "16" }; }
    static double lengthBeats (int index)
    {
        static const double b[] = { 0.25, 0.5, 0.75, 1.0, 2.0, 4.0, 8.0, 16.0 };
        return b[juce::jlimit (0, 7, index)];
    }

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        history.prepare ((int) (sampleRate * 40.0));
        echo.prepare ((int) (sampleRate * 6.0));
        mix.setTime (0.004f, sampleRate);
        engaged = false;
        mix.value = 0.0f;
    }

    bool isIdle() const { return ! engaged && mix.value <= 0.0f; }

    void process (float* left, float* right, int numSamples, const Clock& clock, bool lever, int type, int lengthIndex)
    {
        const double length = lengthBeats (lengthIndex) * clock.samplesPerBeat;

        for (int i = 0; i < numSamples; ++i)
        {
            float l = left[i], r = right[i];
            history.push (l, r);

            if (lever && ! engaged)
            {
                engaged = true;
                elapsed = 0.0;
                activeType = type;
                readPos = (double) (history.count() - 1);
                echoTime = juce::jmin (0.5, lengthBeats (lengthIndex)) * clock.samplesPerBeat;
                echoFeedback = 0.65f;
            }
            if (! lever)
                engaged = false;

            const float m = mix.next (engaged ? 1.0f : 0.0f);
            if (m <= 0.0f)
            {
                // Keep the echo loaded with the music so "Echo" has something to repeat.
                echo.push (l, r);
                continue;
            }

            float wl = 0.0f, wr = 0.0f;
            const double t = juce::jlimit (0.0, 1.0, elapsed / juce::jmax (1.0, length));
            switch (activeType)
            {
                case VinylBrake:
                {
                    const double speed = 1.0 - t;        // platter slows linearly
                    readPos += speed;
                    const float fade = (float) juce::jlimit (0.0, 1.0, (1.0 - t) * 8.0);
                    wl = history.read (0, readPos) * fade;
                    wr = history.read (1, readPos) * fade;
                    break;
                }
                case BackSpin:
                {
                    const double speed = -3.0 * std::pow (1.0 - t, 1.6); // fast reverse, running down
                    readPos = juce::jmax ((double) (history.count() - history.capacity() + 4), readPos + speed);
                    const float fade = (float) juce::jlimit (0.0, 1.0, (1.0 - t) * 6.0);
                    wl = history.read (0, readPos) * fade;
                    wr = history.read (1, readPos) * fade;
                    break;
                }
                default: // Echo: input is cut, the echo carries on and fades over the length
                {
                    const float el = echo.tap (0, echoTime), er = echo.tap (1, echoTime);
                    const float fb = echoFeedback * (float) (1.0 - t * 0.5);
                    echo.push (el * fb, er * fb);
                    wl = el;
                    wr = er;
                    break;
                }
            }
            if (activeType != Echo)
                echo.push (l, r);

            elapsed += 1.0;
            left[i] = l + (wl - l) * m;
            right[i] = r + (wr - r) * m;
        }
    }

private:
    double sr = 48000.0;
    Ring history, echo;
    Ramp mix;
    bool engaged = false;
    int activeType = 0;
    double elapsed = 0.0, readPos = 0.0, echoTime = 1000.0;
    float echoFeedback = 0.65f;
};
} // namespace flux
