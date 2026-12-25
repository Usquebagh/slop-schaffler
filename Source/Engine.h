// The slice-removal engine. Plain C++ with no plugin code, so it can be tested alone.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <regex>
#include <string>
#include <vector>

namespace engine
{
constexpr int patternLength = 16; // the pattern is always 16 slices, whatever a slice is worth
constexpr double halfPi = 1.57079632679489661923;
constexpr double reverbLevel = 0.7; // at 100%

struct Params
{
    bool loop = false;          // loop: the file is exactly `bars` long. track: trust `bpm`
    int bars = 4;
    double bpm = 120.0;
    double startSec = 0.0;      // where beat 1 sits in the file (may be negative)
    bool keepIntro = false;     // track: play everything before beat 1 uncut, then start the shuffle
    double endNudgeSec = 0.0;   // moves the end marker; the grid stays evenly spaced up to it
    int slicesPerBar = 16;      // 8, 16, 32 or 64
    std::array<bool, patternLength> cut {};
    double cutShiftSec = 0.0;   // slides every cut earlier or later
    double cutSize = 1.0;       // fraction of a slice to remove
    double crossfadeSec = 0.004;
    double reverb = 0.0;        // 0..1: how much of the sound before each cut rings on over the join

    bool operator== (const Params&) const = default;
};

struct Grid
{
    double start = 0, step = 1; // in source samples
    int steps = 0, perBar = 16;
    int introSteps = 0;         // whole bars before the shuffle starts, never cut
    double introBeats() const { return introSteps * 4.0 / perBar; }
    double introLength() const { return introSteps * step; }
    double beats() const { return steps * 4.0 / perBar; }
    double bpm (double sr) const { return 240.0 * sr / (step * perBar); }
    double length() const { return step * steps; }
};

struct Segment
{
    double srcStart = 0, srcEnd = 0; // relative to Grid::start, in source samples
    int64_t outStart = 0, outLen = 0;
};

struct Plan
{
    Grid grid;
    std::vector<Segment> segments;
    int64_t outLength = 0;

    // The number of beats never changes, only their length, so the tempo rises.
    double outputBpm (double sampleRate) const { return outLength > 0 ? 60.0 * sampleRate / samplesPerBeat() : 0.0; }
    double samplesPerBeat() const { return ((double) outLength - grid.introLength()) / (grid.beats() - grid.introBeats()); }

    // An uncut intro has longer beats than the shuffle after it, so beats and samples are matched in two parts
    double outAt (double beat) const
    {
        const double i = grid.introBeats();
        return beat < i ? beat * grid.introLength() / i : grid.introLength() + (beat - i) * samplesPerBeat();
    }
    double beatAt (double out) const
    {
        const double i = grid.introLength();
        return out < i ? out / i * grid.introBeats() : grid.introBeats() + (out - i) / samplesPerBeat();
    }
};

inline Grid makeGrid (const Params& p, int64_t fileLen, double sr)
{
    Grid g;
    g.start = p.startSec * sr;
    g.perBar = p.slicesPerBar;
    if (p.loop)
    {
        g.steps = fileLen > 1000 ? std::max (1, p.bars) * g.perBar : 0;
        g.step = g.steps > 0 ? std::max (8.0, ((double) fileLen + p.endNudgeSec * sr) / g.steps) : 1;
        return g;
    }
    const double nominal = 240.0 / p.bpm / g.perBar * sr;
    const double raw = ((double) fileLen - g.start) / nominal;
    // Always whole bars (and whole patterns), padded with silence after the end. A leftover
    // piece would change the ratio of cut to kept, and so give a slightly wrong output tempo.
    // Up to half a slice of overhang is ignored, for loops cut a hair long.
    const int unit = std::max (g.perBar, patternLength);
    g.steps = raw < 1.0 ? 0 : (int) std::max (1.0, std::ceil ((raw - 0.5) / unit)) * unit;
    g.steps = std::max (0, g.steps);
    g.step = g.steps > 0 ? std::max (nominal * 0.5, nominal + p.endNudgeSec * sr / g.steps) : nominal;
    if (p.keepIntro && g.steps > 0 && g.start > 0.5 * g.step)
    {
        // Whole bars again, with silence in front, so the shuffle starts on a bar line
        g.introSteps = (int) std::ceil ((g.start / g.step - 0.01) / unit) * unit;
        g.start -= g.introLength();
        g.steps += g.introSteps;
    }
    return g;
}

inline Plan makePlan (const Params& p, int64_t fileLen, double sr)
{
    Plan plan;
    plan.grid = makeGrid (p, fileLen, sr);
    const auto& g = plan.grid;
    if (g.steps == 0)
        return plan;

    const double total = g.length(), first = g.introLength(), body = total - first;
    const double size = std::clamp (p.cutSize, 0.0, 1.0) * g.step;
    const double shift = std::clamp (p.cutShiftSec * sr, -g.step, g.step);

    // Each cut ends exactly where the next 16th begins, so that hit keeps its attack.
    std::vector<std::pair<double, double>> cuts;
    if (size > 0.5)
        for (int i = g.introSteps; i < g.steps; ++i)
            if (p.cut[(size_t) ((i - g.introSteps) % patternLength)])
            {
                const double b = (i + 1) * g.step + shift, a = b - size;
                if (a < first)      { cuts.push_back ({ a + body, std::min (total, b + body) }); if (b > first) cuts.push_back ({ first, b }); }
                else if (b > total) { if (a < total) cuts.push_back ({ a, total }); cuts.push_back ({ std::max (first, a - body), b - body }); }
                else                cuts.push_back ({ a, b });
            }
    std::sort (cuts.begin(), cuts.end());

    double pos = 0, out = 0;
    auto keep = [&] (double a, double b)
    {
        if (b - a < 1.0)
            return;
        Segment s { a, b, (int64_t) std::llround (out), 0 };
        out += b - a; // summed as a double, so rounding never accumulates into drift
        s.outLen = (int64_t) std::llround (out) - s.outStart;
        plan.segments.push_back (s);
    };
    for (auto [a, b] : cuts)
    {
        keep (pos, a);
        pos = std::max (pos, b);
    }
    keep (pos, total);
    plan.outLength = (int64_t) std::llround (out);
    if ((double) plan.outLength - first < 2) { plan.outLength = 0; plan.segments.clear(); } // everything was cut
    return plan;
}

// Renders one channel. The fade happens *before* each join and uses the audio that
// leads into the next slice, so timing is untouched and drum attacks stay sharp.
inline void render (const Plan& plan, const Params& p, double sr, const float* src, int64_t srcLen, float* out)
{
    const int64_t base = std::llround (plan.grid.start);
    const int64_t loop = std::llround (plan.grid.length());
    auto read = [&] (int64_t rel) -> float
    {
        if (rel < 0) rel += loop; // the source is treated as a loop
        int64_t i = base + rel;
        if (p.loop && srcLen > 0) i = ((i % srcLen) + srcLen) % srcLen; // a shifted loop wraps round
        return i >= 0 && i < srcLen ? src[i] : 0.0f;
    };

    for (auto& s : plan.segments)
    {
        const int64_t from = std::llround (s.srcStart);
        for (int64_t i = 0; i < s.outLen; ++i)
            out[s.outStart + i] = read (from + i);
    }

    const size_t n = plan.segments.size();
    const double fade = std::max (0.0, p.crossfadeSec) * sr;
    for (size_t k = 0; k < n; ++k)
    {
        const auto& next = plan.segments[k];
        const auto& prev = plan.segments[(k + n - 1) % n];
        double gap = next.srcStart - prev.srcEnd;
        if (k == 0) gap += plan.grid.length();
        if (gap < 1.0)
            continue; // already continuous

        const auto len = (int64_t) std::min ({ fade, gap, prev.outLen * 0.5 });
        const int64_t from = std::llround (next.srcStart);
        const int64_t joint = k == 0 ? plan.outLength : next.outStart;
        for (int64_t j = 1; j <= len; ++j)
        {
            const double t = halfPi * (1.0 - (j - 0.5) / (double) len);
            auto& o = out[joint - j];
            o = (float) (o * std::cos (t) + read (from - j) * std::sin (t));
        }
    }
}

// A small, short room for blending joins: eight delay lines feeding each other, losing treble as they fade
class Room
{
public:
    Room (double sr, int channel)
    {
        // The two sides differ slightly, which gives the tail some width
        const double wide = channel == 0 ? 1.0 : 1.063;
        const double lineMs[] { 11.3, 14.9, 18.7, 22.1, 26.3, 29.9, 34.1, 37.7 }, passMs[] { 2.3, 5.1, 7.9 };
        for (size_t i = 0; i < 8; ++i)
        {
            lines[i].buf.assign ((size_t) std::max (1.0, lineMs[i] * wide * 0.001 * sr), 0.0f);
            lines[i].gain = (float) std::pow (10.0, -3.0 * (double) lines[i].buf.size() / (sr * decaySec));
        }
        for (size_t i = 0; i < 3; ++i) passes[i].buf.assign ((size_t) std::max (1.0, passMs[i] * wide * 0.001 * sr), 0.0f);
        lowCut = coeff (180, sr); highCut = coeff (6000, sr);
    }
    float next (float x)
    {
        for (auto& l : low) { l += lowCut * (x - l); x -= l; } // no bass, so kicks stay tight
        for (auto& p : passes)
        {
            float& d = p.buf[p.at]; const float y = d - 0.6f * x;
            d = x + 0.6f * y; x = y;
            if (++p.at == p.buf.size()) p.at = 0;
        }
        float v[8], out = 0;
        for (size_t i = 0; i < 8; ++i)
        {
            auto& l = lines[i];
            l.damp += highCut * (l.buf[l.at] - l.damp);
            v[i] = l.damp * l.gain; out += (i & 1) ? -v[i] : v[i];
        }
        for (size_t h = 1; h < 8; h *= 2)
            for (size_t i = 0; i < 8; i += 2 * h)
                for (size_t j = i; j < i + h; ++j) { const float a = v[j], b = v[j + h]; v[j] = a + b; v[j + h] = a - b; }
        for (size_t i = 0; i < 8; ++i)
        {
            auto& l = lines[i];
            l.buf[l.at] = x + 0.35355339f * v[i];
            if (++l.at == l.buf.size()) l.at = 0;
        }
        return out;
    }
    static constexpr double decaySec = 0.45;

private:
    static float coeff (double hz, double sr) { return (float) (1.0 - std::exp (-4.0 * halfPi * hz / sr)); }
    struct Line { std::vector<float> buf; size_t at = 0; float gain = 0, damp = 0; };
    std::array<Line, 8> lines;
    std::array<Line, 3> passes;
    std::array<float, 2> low {};
    float lowCut = 0, highCut = 0;
};

// Lets the last moment before each cut ring on over what follows. Only that moment feeds the
// room, never the removed audio, whose own drum hit would come back. It is added on top, so the
// audio itself, its timing and its length don't change.
inline void addReverb (const Plan& plan, const Params& p, double sr, const float* src, int64_t srcLen, int channel, float* out)
{
    const auto total = plan.outLength;
    if (p.reverb <= 0 || total < 2) return;
    std::vector<float> send ((size_t) total);
    const int64_t base = std::llround (plan.grid.start);
    const size_t n = plan.segments.size();
    bool any = false;
    for (size_t k = p.loop ? 0 : 1; k < n; ++k) // a song has no join from its end to its start
    {
        const auto& next = plan.segments[k];
        const auto& prev = plan.segments[(k + n - 1) % n];
        if (next.srcStart - prev.srcEnd + (k == 0 ? plan.grid.length() : 0.0) < 1.0) continue;
        const auto len = std::min ((int64_t) (0.09 * sr), prev.outLen);
        const int64_t from = base + std::llround (prev.srcEnd), joint = k == 0 ? total : next.outStart;
        for (int64_t j = 1; j <= len; ++j)
        {
            int64_t i = from - j;
            if (p.loop && srcLen > 0) i = ((i % srcLen) + srcLen) % srcLen;
            if (i < 0 || i >= srcLen) continue;
            const double swell = std::cos (halfPi * (double) j / (double) len); // loudest at the cut
            send[(size_t) (joint - j)] = src[i] * (float) (swell * swell * std::min (1.0, (double) j / (0.003 * sr)));
        }
        any = true;
    }
    if (! any) return;
    Room room (sr, channel);
    if (p.loop) // start with the tail that is already ringing from the last time round
        for (int64_t i = -(int64_t) (2 * Room::decaySec * sr); i < 0; ++i) room.next (send[(size_t) (((i % total) + total) % total)]);
    const auto level = (float) (std::min (1.0, p.reverb) * reverbLevel);
    for (int64_t i = 0; i < total; ++i) out[i] += level * room.next (send[(size_t) i]);
}

// A tempo written in the file name, such as "Song 126bpm" (0 if there is none)
inline double labelledBpm (const std::string& name)
{
    std::smatch m;
    static const std::regex re (R"((\d{2,3}(?:\.\d+)?)[ _-]*bpm)", std::regex::icase);
    if (std::regex_search (name, m, re))
        if (const double b = std::stod (m[1]); b >= 40 && b <= 250)
            return b;
    return 0;
}
} // namespace engine
