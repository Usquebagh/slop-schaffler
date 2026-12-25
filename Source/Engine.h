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
