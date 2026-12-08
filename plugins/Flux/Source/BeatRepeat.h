#pragma once

#include "FluxDSP.h"

namespace flux
{
/**
    Beat-synced repeat ("roll"). The loop starts at the most recent grid line before the
    moment it's engaged, so it responds instantly but stays on the beat. On the first pass
    it plays the live signal while recording it, then repeats that slice.
    Divide mode halves the slice on every repeat (an accelerating roll).
*/
class BeatRepeat
{
public:
    void prepare (double sampleRate, double maxSeconds)
    {
        sr = sampleRate;
        ring.prepare ((int) (sampleRate * maxSeconds));
        wet.setTime (0.004f, sampleRate);
        rolling = false;
        wet.value = 0.0f;
    }

    bool isActive() const { return rolling || wet.value > 0.0f; }

    /**
        Process one stereo sample in place.
        want:          roll engaged
        length:        slice length in samples
        sinceGrid:     samples since the last grid line (used when the roll starts)
        speed:         playback rate (pitch)
        divide:        halve the slice on every repeat, down to minLength
    */
    void process (float& l, float& r, bool want, double length, double sinceGrid, float speed = 1.0f,
                  bool divide = false, double minLength = 0.0)
    {
        ring.push (l, r);
        const double now = (double) (ring.count() - 1);

        if (want && ! rolling)
        {
            rolling = true;
            loopStart = now - juce::jlimit (0.0, length - 1.0, sinceGrid);
            position = now - loopStart;
            sliceLength = length;
        }
        else if (want && ! divide)
        {
            sliceLength = length; // follow division changes while holding
        }

        const float w = wet.next (want ? 1.0f : 0.0f);
        if (! want && w <= 0.0f)
        {
            rolling = false;
            return;
        }
        if (! rolling)
            return;

        // Short fades at the slice edges keep the repeats click-free.
        const double fadeLen = juce::jmin (48.0, sliceLength * 0.25);
        const float edge = (float) juce::jmin (1.0, juce::jmin (position / fadeLen, (sliceLength - position) / fadeLen));
        const double readAt = juce::jmin (now, loopStart + position);
        const float rl = ring.read (0, readAt) * edge, rr = ring.read (1, readAt) * edge;

        l = l + (rl - l) * w;
        r = r + (rr - r) * w;

        position += speed;
        if (position >= sliceLength)
        {
            position -= sliceLength;
            if (divide)
                sliceLength = juce::jmax (minLength, sliceLength * 0.5);
            if (position >= sliceLength)
                position = 0.0;
        }
    }

private:
    double sr = 48000.0;
    Ring ring;
    Ramp wet;
    bool rolling = false;
    double loopStart = 0.0, position = 0.0, sliceLength = 1.0;
};
} // namespace flux
