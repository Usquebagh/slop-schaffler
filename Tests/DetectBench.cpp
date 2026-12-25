// Usage: DetectBench < list of "truth<TAB>raw 44.1k mono f32 path<TAB>name"
// Scores loops as they are, then 4-minute songs built from the drum loops.
#include "../Source/Detect.h"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <future>
int main()
{
    struct Item { double bpm; std::string path, name; };
    std::vector<Item> items; std::string line;
    while (std::getline (std::cin, line)) { std::stringstream s (line); std::string b, p, n; std::getline (s, b, '\t'); std::getline (s, p, '\t'); std::getline (s, n); items.push_back ({ std::stod (b), p, n }); }
    struct Out { bool drums = false, usable = false, songUsable = false; detect::Result loop, song; double truthOne = 0; };
    std::vector<Out> outs (items.size()); std::atomic<size_t> next { 0 }; std::vector<std::future<void>> th;
    for (int t = 0; t < 8; ++t) th.push_back (std::async (std::launch::async, [&] {
        for (size_t i; (i = next++) < items.size();)
        {
            auto& it = items[i]; auto& o = outs[i];
            std::ifstream f (it.path, std::ios::binary | std::ios::ate); std::vector<float> x ((size_t) f.tellg() / 4); f.seekg (0); f.read ((char*) x.data(), (long) x.size() * 4);
            const double sr = 44100, bars = (double) x.size() / sr * it.bpm / 240;
            if (std::abs (bars - std::round (bars)) > 0.02 || bars < 0.9) continue; // not cut to whole bars: no ground truth
            o.usable = true;
            for (auto k : { "Break", "Beat", "Drum", "Kick", "Full" }) o.drums |= it.name.find (k) != std::string::npos;
            o.loop = detect::analyse (x.data(), (int64_t) x.size(), sr);
            if (! o.drums) continue;
            // song: 0.2..1.6 s of silence, quiet 8 bar noise wash, then the loop repeated at its exact tempo
            o.songUsable = true; const double beat = 60 / it.bpm; o.truthOne = 0.2 + (double) (i % 8) * 0.2;
            const double loopLen = std::round (bars) * 4 * beat; std::vector<float> y ((size_t) (240 * sr)); unsigned s = 1;
            for (size_t j = (size_t) (o.truthOne * sr); j < y.size(); ++j) { s = s * 1664525 + 1013904223; y[j] = (float) (s >> 16) / 65536.f * .02f - .01f; }
            for (double p = o.truthOne + 32 * beat; p < 240; p += loopLen) { auto q = (size_t) (p * sr); for (size_t j = 0; j < x.size() && j < (size_t) (loopLen * sr) && q + j < y.size(); ++j) y[q + j] += x[j]; }
            o.song = detect::analyse (y.data(), (int64_t) y.size(), sr);
        } }));
    for (auto& t : th) t.get();
    int n = 0, ok = 0, oct = 0, nd = 0, okd = 0, ns = 0, oks = 0, octs = 0, ph = 0;
    for (size_t i = 0; i < items.size(); ++i)
    {
        auto& o = outs[i]; if (! o.usable) continue; const double T = items[i].bpm;
        auto is = [&] (double b, double tol) { return std::abs (b - T) < tol; };
        auto isOct = [&] (double b, double tol) { return std::abs (b * 2 - T) < tol || std::abs (b / 2 - T) < tol; };
        ++n; const bool good = is (o.loop.bpm, T * .02); ok += good; oct += isOct (o.loop.bpm, T * .02); if (o.drums) { ++nd; okd += good; }
        if (o.songUsable) { ++ns; const bool g = is (o.song.bpm, .02), oc = isOct (o.song.bpm, .04); oks += g; octs += oc;
            const double s16 = 15 / T; double e = std::fmod (o.song.beatOneSec - o.truthOne, 60 / T); if (e > 30 / T) e -= 60 / T; if (e < -30 / T) e += 60 / T; (void) s16;
            if ((g || oc) && std::abs (e) < .015) ++ph;
            if (! g || std::abs (e) >= .015) std::printf ("  song %-46s true %.0f got %.3f, beat off by %.0f ms, conf %.2f\n", items[i].name.c_str(), T, o.song.bpm, e * 1000, o.song.confidence); }
    }
    std::printf ("loops: %d/%d right (+%d half/double); drum loops %d/%d\nsongs: %d/%d within 0.02 BPM (+%d half/double), beat placed within 15 ms: %d\n", ok, n, oct, okd, nd, oks, ns, octs, ph);
}
