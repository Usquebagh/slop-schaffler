#include "../Source/Engine.h"
#include <cstdio>
using namespace engine;
static int fails = 0;
#define CHECK(x) do { if (!(x)) { ++fails; std::printf ("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static Params cutEvery (std::initializer_list<int> steps) { Params p; for (int s : steps) p.cut[(size_t) s - 1] = true; p.crossfadeSec = 0; return p; }
static std::vector<float> run (const Params& p, const std::vector<float>& s, double sr, Plan& plan)
{
    plan = makePlan (p, (int64_t) s.size(), sr);
    std::vector<float> o ((size_t) plan.outLength);
    render (plan, p, sr, s.data(), (int64_t) s.size(), o.data());
    return o;
}

int main()
{
    const double sr = 44100;
    Plan plan;

    { // 4 bars, every sample tagged with its 16th: check exactly which 16ths survive, in order
        for (double bpm : { 120.0, 128.0, 133.7 })
        {
            const double step = 15 / bpm * sr;
            std::vector<float> s ((size_t) std::llround (step * 64));
            for (size_t i = 0; i < s.size(); ++i) s[i] = (float) std::floor ((i + 0.5) / step);
            auto p = cutEvery ({ 3, 7, 11, 15 }); p.bpm = bpm;
            auto o = run (p, s, sr, plan);
            CHECK (plan.grid.steps == 64);
            CHECK (plan.outLength == std::llround (step * 48));
            CHECK (std::abs (plan.outputBpm (sr) - bpm * 4 / 3) < 0.01);
            for (int k = 0; k < 48; ++k)
            {
                const int expected = k / 3 * 4 + std::array { 0, 1, 3 }[(size_t) (k % 3)];
                CHECK (o[(size_t) ((k + 0.02) * step)] == expected);
                CHECK (o[(size_t) ((k + 0.98) * step)] == expected);
            }
        }
    }
    { // full 6 minute track: the last kick must not have drifted
        const double bpm = 127, step = 15 / bpm * sr;
        const int steps = 16 * 190;
        std::vector<float> s ((size_t) (step * steps) + 1);
        for (int k = 0; k < steps; k += 4) s[(size_t) std::llround (k * step)] = 1;
        auto p = cutEvery ({ 3, 7, 11, 15 }); p.bpm = bpm;
        auto o = run (p, s, sr, plan);
        int kicks = 0; double worstEarly = 0, worstLate = 0;
        for (size_t i = 0; i < o.size(); ++i)
            if (o[i] > 0) {
                // three independent roundings, half a sample each: 1.5 is the bound, however long the track
                const double e = std::abs ((double) i - kicks * 3 * step);
                CHECK (e <= 1.5);
                auto& w = kicks < steps / 8 ? worstEarly : worstLate; w = std::max (w, e);
                ++kicks;
            }
        CHECK (kicks == steps / 4);
        std::printf ("worst kick error in samples: first half %.2f, second half %.2f\n", worstEarly, worstLate);
    }
    { // crossfade: removes the jump, keeps the length and leaves the next attack alone
        const double step = 15 / 120.0 * sr;
        std::vector<float> s ((size_t) (step * 16));
        for (size_t i = 0; i < s.size(); ++i) s[i] = (float) std::sin (i * 6.283185307 * 173 / 88200);
        auto jump = [] (auto& v) { float m = 0; for (size_t i = 0; i < v.size(); ++i) m = std::max (m, std::abs (v[i] - v[(i + 1) % v.size()])); return m; };
        auto p = cutEvery ({ 3, 7, 11, 15 });
        auto hard = run (p, s, sr, plan);
        p.crossfadeSec = 0.005;
        auto soft = run (p, s, sr, plan);
        CHECK (hard.size() == soft.size());
        CHECK (jump (hard) > 0.2f);
        CHECK (jump (soft) < 0.03f);
        for (auto& g : plan.segments) for (int i = 0; i < 1000; ++i) CHECK (hard[(size_t) (g.outStart + i)] == soft[(size_t) (g.outStart + i)]);
    }
    { // late start, early start, end nudge, partial cuts, shifts, silly settings
        const double step = 15 / 120.0 * sr;
        std::vector<float> s ((size_t) (step * 64 + 0.02 * sr), 0.5f);
        auto p = cutEvery ({ 3, 7, 11, 15 });
        p.startSec = 0.02;  run (p, s, sr, plan); CHECK (plan.grid.steps == 64); CHECK (plan.outLength == std::llround (step * 48));
        p.startSec = -0.02; run (p, s, sr, plan); CHECK (plan.grid.steps == 64);
        p.startSec = 0; p.endNudgeSec = 0.02; run (p, s, sr, plan); CHECK (std::abs (plan.grid.length() - s.size()) < 2);
        p.endNudgeSec = 0; p.cutSize = 0.5; run (p, s, sr, plan); CHECK (std::abs (plan.outLength - step * 56) < 2);
        p.cutSize = 1;
        for (double sh : { -0.05, 0.05 })
            for (auto q : { cutEvery ({ 3, 7, 11, 15 }), cutEvery ({ 1, 16 }), cutEvery ({ 4, 8, 12, 16 }), cutEvery ({ 3, 6, 9, 12, 15 }) })
            {
                int n = 0; for (bool c : q.cut) n += c;
                q.cutShiftSec = sh; q.crossfadeSec = 0.03;
                run (q, s, sr, plan); CHECK (std::abs (plan.outLength - step * 4 * (16 - n)) < 3);
            }
        Params all; all.cut.fill (true); run (all, s, sr, plan); CHECK (plan.outLength == 0);
        Params none; auto o = run (none, s, sr, plan); CHECK (plan.segments.size() == 1 && plan.outLength == std::llround (step * 64));
        std::vector<float> tiny (10, 1.f); run (p, tiny, sr, plan); CHECK (plan.outLength == 0);
        std::vector<float> empty; run (p, empty, sr, plan); CHECK (plan.outLength == 0);
    }
    { // a track that ends mid-bar must still report the true tempo, and lose nothing
        const double step = 15 / 135.978 * sr;
        for (double len : { 2010.0, 2011.4, 2005.5, 2017.0 })
        {
            std::vector<float> s ((size_t) (len * step), 1.f);
            auto p = cutEvery ({ 3, 7, 11, 15 }); p.bpm = 135.978;
            run (p, s, sr, plan);
            CHECK (plan.grid.steps % 16 == 0 && plan.grid.steps > len - 1);
            CHECK (std::abs (plan.outputBpm (sr) - 135.978 * 4 / 3) < 0.0005);
        }
    }
    { // slice size: the same pattern on finer or coarser slices, same shrink, same final tempo
        const double bar = 240 / 170.0 * sr; std::vector<float> s ((size_t) std::llround (bar * 8));
        for (int per : { 8, 16, 32, 64 })
        {
            const double step = bar / per;
            for (size_t i = 0; i < s.size(); ++i) s[i] = (float) std::floor ((i + 0.5) / step);
            auto p = cutEvery ({ 3, 7, 11, 15 }); p.bpm = 170; p.slicesPerBar = per;
            auto o = run (p, s, sr, plan);
            CHECK (plan.grid.steps == per * 8);
            CHECK (std::abs ((double) plan.outLength - bar * 6) < 2);
            CHECK (std::abs (plan.outputBpm (sr) - 170 * 4 / 3.0) < 0.01);
            for (int k = 0; k < per * 6; ++k) { const int want = k / 3 * 4 + (k % 3 == 2 ? 3 : k % 3); CHECK (o[(size_t) ((k + 0.5) * step)] == want); }
        }
    }
    { // loop mode: N bars means exactly 16N equal slices, whatever the tempo, and an offset wraps round
        std::vector<float> s (220499); const double step = s.size() / 64.0;
        for (size_t i = 0; i < s.size(); ++i) s[i] = (float) std::floor (i / step);
        auto p = cutEvery ({ 3, 7, 11, 15 }); p.loop = true; p.bars = 4;
        auto o = run (p, s, sr, plan);
        CHECK (plan.grid.steps == 64 && plan.outLength == std::llround (step * 48));
        CHECK (o[(size_t) (2.5 * step)] == 3 && o[(size_t) (47.5 * step)] == 63);
        p.startSec = step / sr;
        o = run (p, s, sr, plan);
        CHECK (o[(size_t) (0.5 * step)] == 1 && o[(size_t) (47.5 * step)] == 0);
    }
    { // an uncut intro of any length: untouched, then the shuffle starts on a bar line and never drifts
        const double step = 15 / 127.3 * sr;
        for (double intro : { 0.4, 7.0, 16.0, 45.7 })
            for (int per : { 16, 32 }) for (double sh : { 0.0, 0.03, -0.03 })
            {
                const auto lead = (int64_t) std::llround (intro * step);
                std::vector<float> s ((size_t) (lead + std::llround (step * 640)));
                for (size_t i = 0; i < s.size(); ++i) s[i] = (float) i + 1;
                auto p = cutEvery ({ 3, 7, 11, 15 }); p.bpm = 127.3; p.slicesPerBar = per; p.startSec = lead / sr; p.keepIntro = true; p.cutShiftSec = sh;
                auto o = run (p, s, sr, plan); const auto at = (int64_t) std::llround (plan.grid.introLength());
                if (intro < 0.5) { CHECK (plan.grid.introSteps == (lead > plan.grid.step / 2 ? per : 0)); if (plan.grid.introSteps == 0) continue; }
                CHECK (plan.grid.introSteps % per == 0 && plan.grid.introSteps * (16.0 / per) >= intro - 0.05 && plan.grid.introSteps * (16.0 / per) < intro + 16.1);
                CHECK (std::abs (plan.outputBpm (sr) - 127.3 * 4 / 3) < 0.001);
                for (int64_t i = 0; i < at - 2 - (sh < 0 ? 1500 : 0); i += 97) { const auto from = i - (at - lead); CHECK (std::abs (o[(size_t) i] - (from >= 0 ? (float) from + 1 : 0)) <= 1.01f); }
                for (int bar = 0; bar < 39; ++bar) { const double out = plan.outAt (plan.grid.introBeats() + bar * 4), src = lead + bar * 16 * step; if (sh == 0) CHECK (std::abs (o[(size_t) std::llround (out)] - src) < 4); CHECK (std::abs (plan.beatAt (out) - plan.grid.introBeats() - bar * 4) < 1e-6); }
            }
        std::vector<float> s ((size_t) (step * 64)); Params all; all.cut.fill (true); all.keepIntro = true; all.startSec = step * 16 / sr; all.bpm = 127.3; run (all, s, sr, plan); CHECK (plan.outLength == 0);
    }
    { // reverb: only the moment before each cut rings on. Nothing else, and never the removed audio
        const double step = 15 / 120.0 * sr; const auto at = [&] (double s16) { return (size_t) std::llround (s16 * step); };
        auto wet = [&] (Params p, const std::vector<float>& s, double amount, int channel = 0) { plan = makePlan (p, (int64_t) s.size(), sr); std::vector<float> o ((size_t) plan.outLength); p.reverb = amount; addReverb (plan, p, sr, s.data(), (int64_t) s.size(), channel, o.data()); return o; };
        auto power = [&] (const std::vector<float>& v, double fromSec, double toSec) { double e = 0; const auto a = (size_t) (fromSec * sr), b = std::min (v.size(), (size_t) (toSec * sr)); for (size_t i = a; i < b; ++i) e += v[i] * v[i]; return e / (double) (b - a); };
        auto noise = [seed = 1u] () mutable { seed = seed * 1664525u + 1013904223u; return (float) ((double) seed / 4294967296.0 - 0.5); };
        auto p = cutEvery ({ 3 }); p.bpm = 120;
        std::vector<float> s (at (64)); for (size_t i = at (0); i < at (2); ++i) s[i] = noise(); // sound, then a cut, then silence
        const double join = 2 * step / sr;
        auto w = wet (p, s, 1);
        CHECK (wet (p, s, 0) == std::vector<float> (w.size()));                            // 0% adds nothing at all
        CHECK (power (w, 0, join - 0.091) == 0);                                           // nothing until the cut comes
        CHECK (power (w, join, join + 0.04) > 1e-4);                                       // it carries on past the join
        CHECK (power (w, join + 0.2, join + 0.25) < 0.05 * power (w, join, join + 0.04));  // but not for long
        CHECK (power (w, join + 0.6, join + 1.2) < 1e-4 * power (w, join, join + 0.04));
        auto half = wet (p, s, 0.5); CHECK (std::abs (power (half, 0, 2) / power (w, 0, 2) - 0.25) < 1e-4);
        CHECK (wet (p, s, 1, 1) != w);                                                     // the two sides differ
        std::vector<float> gone (at (64)); for (size_t i = at (2) + 1; i < at (3); ++i) gone[i] = noise(); // sound only where it is cut
        CHECK (power (wet (p, gone, 1), 0, 4) == 0);
        auto none = p; none.cut.fill (false); CHECK (power (wet (none, s, 1), 0, 4) == 0);  // no cuts, no reverb
        // A loop's last tail runs into its first bar, just as if it had already gone round
        auto q = cutEvery ({ 3, 7, 11, 15 }); q.loop = true; q.bars = 1; std::vector<float> one (at (16)); for (auto& x : one) x = noise();
        std::vector<float> four; for (int i = 0; i < 4; ++i) four.insert (four.end(), one.begin(), one.end());
        const auto a = wet (q, one, 1); q.bars = 4; const auto b = wet (q, four, 1); float diff = 0;
        for (size_t i = 0; i < a.size(); ++i) diff = std::max (diff, std::abs (a[i] - b[a.size() + i])); std::printf ("reverb loop seam difference %.5f\n", diff); CHECK (diff < 0.002f);
        CHECK (std::abs (a.front() - a.back()) < 0.2f);
        // An uncut intro stays as it was
        auto t = cutEvery ({ 3, 7, 11, 15 }); t.keepIntro = true; t.startSec = 40 * step / sr; std::vector<float> song (at (200)); for (auto& x : song) x = noise();
        const auto c = wet (t, song, 1); CHECK (power (c, 0, plan.grid.introLength() / sr) == 0); CHECK (power (c, plan.grid.introLength() / sr, 8) > 1e-4);
        for (double rate : { 8000.0, 48000.0, 192000.0 }) { Room room (rate, 0); float m = 0; for (int i = 0; i < (int) rate * 3; ++i) { m = room.next (i < 2000 ? noise() : 0); CHECK (std::abs (m) < 8); if (! (std::abs (m) < 8)) break; } CHECK (std::abs (m) < 1e-5f); }
    }
    CHECK (labelledBpm ("Song 126bpm") == 126); CHECK (labelledBpm ("x_127.5 BPM") == 127.5); CHECK (labelledBpm ("Beat 710") == 0);
    std::printf (fails ? "%d FAILED\n" : "engine: all passed\n", fails);
    return fails != 0;
}
