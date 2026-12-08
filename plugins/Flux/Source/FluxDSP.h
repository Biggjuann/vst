#pragma once

#include <juce_dsp/juce_dsp.h>

#include <vector>

#include "drums/DrumDSP.h"

/** Shared building blocks for Flux's performance effects. */
namespace flux
{
using drum::Svf;
using drum::softClip;

/** Where we are in the song, per block. All beat maths is in quarter-note beats. */
struct Clock
{
    double ppq = 0.0;            // beat position at the first sample of the block
    double samplesPerBeat = 22050.0;
    double bpm = 120.0;
    double at (int sample) const { return ppq + sample / samplesPerBeat; }
};

/** Stereo ring buffer with fractional (linear-interpolated) reads, indexed by absolute sample count. */
class Ring
{
public:
    void prepare (int capacity)
    {
        size = juce::nextPowerOfTwo (juce::jmax (capacity, 1024));
        mask = size - 1;
        for (auto& c : data)
            c.assign ((size_t) size, 0.0f);
        written = 0;
    }

    void clear()
    {
        for (auto& c : data)
            std::fill (c.begin(), c.end(), 0.0f);
    }

    void push (float l, float r)
    {
        data[0][(size_t) (written & mask)] = l;
        data[1][(size_t) (written & mask)] = r;
        ++written;
    }

    /** Sample `absolute` (may be fractional); must be within the last `size` samples. */
    float read (int ch, double absolute) const
    {
        const auto i0 = (int64_t) std::floor (absolute);
        const float frac = (float) (absolute - (double) i0);
        const float a = data[(size_t) ch][(size_t) (i0 & mask)];
        const float b = data[(size_t) ch][(size_t) ((i0 + 1) & mask)];
        return a + (b - a) * frac;
    }

    /** Sample `delay` samples ago (delay >= 1). */
    float tap (int ch, double delay) const { return read (ch, (double) written - delay); }

    int64_t count() const { return written; }
    int capacity() const { return size; }

private:
    std::vector<float> data[2];
    int size = 0;
    int64_t mask = 0, written = 0;
};

/** Small delay-line pitch shifter (two crossfaded taps), good enough inside an echo loop. */
class PitchShifter
{
public:
    void prepare (double sampleRate)
    {
        window = (float) (0.04 * sampleRate);
        buffer.assign ((size_t) (window * 4) + 8, 0.0f);
        write = 0;
        phase = 0.0f;
    }

    float process (float x, float semitones)
    {
        const int n = (int) buffer.size();
        buffer[(size_t) write] = x;
        write = (write + 1) % n;

        const float ratio = std::exp2 (semitones / 12.0f);
        phase += (1.0f - ratio) / window;
        phase -= std::floor (phase);

        float out = 0.0f;
        for (int k = 0; k < 2; ++k)
        {
            const float p = std::fmod (phase + 0.5f * (float) k, 1.0f);
            const float delay = 2.0f + p * window;
            float pos = (float) write - delay;
            while (pos < 0.0f) pos += (float) n;
            const int i0 = (int) pos;
            const float frac = pos - (float) i0;
            const float s = buffer[(size_t) i0] + (buffer[(size_t) ((i0 + 1) % n)] - buffer[(size_t) i0]) * frac;
            const float w = std::sin (sdsp::pi * p);
            out += s * w * w; // sin^2 + cos^2 = 1: constant gain, so it's safe inside a feedback loop
        }
        return out;
    }

private:
    std::vector<float> buffer;
    int write = 0;
    float window = 1000.0f, phase = 0.0f;
};

/** Linear ramp toward a target, for click-free switching. */
struct Ramp
{
    float value = 0.0f, step = 0.001f;
    void setTime (float seconds, double sr) { step = 1.0f / (float) juce::jmax (1.0, seconds * sr); }
    float next (float target)
    {
        if (value < target) value = std::min (target, value + step);
        else if (value > target) value = std::max (target, value - step);
        return value;
    }
};

/** One-pole smoother. */
struct Smooth
{
    float value = 0.0f, coef = 0.01f;
    void setTime (float seconds, double sr) { coef = 1.0f - std::exp (-1.0f / (float) juce::jmax (1.0, seconds * sr)); }
    float next (float target) { value += (target - value) * coef; return value; }
};

inline float dbToGain (float db) { return db <= -99.0f ? 0.0f : std::pow (10.0f, db / 20.0f); }

/** Beat divisions used throughout (in beats). */
inline const std::vector<std::pair<const char*, double>>& padDivisions()
{
    static const std::vector<std::pair<const char*, double>> d {
        { "1/32", 1.0 / 32 }, { "1/24", 1.0 / 24 }, { "1/16", 1.0 / 16 }, { "1/12", 1.0 / 12 }, { "1/8", 1.0 / 8 },
        { "1/6", 1.0 / 6 }, { "1/4", 1.0 / 4 }, { "1/3", 1.0 / 3 }, { "1/2", 0.5 }, { "2/3", 2.0 / 3 },
        { "3/4", 0.75 }, { "1", 1.0 }, { "3/2", 1.5 }, { "2", 2.0 }, { "4", 4.0 }, { "8", 8.0 },
    };
    return d;
}
} // namespace flux
