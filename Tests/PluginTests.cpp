// Runs the real plugin without a DAW. Args: files to load; screenshots and WAVs go in the last arg (a folder).
#include "../Source/Editor.h"
#include <CoreFoundation/CoreFoundation.h>
#include <cstdio>
#include <thread>
using namespace juce;
static int fails = 0;
#define CHECK(x) do { if (!(x)) { ++fails; std::printf ("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

struct Head : AudioPlayHead
{
    double ppq = 0, bpm = 120; bool playing = false;
    Optional<PositionInfo> getPosition() const override { PositionInfo p; p.setBpm (bpm); p.setPpqPosition (ppq); p.setIsPlaying (playing); return p; }
};
static void pump (int ms) { const auto end = Time::getMillisecondCounter() + (uint32) ms; while (Time::getMillisecondCounter() < end) CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.01, false); }
static AudioBuffer<float> play (ShuffleProcessor& p, int n, int block, MidiBuffer first = {}, Head* h = nullptr)
{
    AudioBuffer<float> all (2, n), b (2, block);
    for (int i = 0; i + block <= n; i += block)
    {
        MidiBuffer m; if (i == 0) m = first;
        p.processBlock (b, m);
        for (int c = 0; c < 2; ++c) all.copyFrom (c, i, b, c, 0, block);
        if (h) h->ppq += block / p.getSampleRate() * h->bpm / 60;
    }
    return all;
}
static float worst (const AudioBuffer<float>& a, const AudioBuffer<float>& b, int offB, int n)
{ float w = 0; for (int i = 0; i < n; ++i) w = jmax (w, std::abs (a.getSample (0, i) - b.getSample (0, offB + i))); return w; }
static bool waitFor (ShuffleProcessor& p, const String& name)
{
    for (int i = 0; i < 400; ++i) { pump (25); auto r = p.getRender(); if (r && r->name == name && ! p.isBusy()) { pump (150); return true; } }
    return false;
}
static void shot (ShuffleEditor& e, const File& f)
{ pump (120); f.deleteFile(); FileOutputStream o (f); PNGImageFormat().writeImageToStream (e.createComponentSnapshot (e.getLocalBounds(), true, 1.5f), o); }

// Strongest frequency near `about`, to a fraction of a Hz
static double pitchOf (const AudioBuffer<float>& a, int from, int n, double sr, double about)
{
    double best = 0, at = 0;
    for (double f = about * 0.6; f < about * 1.6; f += 0.25)
    {
        double re = 0, im = 0; const double w = MathConstants<double>::twoPi * f / sr;
        for (int i = 0; i < n; i += 4) { const double h = 0.5 - 0.5 * std::cos (MathConstants<double>::twoPi * i / n), x = a.getSample (0, from + i) * h; re += x * std::cos (w * i); im += x * std::sin (w * i); }
        if (const double m = re * re + im * im; m > best) { best = m; at = f; }
    }
    return at;
}

// Project tempo must change speed and never pitch
static void tempoTests (const File& out)
{
    const double sr = 44100, host = 48000; const int len = (int) (sr * 8); // 4 bars at 120
    AudioBuffer<float> tone (2, len), kicks (2, len); kicks.clear();
    for (int i = 0; i < len; ++i) for (int c = 0; c < 2; ++c) tone.setSample (c, i, 0.4f * (float) std::sin (MathConstants<double>::twoPi * 440 * i / sr));
    for (int b = 0; b < 16; ++b) for (int i = 0; i < 4000; ++i) for (int c = 0; c < 2; ++c) kicks.setSample (c, b * 22050 + i, 0.8f * (float) (std::exp (-i / 900.0) * std::cos (MathConstants<double>::twoPi * 70 * i / sr)));
    auto write = [&] (const char* n, AudioBuffer<float>& b) { auto f = out.getChildFile (n); f.deleteFile(); std::unique_ptr<OutputStream> o = f.createOutputStream(); auto w = WavAudioFormat().createWriterFor (o, AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (24)); w->writeFromAudioSampleBuffer (b, 0, len); return f; };
    const auto toneFile = write ("tone 120bpm.wav", tone), kickFile = write ("kicks 120bpm.wav", kicks);

    ShuffleProcessor p; Head h; p.setPlayHead (&h);
    auto set = [&] (const char* id, float v) { p.params.getParameter (id)->setValueNotifyingHost (v); };
    p.setRateAndBufferSizeDetails (host, 512); p.prepareToPlay (host, 512);
    p.loadFile (toneFile); CHECK (waitFor (p, "tone 120bpm"));
    for (auto* id : { "cut3", "cut7", "cut11", "cut15" }) set (id, 0);
    set ("sync", 1); pump (300);
    for (double bpm : { 90.0, 100.0, 120.0, 136.0, 174.0 })
    {
        h.bpm = bpm; h.ppq = 0; h.playing = true;
        auto a = play (p, 48000 * 2, 512, {}, &h);
        const double f = pitchOf (a, 24000, 48000, host, 440);
        std::printf ("  project %.0f BPM: tone %.2f Hz, level %.2f\n", bpm, f, a.getMagnitude (24000, 48000)); CHECK (std::abs (f - 440) < 0.6);
        h.playing = false; play (p, 4096, 512);
    }
    h.bpm = 90; // a note an octave up must sound an octave up, at the same tempo
    MidiBuffer up; up.addEvent (MidiMessage::noteOn (1, 72, 1.0f), 0);
    CHECK (std::abs (pitchOf (play (p, 96000, 512, up), 24000, 48000, host, 880) - 880) < 1);
    MidiBuffer off; off.addEvent (MidiMessage::noteOff (1, 72), 0); play (p, 4096, 512, off);
    // A sweep of the project tempo while playing: pitch holds, no jumps
    h.ppq = 0; h.playing = true; double f0 = 0;
    AudioBuffer<float> sweep (2, 512 * 400), b (2, 512);
    for (int i = 0; i < 400; ++i) { h.bpm = 100 + 0.2 * i; MidiBuffer m; p.processBlock (b, m); for (int c = 0; c < 2; ++c) sweep.copyFrom (c, i * 512, b, c, 0, 512); h.ppq += 512 / host * h.bpm / 60; }
    f0 = pitchOf (sweep, 150 * 512, 48000, host, 440); float jump = 0;
    for (int i = 5000; i < sweep.getNumSamples() - 1; ++i) jump = jmax (jump, std::abs (sweep.getSample (0, i + 1) - sweep.getSample (0, i)));
    std::printf ("  tempo sweep 100-180: tone %.2f Hz, biggest step %.3f (pure tone is 0.023)\n", f0, jump); CHECK (std::abs (f0 - 440) < 1); CHECK (jump < 0.05f);
    h.playing = false; play (p, 4096, 512);

    // Kicks: with the shuffle cut on, every kick must land on Live's beat
    p.loadFile (kickFile); CHECK (waitFor (p, "kicks 120bpm")); set ("cut3", 1); set ("cut7", 1); set ("cut11", 1); set ("cut15", 1); pump (300);
    for (double bpm : { 100.0, 120.0, 140.0 })
        for (int block : { 512, 64 })
        {
            h.bpm = bpm; h.ppq = 0; h.playing = true; double worst = 0;
            auto a = play (p, 48000 * 9, block, {}, &h);
            for (int k = 0; k < (int) (8.5 * bpm / 60); ++k)
            {
                const double want = k * 60 / bpm * host; const int from = jmax (0, (int) want - 2400); float m = 0; int at = from;
                for (int i = from; i < from + 4800; ++i) m = jmax (m, std::abs (a.getSample (0, i)));
                while (std::abs (a.getSample (0, at)) < 0.5f * m) ++at;
                worst = jmax (worst, std::abs (at - want) / host * 1000);
            }
            std::printf ("  project %.0f BPM, %d-sample blocks: worst kick %.1f ms off Live's beat\n", bpm, block, worst); CHECK (worst < 6);
            h.playing = false; play (p, 4096, block);
        }

    // MIDI clip in charge: Live's play button alone must not double it up
    h.playing = true; h.ppq = 0; MidiBuffer c3; c3.addEvent (MidiMessage::noteOn (1, 60, 1.0f), 0); play (p, 24064, 512, c3, &h);
    MidiBuffer c3off; c3off.addEvent (MidiMessage::noteOff (1, 60), 0); play (p, 4096, 512, c3off, &h);
    CHECK (play (p, 48128, 512, {}, &h).getMagnitude (0, 48128) == 0);
    h.playing = false; play (p, 4096, 512); h.playing = true; h.ppq = 0; CHECK (play (p, 24064, 512, {}, &h).getMagnitude (0, 24064) > 0.1f);
    { std::unique_ptr<ShuffleEditor> ed (static_cast<ShuffleEditor*> (p.createEditor())); pump (200); shot (*ed, out.getChildFile ("ui_project.png")); }
    const auto t0 = Time::getMillisecondCounterHiRes(); play (p, 48000 * 10, 512, {}, &h);
    std::printf ("  cpu while stretching: %.2f%%\n", (Time::getMillisecondCounterHiRes() - t0) / 100);
}

// The saved file must be what was heard: the dial settings from a real session, at project tempo
static void exportTest (const File& song, const File& out)
{
    ShuffleProcessor p; Head h; p.setPlayHead (&h); AudioFormatManager fm; fm.registerBasicFormats();
    auto set = [&] (const char* id, float v) { auto* q = p.params.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); };
    p.loadFile (song); CHECK (waitFor (p, song.getFileNameWithoutExtension()));
    set ("start", 36.7f); set ("end", -69.9f); set ("shift", 31.8f); set ("size", 70.4f); set ("gain", -3); set ("sync", 1); pump (400);
    auto r = p.getRender(); const double sr = r->sampleRate;
    p.setRateAndBufferSizeDetails (sr, 512); p.prepareToPlay (sr, 512);
    h.bpm = 136; h.ppq = 0; h.playing = true;
    auto heard = play (p, 512 * 2500, 512, {}, &h);
    const auto t0 = Time::getMillisecondCounterHiRes();
    auto job = p.startExport (p.getExport(), out.getChildFile (p.getExport().fileName() + ".wav"));
    while (job->state == ShuffleProcessor::ExportJob::working) pump (10);
    CHECK (job->state == ShuffleProcessor::ExportJob::done);
    std::unique_ptr<AudioFormatReader> rd (fm.createReaderFor (job->file)); CHECK (rd != nullptr); if (! rd) return;
    const double want = r->plan.grid.beats() * 60 / 136;
    std::printf ("  own tempo %.2f, saved as \"%s\" in %.1fs, %.3f s long (136 BPM means %.3f)\n", r->outputBpm(), job->file.getFileName().toRawUTF8(), (Time::getMillisecondCounterHiRes() - t0) / 1000, rd->lengthInSamples / sr, want);
    CHECK (std::abs (rd->lengthInSamples / sr - want) < 0.001); CHECK (job->file.getFileName().contains ("136bpm"));
    AudioBuffer<float> saved (2, (int) rd->lengthInSamples); rd->read (&saved, 0, saved.getNumSamples(), 0, true, true);
    double ab = 0, aa = 0, bb = 0; const int n = jmin (heard.getNumSamples(), saved.getNumSamples());
    for (int i = 0; i < n; ++i) { const double a = heard.getSample (0, i), b = saved.getSample (0, i); ab += a * b; aa += a * a; bb += b * b; }
    // The stretcher's wave phases depend on block size, so compare what the ear does: loudness
    // over time in lows and highs, and its timing, in every 2 second stretch
    double worstMatch = 1, worstLag = 0; const int hop = (int) (sr / 1000); // 1 ms
    for (int band = 0; band < 2; ++band)
    {
        auto env = [&] (const AudioBuffer<float>& x) { std::vector<double> e; double lp = 0, sum = 0, sm = 0; const double k = 1 - std::exp (-6.2832 * 200 / sr);
            for (int i = 0; i < n; ++i) { const double v = x.getSample (0, i); lp += k * (v - lp); const double q = band ? v - lp : lp; sum += q * q; if ((i + 1) % hop == 0) { sm += 0.15 * (std::sqrt (sum / hop) - sm); e.push_back (sm); sum = 0; } } return e; };
        const auto a = env (heard), b = env (saved);
        for (int s0 = 50; s0 + 2050 < (int) a.size(); s0 += 2000)
        {
            double top = -1; int lag = 0;
            for (int d = -40; d <= 40; ++d) { double ma = 0, mb = 0; for (int i = 0; i < 2000; ++i) { ma += a[(size_t) (s0 + i)]; mb += b[(size_t) (s0 + i + d)]; } ma /= 2000; mb /= 2000; double xy = 0, xx = 1e-12, yy = 1e-12;
                for (int i = 0; i < 2000; ++i) { const double u = a[(size_t) (s0 + i)] - ma, w = b[(size_t) (s0 + i + d)] - mb; xy += u * w; xx += u * u; yy += w * w; } if (const double c = xy / std::sqrt (xx * yy); c > top) { top = c; lag = d; } }
            worstMatch = jmin (worstMatch, top); worstLag = jmax (worstLag, (double) std::abs (lag));
        }
    }
    std::printf ("  saved vs heard over %.0f s: worst loudness match %.1f%%, worst timing gap %.0f ms, level %+.2f dB (raw waveform %.0f%%)\n", n / sr, 100 * worstMatch, worstLag, 10 * std::log10 (bb / aa), 100 * ab / std::sqrt (aa * bb));
    CHECK (worstMatch > 0.95); CHECK (worstLag <= 2); CHECK (std::abs (10 * std::log10 (bb / aa)) < 0.3);
    auto d = detect::analyse (saved.getReadPointer (0), saved.getNumSamples(), sr);
    std::printf ("  tempo detected in the saved file: %.3f\n", d.bpm);
    // Sample tempo still saves at its own speed
    set ("sync", 0); CHECK (std::abs (p.getExport().bpm - r->outputBpm()) < 1e-6);
}

// REVERB on a real song, and saving it as an MP3
static void reverbTest (const File& song, const File& out)
{
    AudioFormatManager fm; fm.registerBasicFormats();
    ShuffleProcessor p; Head h; p.setPlayHead (&h); p.loadFile (song); CHECK (waitFor (p, song.getFileNameWithoutExtension()));
    auto set = [&] (const char* id, float v) { auto* q = p.params.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); };
    const auto dry = p.getRender(); const double sr = dry->sampleRate; CHECK (dry->params.reverb == 0); // off until asked for
    MemoryBlock before; p.getStateInformation (before);
    const auto t0 = Time::getMillisecondCounterHiRes(); set ("verb", 35); while (p.getRender() == dry) pump (2);
    const auto wet = p.getRender(); const double took = Time::getMillisecondCounterHiRes() - t0;
    CHECK (wet->plan.outLength == dry->plan.outLength);
    const auto &d = dry->result->audio, &w = wet->result->audio; double dd = 0, xx = 0;
    for (int i = 0; i < d.getNumSamples(); ++i) { const double x = w.getSample (0, i) - d.getSample (0, i); xx += x * x; dd += d.getSample (0, i) * d.getSample (0, i); }
    std::printf ("  reverb 35%%: tail %.1f dB under the song, peak %.2f -> %.2f, redrawn in %.0f ms\n", 10 * std::log10 (xx / dd), d.getMagnitude (0, d.getNumSamples()), w.getMagnitude (0, w.getNumSamples()), took);
    CHECK (xx > 0); CHECK (xx < 0.05 * dd); CHECK (took < 2500);
    MemoryBlock st; p.getStateInformation (st); ShuffleProcessor q; q.setStateInformation (st.getData(), (int) st.getSize()); CHECK (waitFor (q, dry->name)); CHECK (q.getRender()->params == wet->params);
    // A set saved before the dial existed opens without reverb
    auto old = ValueTree::readFromData (before.getData(), before.getSize()); int removed = 0;
    std::function<void (ValueTree)> strip = [&] (ValueTree t) { for (int i = t.getNumChildren(); --i >= 0;) { if (t.getChild (i)["id"].toString() == "verb") { t.removeChild (i, nullptr); ++removed; } else strip (t.getChild (i)); } };
    strip (old); CHECK (removed == 1); { MemoryBlock m; { MemoryOutputStream o (m, false); old.writeToStream (o); }
      q.setStateInformation (m.getData(), (int) m.getSize()); pump (300); CHECK (waitFor (q, dry->name)); CHECK (q.getRender()->params == dry->params); }
    // Same sound in both formats, at the song's own tempo and at Live's
    for (float sync : { 0.0f, 1.0f })
    {
        h.bpm = 136; h.playing = true; set ("sync", sync); play (p, 1024, 512, {}, &h); h.playing = false;
        const auto e = p.getExport(); const auto wav = out.getChildFile (e.fileName() + " verb.wav"), mp3 = wav.withFileExtension ("mp3");
        bool okW = false, okM = false; const auto t1 = Time::getMillisecondCounterHiRes(); double ms = 0;
        { std::thread a ([&] { okW = e.write (wav); }), b ([&] { okM = e.write (mp3); ms = Time::getMillisecondCounterHiRes() - t1; }); a.join(); b.join(); } CHECK (okW); CHECK (okM);
        std::unique_ptr<AudioFormatReader> rw (fm.createReaderFor (wav)), rm (fm.createReaderFor (mp3)); CHECK (rw != nullptr && rm != nullptr); if (! rw || ! rm) return;
        const int n = jmin ((int) rw->lengthInSamples, (int) (sr * 20)); AudioBuffer<float> a (2, n), b (2, n + 4000); rw->read (&a, 0, n, 0, true, true); rm->read (&b, 0, n + 4000, 0, true, true);
        double best = 0; int lag = 0;
        for (int k = 0; k < 4000; ++k) { double ab = 0, bb = 1e-9, aa = 1e-9; for (int i = n / 2; i < n / 2 + 20000 && i < n; ++i) { const double u = a.getSample (0, i), v = b.getSample (0, i + k); ab += u * v; aa += u * u; bb += v * v; } if (const double c = ab / std::sqrt (aa * bb); c > best) { best = c; lag = k; } }
        std::printf ("  MP3 of \"%s\": %.1f MB (WAV %.1f), %.1f s to save, %.2f%% the same, starts %d samples in, %.3f s vs %.3f s\n", e.fileName().toRawUTF8(), mp3.getSize() / 1e6, wav.getSize() / 1e6, ms / 1000, best * 100, lag, rm->lengthInSamples / rm->sampleRate, rw->lengthInSamples / sr);
        CHECK (best > 0.995); CHECK (rm->sampleRate == sr); CHECK (mp3.getSize() < wav.getSize() / 3);
    }
    // Whatever name is typed, the file is what its name says
    auto name = [&] (const char* typed, const char* ending) { return ShuffleProcessor::Export::named (out.getChildFile (typed), ending).getFileName(); };
    CHECK (name ("lme.mp3.wav", ".wav") == "lme.mp3"); CHECK (name ("lme", ".wav") == "lme.wav"); CHECK (name ("lme.wav", ".wav") == "lme.wav"); CHECK (name ("a 150.67bpm", ".mp3") == "a 150.67bpm.mp3");
    CHECK (name ("lme.wav.mp3", ".mp3") == "lme.wav"); CHECK (name ("x.MP3", ".mp3") == "x.mp3"); CHECK (name (".mp3", ".mp3") == ".mp3.mp3");
}

// Mouse on the real window: what is clicked or scrolled to must be what plays
static void viewTests (const File& song, const File& out)
{
    ShuffleProcessor p; p.loadFile (song); CHECK (waitFor (p, song.getFileNameWithoutExtension()));
    auto r = p.getRender(); const double sr = r->sampleRate, bars = r->plan.grid.beats() / 4;
    p.setRateAndBufferSizeDetails (sr, 512); p.prepareToPlay (sr, 512);
    std::unique_ptr<ShuffleEditor> ed (static_cast<ShuffleEditor*> (p.createEditor())); pump (100);
    auto ev = [&] (float x, float y, float downX, bool dragged, ModifierKeys m = {}) { return MouseEvent (Desktop::getInstance().getMainMouseSource(), { x, y }, m, 0, 0, 0, 0, 0, ed.get(), ed.get(), Time::getCurrentTime(), { downX, y }, Time::getCurrentTime(), 1, dragged); };
    auto click = [&] (float x, float y) { ed->mouseDown (ev (x, y, x, false)); ed->mouseUp (ev (x, y, x, false)); };
    auto button = [&] (const String& t) { for (auto* c : ed->getChildren()) if (auto* b = dynamic_cast<TextButton*> (c); b && b->getButtonText() == t) return b; return (TextButton*) nullptr; };
    auto press = [&] (const String& t) { auto* b = button (t); CHECK (b != nullptr); if (b) b->onClick(); pump (50); };
    const float waveY = 170, mapY = 369, left = 14, width = 952;
    auto startsAt = [&] (double bar) { // the sound itself, not just the marker. Bars can start between two samples.
        play (p, 1024, 512); const double at = bar / bars * r->plan.outLength + 1024; const int n = 8192;
        const auto got = play (p, n, 512); const auto& a = r->result->audio; double best = 1e9, where = 0;
        for (double d = -8; d <= 8; d += 0.125)
        {
            const double q = at + d; const int k = (int) std::floor (q); const float f = (float) (q - k); double e = 0, t = 1e-12;
            for (int i = 0; i < n; ++i) { const double x = a.getSample (0, k + i) * (1 - f) + a.getSample (0, k + i + 1) * f, y = got.getSample (0, i); e += (x - y) * (x - y); t += x * x; }
            if (e / t < best) { best = e / t; where = d; }
        }
        std::printf ("  clicked bar %.0f: sound starts %.3f samples from it, %.2f%% different\n", bar + 1, where, 100 * best);
        return best < 0.02 && std::abs (where) < 1; };

    click (left + width * 3.5f / 8, waveY); CHECK (p.isPreviewing()); CHECK (startsAt (3)); // stopped: a click plays from there
    click (left + width * 5.5f / 8, waveY); CHECK (startsAt (5));                            // playing: a click jumps
    pump (60); shot (*ed, out.getChildFile ("ui_clicked.png"));
    press ("STOP"); play (p, 2048, 512); CHECK (! p.isPreviewing());

    ed->mouseDown (ev (left + width / 2, mapY, left + width / 2, false)); ed->mouseUp (ev (left + width / 2, mapY, left + width / 2, false));
    const double mid = std::round (bars / 2 - 4); CHECK (! p.isPreviewing()); CHECK (std::abs (p.previewFrom * bars - mid) < 1e-6);
    press ("PLAY 8 BARS"); CHECK (startsAt (mid)); pump (60); shot (*ed, out.getChildFile ("ui_scrolled.png"));
    // Scrolling away while it plays must not be pulled back, or change the sound
    MouseWheelDetails w {}; w.deltaY = -1;
    for (int i = 0; i < 4; ++i) ed->mouseWheelMove (ev (400, waveY, 400, false), w);
    const double looked = p.previewFrom * bars; CHECK (looked > mid + 10); play (p, 4096, 512); pump (100);
    CHECK (std::abs (p.playhead * bars - mid) < 1); CHECK (std::abs (p.previewFrom * bars - looked) < 1e-6);
    click (left + 2, waveY); CHECK (std::abs (p.previewFrom * bars - looked) < 1.01); CHECK (startsAt (std::round (p.previewFrom * bars)));
    press ("STOP"); play (p, 2048, 512);

    for (int want : { 16, 8 })
    {
        // It must go round for ever, landing on the exact sample each time
        press (String (want) + " BARS"); const double from = p.previewFrom * r->plan.outLength; press ("PLAY " + String (want) + " BARS");
        const double lap = want / bars * r->plan.outLength; const auto& a = r->result->audio;
        for (int64 at = 0; at < (int64) (3 * lap); at += 512)
        {
            play (p, 512, 512); double q = from + std::fmod (at + 512.0, lap); double err = std::abs (p.playhead * r->plan.outLength - q); err = jmin (err, std::abs (err - lap));
            if (err > 1) { CHECK (err <= 1); std::printf ("  lap %.2f: %.2f samples out\n", at / lap, err); break; }
        }
        CHECK (p.isPreviewing()); ignoreUnused (a); std::printf ("  %d BARS: 3 laps, never more than a sample out\n", want);
        press ("STOP"); play (p, 2048, 512); CHECK (play (p, 2048, 512).getMagnitude (0, 2048) == 0);
    }
    // Zooming keeps the marker, right out to the whole song and in to one beat
    const double before = p.previewFrom; for (int i = 0; i < 6; ++i) press ("-");
    shot (*ed, out.getChildFile ("ui_whole.png")); for (int i = 0; i < 14; ++i) press ("+");
    for (int i = 0; i < 3; ++i) ed->mouseMagnify (ev (400, waveY, 400, false), 0.5f);
    CHECK (juce::approximatelyEqual (before, p.previewFrom.load())); shot (*ed, out.getChildFile ("ui_zoomed.png"));
    // Near the end of a song it stops, rather than starting the song again
    p.previewFrom = (bars - 2) / bars; p.setPreview (true); double least = 1;
    for (int n = 0; n < (int) (5 / bars * r->plan.outLength / 512); ++n) { play (p, 512, 512); least = jmin (least, p.playhead.load()); }
    CHECK (p.isPreviewing()); CHECK (least >= (bars - 2.01) / bars);
    // Live's play button and MIDI notes both take over from a looping preview
    Head h; h.bpm = 136; p.setPlayHead (&h); auto* sync = p.params.getParameter ("sync"); sync->setValueNotifyingHost (1); play (p, 4096, 512, {}, &h);
    CHECK (p.isPreviewing()); h.playing = true; h.ppq = 16; play (p, 4096, 512, {}, &h); CHECK (! p.isPreviewing()); CHECK (std::abs (p.playhead * bars * 4 - h.ppq) < 0.05);
    p.setPreview (true); play (p, 4096, 512, {}, &h); CHECK (p.isPreviewing()); // and PLAY still works while Live runs
    h.playing = false; MidiBuffer m; m.addEvent (MidiMessage::noteOn (1, 60, 1.0f), 0); play (p, 4096, 512, m, &h); CHECK (! p.isPreviewing()); CHECK (p.playhead * bars < 1);
    p.setPlayHead (nullptr);
}

// A loose 5.3 s intro (a held note, no beat), then kicks at 120. The user marks the first kick.
static void introTests (const File& out)
{
    const double sr = 44100, host = 48000, intro = 5.3; const int len = (int) (sr * (intro + 16));
    AudioBuffer<float> a (2, len); a.clear();
    for (int i = 0; i < (int) (sr * intro); ++i) for (int c = 0; c < 2; ++c) a.setSample (c, i, 0.15f * (float) std::sin (MathConstants<double>::twoPi * 440 * i / sr));
    for (int b = 0; b < 32; ++b) for (int i = 0; i < 4000; ++i) for (int c = 0; c < 2; ++c) a.addSample (c, (int) (sr * intro) + b * 22050 + i, 0.8f * (float) (std::exp (-i / 900.0) * std::cos (MathConstants<double>::twoPi * 70 * i / sr)));
    auto f = out.getChildFile ("loose intro 120bpm.wav"); f.deleteFile();
    { std::unique_ptr<OutputStream> o = f.createOutputStream(); auto w = WavAudioFormat().createWriterFor (o, AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (24)); w->writeFromAudioSampleBuffer (a, 0, len); }

    ShuffleProcessor p; Head h; p.setPlayHead (&h); p.setRateAndBufferSizeDetails (host, 512); p.prepareToPlay (host, 512);
    p.loadFile (f); CHECK (waitFor (p, "loose intro 120bpm")); p.userSetLoopMode (false); p.moveBeatOne (0); pump (300);
    const auto plain = p.getRender(); CHECK (! p.hasShuffleStart() && plain->plan.grid.introSteps == 0); // by default it starts at the start
    std::unique_ptr<ShuffleEditor> ed (static_cast<ShuffleEditor*> (p.createEditor())); pump (100);
    auto ev = [&] (float x, float downX, bool dragged) { return MouseEvent (Desktop::getInstance().getMainMouseSource(), { x, 200 }, {}, 0, 0, 0, 0, 0, ed.get(), ed.get(), Time::getCurrentTime(), { downX, 200 }, Time::getCurrentTime(), 1, dragged); };
    auto button = [&] (const String& t) { for (auto* c : ed->getChildren()) if (auto* b = dynamic_cast<TextButton*> (c); b && b->getButtonText() == t) return b; return (TextButton*) nullptr; };
    const float kickX = 14 + 952 * (float) (intro / 16); // 8 bars at 120 in view
    auto placed = [&] { auto r = p.getRender(); const double s = r->params.startSec; std::printf ("  marker landed %.1f ms from the first kick, intro %d bars\n", (s - intro) * 1000, r->plan.grid.introSteps / 16); CHECK (std::abs (s - intro) < 0.003); CHECK (r->plan.grid.introSteps == 48); };

    // Way one: the button, then a click 3 pixels off. It must find the kick, and play from it.
    button ("START OF SHUFFLE")->onClick(); pump (60); CHECK (button ("CLICK FIRST BEAT") != nullptr); CHECK (! p.isPreviewing());
    ed->mouseDown (ev (kickX + 3, kickX + 3, false)); ed->mouseUp (ev (kickX + 3, kickX + 3, false)); pump (400); placed();
    CHECK (p.isPreviewing()); CHECK (std::abs (p.previewFrom * p.getRender()->plan.grid.beats() - 12) < 1e-6);
    play (p, 1024, 512); shot (*ed, out.getChildFile ("ui_intro.png")); p.setPreview (false); play (p, 4096, 512);
    // Pressing it again puts everything back
    button ("START OF SHUFFLE")->onClick(); pump (300); CHECK (p.getRender()->params == plain->params && p.getRender()->plan.outLength == plain->plan.outLength);
    // Way two: drag the marker from the start
    ed->mouseWheelMove (ev (400, 400, false), [] { MouseWheelDetails w {}; w.deltaY = 9; return w; }()); pump (60);
    ed->mouseDown (ev (15, 15, false)); ed->mouseDrag (ev (200, 15, true)); shot (*ed, out.getChildFile ("ui_dragging.png")); ed->mouseDrag (ev (kickX - 2, 15, true)); ed->mouseUp (ev (kickX - 2, 15, true)); pump (400); placed();
    p.setPreview (false); play (p, 4096, 512);

    auto r = p.getRender(); const double beats = r->plan.grid.beats();
    p.params.getParameter ("sync")->setValueNotifyingHost (1);
    auto kicksOnBeat = [&] (const AudioBuffer<float>& x, double rate, double bpm, int from, int count) {
        double worstMs = 0;
        for (int k = 0; k < count; ++k)
        {
            const double want = (from + k) * 60 / bpm * rate; const int s = (int) want - (int) (0.05 * rate); float m = 0; int at = s;
            for (int i = s; i < s + (int) (0.1 * rate) && i < x.getNumSamples(); ++i) m = jmax (m, std::abs (x.getSample (0, i)));
            CHECK (m > 0.4f); while (at < x.getNumSamples() - 1 && std::abs (x.getSample (0, at)) < 0.6f * m) ++at;
            worstMs = jmax (worstMs, std::abs (at - want) / rate * 1000);
        }
        return worstMs; };
    for (double bpm : { 100.0, 120.0, 140.0 })
    {
        h.bpm = bpm; h.ppq = 0; h.playing = true; pump (30);
        auto x = play (p, (int) (host * 40 * 60 / bpm) / 512 * 512, 512, {}, &h); // 40 beats, crossing from intro to shuffle at beat 12
        const double w1 = kicksOnBeat (x, host, bpm, 12, 26), hz = pitchOf (x, (int) (host * 6 * 60 / bpm), 48000, host, 440);
        const auto e = p.getExport(); const auto wav = out.getChildFile ("intro " + e.fileName() + ".wav"); CHECK (e.write (wav));
        AudioFormatManager fm; fm.registerBasicFormats(); std::unique_ptr<AudioFormatReader> rd (fm.createReaderFor (wav)); AudioBuffer<float> y (2, (int) rd->lengthInSamples); rd->read (&y, 0, y.getNumSamples(), 0, true, true);
        const double w2 = kicksOnBeat (y, sr, bpm, 12, 32);
        std::printf ("  at %.0f BPM: worst kick %.1f ms off Live's beat, saved file %.1f ms, intro note %.1f Hz\n", bpm, w1, w2, hz);
        CHECK (w1 < 7); CHECK (w2 < 7); CHECK (std::abs (hz - 440) < 0.6); CHECK (std::abs (y.getNumSamples() / sr - beats * 60 / bpm) < 0.001);
        h.playing = false; play (p, 4096, 512);
    }
    // At its own speed nothing is stretched: the intro then the shuffle, sample for sample
    p.params.getParameter ("sync")->setValueNotifyingHost (0); p.setRateAndBufferSizeDetails (sr, 512); p.prepareToPlay (sr, 512);
    MidiBuffer on; on.addEvent (MidiMessage::noteOn (1, 60, 1.0f), 0); const int n = (int) r->plan.outLength / 512 * 512;
    CHECK (worst (play (p, n, 512, on), r->result->audio, 0, n) < 1e-5f);
    MidiBuffer off; off.addEvent (MidiMessage::noteOff (1, 60), 0); play (p, 4096, 512, off);
    // Looping 8 bars across the join must stay the right length
    p.previewFrom = 4 / beats; p.setPreview (true); pump (20);
    const double lap = r->plan.outAt (36) - r->plan.outAt (4);
    for (int at = 0; at < (int) (2.5 * lap); at += 512) { play (p, 512, 512); const double q = std::fmod (at + 512.0, lap); double d = std::abs (r->plan.outAt (p.playhead * beats) - r->plan.outAt (4) - q); d = jmin (d, std::abs (d - lap)); if (d > 1.5) { CHECK (d <= 1.5); std::printf ("  lap %.2f: %.1f out\n", at / lap, d); break; } }
    p.setPreview (false); play (p, 4096, 512);
    // DETECT listens from the marker on, and leaves it alone
    p.redetect(); pump (1500); CHECK (p.hasShuffleStart()); CHECK (std::abs (p.getRender()->params.startSec - intro) < 0.003); CHECK (std::abs (p.getRender()->sourceBpm() - 120) < 0.05);
    // It is saved in the set, and a new file clears it
    MemoryBlock st; p.getStateInformation (st); ShuffleProcessor q; q.setStateInformation (st.getData(), (int) st.getSize()); CHECK (waitFor (q, "loose intro 120bpm")); CHECK (q.getRender()->params == p.getRender()->params);
    p.loadFile (out.getChildFile ("kicks 120bpm.wav")); CHECK (waitFor (p, "kicks 120bpm")); CHECK (! p.hasShuffleStart());
}

int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI init;
    const File out (String::fromUTF8 (argv[argc - 1]));
    if (argc == 2) { tempoTests (out); introTests (out); }
    for (int a = 1; a < argc - 1; ++a)
    {
        const File f (String::fromUTF8 (argv[a]));
        if (! f.existsAsFile()) { std::printf ("FAIL: no such file: %s\n", f.getFullPathName().toRawUTF8()); return 1; }
        exportTest (f, out); reverbTest (f, out);
        { ShuffleProcessor q; q.loadFile (f); waitFor (q, f.getFileNameWithoutExtension()); if (auto x = q.getRender(); x && ! x->params.loop) viewTests (f, out); }
        ShuffleProcessor p; Head h; p.setPlayHead (&h);
        std::unique_ptr<ShuffleEditor> ed (static_cast<ShuffleEditor*> (p.createEditor()));
        if (a == 1) shot (*ed, out.getChildFile ("empty.png"));
        const auto t0 = Time::getMillisecondCounterHiRes();
        p.loadFile (f); CHECK (waitFor (p, f.getFileNameWithoutExtension()));
        auto r = p.getRender(); if (! r) return 1;
        std::printf ("%s: loaded+analysed in %.1fs, %s, %.4f BPM -> %.4f, beat 1 %.4fs, %d 16ths\n", f.getFileName().toRawUTF8(), (Time::getMillisecondCounterHiRes() - t0) / 1000,
                     r->params.loop ? "LOOP" : "TRACK", r->sourceBpm(), r->outputBpm(), r->params.startSec, r->plan.grid.steps);
        shot (*ed, out.getChildFile ("ui" + String (a) + ".png"));

        // MIDI C3 at the file's own rate must play the rendered result bit for bit
        p.setRateAndBufferSizeDetails (r->sampleRate, 512); p.prepareToPlay (r->sampleRate, 512);
        MidiBuffer on; on.addEvent (MidiMessage::noteOn (1, 60, 1.0f), 0);
        play (p, 1024, 512);
        const int n = jmin (512 * 400, (int) r->plan.outLength / 512 * 512);
        CHECK (worst (play (p, n, 512, on), r->result->audio, 0, n) < 1e-5f);
        MidiBuffer off; off.addEvent (MidiMessage::noteOff (1, 60), 0);
        play (p, 4096, 512, off); CHECK (play (p, 2048, 512).getMagnitude (0, 2048) == 0);

        // Transport, at the output tempo: after a jump into the song it must sit on Live's grid
        p.params.getParameter ("sync")->setValueNotifyingHost (1);
        const double beats = r->plan.grid.beats();
        h.bpm = r->outputBpm(); h.ppq = std::round (0.8 * r->plan.outLength) * beats / r->plan.outLength; h.playing = true;
        const double at = h.ppq / beats * r->plan.outLength;
        auto s = play (p, 512 * 60, 512, {}, &h);
        float best = 9; for (int d = -2; d <= 2; ++d) { float w = 0; for (int i = 4096; i < s.getNumSamples(); ++i) { const int k = (int) std::llround (at) + d + i; if (k < r->plan.outLength) w = jmax (w, std::abs (s.getSample (0, i) - r->result->audio.getSample (0, k))); } best = jmin (best, w); }
        std::printf ("  transport worst sample error %.6f\n", best); CHECK (best < 0.002f);
        h.playing = false; p.params.getParameter ("sync")->setValueNotifyingHost (0); play (p, 4096, 512);

        // The preview loops; changing the pattern mid-play must not blow up
        p.setPreview (true);
        for (int blocks = 0; blocks < 3000; ++blocks) { const float m = play (p, 512, 512).getMagnitude (0, 512); if (! (m < 4)) { CHECK (m < 4); break; } if (blocks == 50) { p.params.getParameter ("cut4")->setValueNotifyingHost (1); pump (300); p.params.getParameter ("cut4")->setValueNotifyingHost (0); pump (300); } }
        CHECK (p.isPreviewing()); p.setPreview (false); play (p, 2048, 512); CHECK (play (p, 2048, 512).getMagnitude (0, 2048) == 0);

        // Slice dial: finer slices, same length and tempo
        for (int c : { 0, 2, 3 }) { p.params.getParameter ("slice")->setValueNotifyingHost ((float) c / 3); pump (300); auto x = p.getRender();
            CHECK (x->plan.grid.perBar == 8 << c); CHECK (std::abs (x->sourceBpm() - r->sourceBpm()) < 0.01); if (c == 2) shot (*ed, out.getChildFile ("ui_32nds.png")); }
        p.params.getParameter ("slice")->setValueNotifyingHost (1.0f / 3); pump (300);

        // Save and reopen the set
        p.params.getParameter ("fade")->setValueNotifyingHost (0.5f); pump (200);
        MemoryBlock st; p.getStateInformation (st);
        ShuffleProcessor q; q.setStateInformation (st.getData(), (int) st.getSize()); CHECK (waitFor (q, r->name));
        auto r1 = p.getRender(), r2 = q.getRender();
        CHECK (r2 && r1->params == r2->params && r1->plan.outLength == r2->plan.outLength);
        if (r2) CHECK (worst (r1->result->audio, r2->result->audio, 0, (int) jmin (r1->plan.outLength, r2->plan.outLength)) < 1e-6f);
        std::printf ("  saved set size %.1f MB\n", st.getSize() / 1e6);
        p.params.getParameter ("fade")->setValueNotifyingHost (4.0f / 30); pump (200);

        const auto ex = p.getExport(); const auto w = out.getChildFile (ex.fileName() + ".wav"); CHECK (ex.write (w)); CHECK (w.existsAsFile()); std::printf ("  wrote %s\n", w.getFileName().toRawUTF8());
        if (r->params.loop) { p.userSetBars (4); pump (300); CHECK (p.getRender()->plan.grid.steps == 64); std::printf ("  as 4 bars: %d slices\n", p.getRender()->plan.grid.steps); shot (*ed, out.getChildFile ("ui_4bars.png")); }
        else { p.userSetBpm (136); pump (400); CHECK (std::abs (p.getRender()->sourceBpm() - 136) < 1e-3); }
    }
    std::printf (fails ? "%d FAILED\n" : "plugin: all passed\n", fails);
    return fails != 0;
}
