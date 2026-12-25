// Listens to audio and works out: tempo, loop or full track, and where beat 1 is.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace detect
{
struct Result
{
    double bpm = 120;
    double beatOneSec = 0;
    bool isLoop = false;
    int bars = 0;            // loops only
    double confidence = 0;   // 0..1: how strongly the hits line up with the tempo
};

struct Onsets
{
    double rate = 0;                // frames per second
    std::vector<float> full, low;   // rise in loudness: whole signal, and kick range
};

inline Onsets findOnsets (const float* x, int64_t n, double sr)
{
    const int hop = std::max (1, (int) std::lround (sr * 0.005));
    Onsets o;
    o.rate = sr / hop;
    const auto frames = (size_t) (n / hop);
    // Three bands split by one-pole filters: <150 Hz, the middle, >2.5 kHz
    const double cl = 1 - std::exp (-6.2832 * 150 / sr), ch = 1 - std::exp (-6.2832 * 2500 / sr);
    double l1 = 0, l2 = 0, h1 = 0;
    std::vector<float> e[3];
    for (auto& v : e) v.resize (frames);
    for (size_t f = 0; f < frames; ++f)
    {
        double s[3] {};
        for (int i = 0; i < hop; ++i)
        {
            const double v = x[(int64_t) f * hop + i];
            l1 += cl * (v - l1); l2 += cl * (l1 - l2); h1 += ch * (v - h1);
            const double hi = v - h1, mid = h1 - l2;
            s[0] += l2 * l2; s[1] += mid * mid; s[2] += hi * hi;
        }
        for (int b = 0; b < 3; ++b) e[b][f] = (float) std::sqrt (s[b] / hop);
    }
    o.full.assign (frames, 0); o.low.assign (frames, 0);
    for (int b = 0; b < 3; ++b)
    {
        float peak = 1e-6f;
        for (float v : e[b]) peak = std::max (peak, v);
        auto lg = [&] (size_t f) { return std::log (0.01f + e[b][f] / peak); };
        for (size_t f = 1; f < frames; ++f)
        {
            const float prev = std::max (lg (f - 1), f > 1 ? lg (f - 2) : -4.7f);
            const float rise = std::max (0.0f, lg (f) - prev);
            o.full[f] += rise;
            if (b == 0) o.low[f] = rise;
        }
    }
    return o;
}

// Strength of a regular pulse at `hz` in the onsets, 0..1, and its phase
struct Pulse { double strength, phaseSec; };
inline Pulse pulse (const std::vector<float>& v, double rate, double hz)
{
    const double w = 6.283185307179586 * hz / rate, cw = std::cos (w), sw = std::sin (w);
    double c = 1, s = 0, re = 0, im = 0, sum = 1e-9;
    for (float x : v)
    {
        re += x * c; im += x * s; sum += x;
        const double t = c * cw - s * sw; s = s * cw + c * sw; c = t;
    }
    double ph = std::atan2 (im, re) / (6.283185307179586 * hz);
    if (ph < 0) ph += 1 / hz;
    return { std::hypot (re, im) / sum, ph };
}

inline Result analyse (const float* x, int64_t n, double sr)
{
    Result r;
    const double seconds = (double) n / sr;
    if (seconds < 0.25)
        return r;
    const auto on = findOnsets (x, n, sr);
    const double rate = on.rate;

    // --- rough tempo: how well do the onsets repeat after 1, 2 and 4 beats? ---
    // For long files use the busiest 90 s, so a quiet intro does not dominate.
    std::vector<float> v (on.full.size());
    for (size_t i = 0; i < v.size(); ++i) v[i] = on.full[i] + on.low[i];
    size_t a = 0, len = v.size();
    if (const auto window = (size_t) (90 * rate); len > window)
    {
        double sum = 0, best = -1;
        for (size_t i = 0; i < v.size(); ++i)
        {
            sum += v[i];
            if (i >= window) sum -= v[i - window];
            if (i + 1 >= window && sum > best) { best = sum; a = i + 1 - window; }
        }
        len = window;
    }
    std::vector<float> d (v.begin() + (long) a, v.begin() + (long) (a + len));
    double mean = 0;
    for (float f : d) mean += f;
    mean /= (double) d.size();
    // Blur slightly, so hits a few ms apart still count as the same place
    std::vector<float> b (d.size());
    for (size_t i = 0; i < d.size(); ++i)
    {
        double t = 0; const double k[] { .1, .2, .4, .2, .1 };
        for (int j = -2; j <= 2; ++j)
            if (const auto q = (int64_t) i + j; q >= 0 && q < (int64_t) d.size()) t += k[j + 2] * (d[(size_t) q] - mean);
        b[i] = (float) t;
    }
    // Short files are treated as looping round
    const bool wrap = seconds < 60;
    const auto maxLag = (size_t) (4.2 * rate);
    std::vector<double> ac (maxLag + 2, 0.0);
    for (size_t l = 0; l < ac.size(); ++l)
    {
        double t = 0;
        if (wrap) { size_t j = l % b.size(); for (size_t i = 0; i < b.size(); ++i) { t += b[i] * b[j]; if (++j == b.size()) j = 0; } }
        else if (l < b.size()) { for (size_t i = 0; i + l < b.size(); ++i) t += b[i] * b[i + l]; t *= (double) b.size() / (double) (b.size() - l); }
        ac[l] = t;
    }
    const double zero = std::max (1e-9, ac[0]);
    auto acAt = [&] (double sec) { const double p = sec * rate; const auto i = (size_t) p; if (i + 1 >= ac.size()) return 0.0; const double f = p - (double) i; return (ac[i] * (1 - f) + ac[i + 1] * f) / zero; };
    auto score = [&] (double bpm)
    {
        const double beat = 60 / bpm;
        const double s = acAt (beat) + 0.8 * acAt (beat * 2) + 0.8 * acAt (beat * 4) + 0.5 * acAt (beat / 2) + 0.3 * acAt (beat / 4);
        const double lean = std::log2 (bpm / 122) / 0.75; // most dance music sits near here
        return (0.15 + std::max (0.0, s)) * std::exp (-0.5 * lean * lean);
    };
    double coarse = 120, top = -1;
    for (double t = 60; t <= 200; t += 0.2)
        if (const double s = score (t); s > top) { top = s; coarse = t; }

    // --- a loop? then its length must be a whole number of bars ---
    if (seconds < 60)
    {
        double best = -1;
        for (int bars : { 1, 2, 3, 4, 6, 8, 12, 16, 24, 32 })
        {
            const double t = 240.0 * bars / seconds;
            if (t < 60 || t > 200) continue;
            const double s = score (t) * ((bars & (bars - 1)) == 0 ? 1.0 : 0.6);
            if (s > best) { best = s; r.bars = bars; r.bpm = t; }
        }
        if (best > 0 && (best > 0.55 * top || seconds < 20))
        {
            r.isLoop = true;
            r.confidence = std::clamp (best / std::max (1e-9, top), 0.0, 1.0);
            return r;
        }
        r.bars = 0;
    }

    // --- full track: refine the tempo over the whole length ---
    auto fit = [&] (double bpm) { return pulse (v, rate, bpm / 60).strength + pulse (v, rate, bpm / 30).strength + pulse (v, rate, bpm / 15).strength; };
    const double fine = std::min (0.05, 1.2 / seconds);
    double bpm = coarse, peak = -1;
    for (double t = coarse - 1.0; t <= coarse + 1.0; t += fine)
        if (const double s = fit (t); s > peak) { peak = s; bpm = t; }
    for (double w = fine; w > 0.0005; w *= 0.5)
        for (double t : { bpm - w / 2, bpm + w / 2 })
            if (const double s = fit (t); s > peak) { peak = s; bpm = t; }
    // Producers pick round numbers. Use one if it fits practically as well.
    for (double unit : { 1.0, 0.5 })
        if (const double t = std::round (bpm / unit) * unit; std::abs (t - bpm) < 0.1 && fit (t) > 0.97 * peak) { bpm = t; break; }
    r.bpm = bpm;
    r.confidence = std::clamp (pulse (v, rate, bpm / 15).strength * 2.5, 0.0, 1.0);

    // --- which part of the 16th grid carries the beat? ---
    const double beat = 60 / bpm;
    const double ph = pulse (v, rate, bpm / 15).phaseSec;
    double bestSum = -1, phase = 0;
    for (int k = 0; k < 4; ++k)
    {
        double s = 0;
        for (double t = ph + k * beat / 4; t < seconds; t += beat)
        {
            const auto i = (int64_t) std::lround (t * rate);
            for (int64_t j = i - 2; j <= i + 2; ++j)
                if (j >= 0 && j < (int64_t) v.size()) s += on.full[(size_t) j] + 3 * on.low[(size_t) j];
        }
        if (s > bestSum) { bestSum = s; phase = ph + k * beat / 4; }
    }
    phase = std::fmod (phase, beat);

    // --- sharpen: find the true attack near each strong beat, take the median ---
    std::vector<std::pair<float, double>> hits;
    for (double t = phase; t < seconds - 0.05; t += beat)
    {
        const auto i = (int64_t) std::lround (t * rate);
        float st = 0;
        for (int64_t j = i - 3; j <= i + 3; ++j) if (j >= 0 && j < (int64_t) v.size()) st = std::max (st, on.low[(size_t) j] + on.full[(size_t) j]);
        const auto from = (int64_t) ((t - 0.02) * sr), to = std::min (n, (int64_t) ((t + 0.03) * sr));
        if (from < 0) continue;
        float before = 0, m = 0;
        for (int64_t j = from; j < to; ++j) m = std::max (m, std::abs (x[j]));
        for (int64_t j = from; j < from + (int64_t) (0.005 * sr); ++j) before = std::max (before, std::abs (x[j]));
        if (m < 1e-3f || before > 0.3f * m) continue;
        const float thr = std::max (before * 1.3f, 0.12f * m);
        for (int64_t j = from; j < to; ++j)
            if (std::abs (x[j]) > thr) { hits.push_back ({ st, (double) j / sr - t }); break; }
    }
    if (hits.size() >= 4)
    {
        std::sort (hits.rbegin(), hits.rend());
        hits.resize (std::max<size_t> (4, hits.size() / 2));
        std::sort (hits.begin(), hits.end(), [] (auto& p, auto& q) { return p.second < q.second; });
        phase += hits[hits.size() / 2].second;
    }

    // --- beat 1: the first beat of the grid that has any sound on it ---
    double loud = 0;
    for (int64_t i = 0; i < n; i += 7) loud = std::max (loud, (double) std::abs (x[i]));
    int64_t first = 0;
    while (first < n && std::abs (x[first]) < 0.01 * loud) ++first;
    const double startSec = (double) first / sr;
    double one = phase + std::ceil ((startSec - phase - 0.03) / beat) * beat;
    r.beatOneSec = one;
    return r;
}
} // namespace detect
