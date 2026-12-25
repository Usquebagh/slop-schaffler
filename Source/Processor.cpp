#include "Processor.h"
#include "Editor.h"
#include "lame.h"
using namespace juce;

namespace
{
constexpr int taps = 16, phases = 512;
constexpr size_t maxEmbedded = 12 * 1024 * 1024; // small files travel inside the Live set

AudioProcessorValueTreeState::ParameterLayout layout()
{
    AudioProcessorValueTreeState::ParameterLayout l;
    auto dial = [&] (const char* id, const char* name, float lo, float hi, float step, float def, const char* unit)
    { l.add (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, NormalisableRange<float> (lo, hi, step), def, AudioParameterFloatAttributes().withLabel (unit))); };
    auto sw = [&] (const String& id, const String& name, bool def) { l.add (std::make_unique<AudioParameterBool> (ParameterID { id, 1 }, name, def)); };

    dial ("bpm", "BPM", 40, 250, 0.001f, 120, "BPM");
    sw ("loopmode", "Loop Mode", false);
    l.add (std::make_unique<AudioParameterInt> (ParameterID { "bars", 1 }, "Loop Bars", 1, 64, 4));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "slice", 1 }, "Slice", StringArray { "1/8", "1/16", "1/32", "1/64" }, 1));
    dial ("start", "Offset", -150, 150, 0.1f, 0, "ms");
    dial ("end", "End", -150, 150, 0.1f, 0, "ms");
    dial ("shift", "Cut Position", -60, 60, 0.1f, 0, "ms");
    dial ("size", "Cut Size", 0, 100, 0.1f, 100, "%");
    dial ("fade", "Crossfade", 0, 30, 0.1f, 4, "ms");
    dial ("verb", "Reverb", 0, 100, 0.1f, 0, "%");
    dial ("gain", "Volume", -36, 12, 0.1f, 0, "dB");
    sw ("sync", "Project Tempo", false); // off: the sample's own tempo
    for (int i = 0; i < engine::patternLength; ++i)
        sw (ShuffleProcessor::cutId (i), "Cut Step " + String (i + 1), i % 4 == 2);
    return l;
}
}

void Clip::buildPeaks()
{
    const int n = audio.getNumSamples();
    peaks.resize ((size_t) (n / block + 1));
    for (size_t i = 0; i < peaks.size(); ++i)
    {
        const int from = (int) i * block, len = jmin (block, n - from);
        if (len <= 0) continue;
        auto r = audio.findMinMax (0, from, len);
        for (int c = 1; c < audio.getNumChannels(); ++c) r = r.getUnionWith (audio.findMinMax (c, from, len));
        peaks[i] = r;
    }
}

Range<float> Clip::range (int64 from, int64 to) const
{
    const int64 n = audio.getNumSamples();
    from = jlimit ((int64) 0, n, from); to = jlimit (from, n, to);
    if (to <= from) return {};
    Range<float> r;
    if (to - from < block * 2)
    {
        r = audio.findMinMax (0, (int) from, (int) (to - from));
        return audio.getNumChannels() > 1 ? r.getUnionWith (audio.findMinMax (1, (int) from, (int) (to - from))) : r;
    }
    for (auto i = from / block; i <= (to - 1) / block; ++i) r = r.getUnionWith (peaks[(size_t) i]);
    return r;
}

ShuffleProcessor::ShuffleProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", AudioChannelSet::stereo(), true)),
      Thread ("Slop Schaffler"), params (*this, nullptr, "params", layout())
{
    formats.registerBasicFormats();
    // Windowed-sinc table for clean playback at any sample rate or pitch
    sinc.resize ((phases + 1) * taps);
    for (int p = 0; p <= phases; ++p)
    {
        double sum = 0;
        for (int t = 0; t < taps; ++t)
        {
            const double x = t - (taps / 2 - 1) - (double) p / phases;
            const double w = 0.42 + 0.5 * std::cos (MathConstants<double>::pi * x / (taps / 2)) + 0.08 * std::cos (MathConstants<double>::twoPi * x / (taps / 2));
            const double v = std::abs (x) < 1e-9 ? 1 : std::abs (x) >= taps / 2 ? 0 : std::sin (MathConstants<double>::pi * x) / (MathConstants<double>::pi * x) * w;
            sinc[(size_t) (p * taps + t)] = (float) v; sum += v;
        }
        for (int t = 0; t < taps; ++t) sinc[(size_t) (p * taps + t)] /= (float) sum;
    }
    startThread();
}

ShuffleProcessor::~ShuffleProcessor()
{
    cancelPendingUpdate();
    stopThread (20000);
    cancelPendingUpdate();
}

//==============================================================================
engine::Params ShuffleProcessor::readParams() const
{
    auto v = [this] (const char* id) { return (double) params.getRawParameterValue (id)->load(); };
    engine::Params p;
    p.loop = v ("loopmode") > 0.5; p.bars = roundToInt (v ("bars"));
    p.bpm = v ("bpm"); p.slicesPerBar = 8 << roundToInt (v ("slice"));
    p.keepIntro = keepIntro && ! p.loop;
    p.startSec = anchor + v ("start") * 0.001; p.endNudgeSec = v ("end") * 0.001;
    p.cutShiftSec = v ("shift") * 0.001; p.cutSize = v ("size") * 0.01; p.crossfadeSec = v ("fade") * 0.001; p.reverb = v ("verb") * 0.01;
    for (int i = 0; i < engine::patternLength; ++i) p.cut[(size_t) i] = params.getRawParameterValue (cutId (i))->load() > 0.5f;
    return p;
}

void ShuffleProcessor::run()
{
    while (! threadShouldExit())
    {
        bool load;
        { const ScopedLock l (stateLock); load = request != nullptr; }
        if (load) { busy = true; doLoad(); }

        if (wantDetect.exchange (false) && sourceClip != nullptr)
        {
            busy = true;
            const auto& a = sourceClip->audio;
            std::vector<float> mono ((size_t) a.getNumSamples());
            for (int c = 0; c < a.getNumChannels(); ++c) FloatVectorOperations::addWithMultiply (mono.data(), a.getReadPointer (c), 1.0f / (float) a.getNumChannels(), a.getNumSamples());
            // With a start of shuffle set, listen only from there, and leave it where the user put it
            const bool fromStart = keepIntro;
            const int64 skip = fromStart ? jlimit ((int64) 0, (int64) mono.size() / 2, (int64) (anchor * sourceRate)) : 0;
            auto r = detect::analyse (mono.data() + skip, (int64) mono.size() - skip, sourceRate);
            if (fromStart) r.isLoop = false;
            const double seconds = (double) mono.size() / sourceRate;
            const ScopedLock l (stateLock);
            if (const double named = engine::labelledBpm (currentName.toStdString()); named > 0)
            {
                const double bars = seconds * named / 240;
                if (r.isLoop && bars > 0.95 && std::abs (bars - std::round (bars)) < 0.02) { r.bars = jlimit (1, 64, roundToInt (bars)); r.bpm = 240.0 * r.bars / seconds; }
                else if (std::abs (r.bpm - named) > 0.05) { r.isLoop = false; r.bpm = named; }
                r.confidence = 1;
            }
            found = { true, r.isLoop, jmax (1, r.bars), r.bpm };
            if (! fromStart) anchor = r.isLoop ? 0.0 : r.beatOneSec;
            status = r.confidence < 0.45 ? "Not sure of the tempo - check the BPM" : String();
            triggerAsyncUpdate();
        }

        auto p = readParams();
        { const ScopedLock l (stateLock); if (found.pending) { p.loop = found.loop; p.bars = found.bars; p.bpm = found.bpm; } }
        if (sourceClip != nullptr && (! haveRendered || ! (p == lastRendered)))
            doRender (p);
        busy = false;

        for (int i = keepAlive.size(); --i >= 0;)
            if (keepAlive.getObjectPointerUnchecked (i)->getReferenceCount() == 1) keepAlive.remove (i);
        wait (15);
    }
}

void ShuffleProcessor::handleAsyncUpdate()
{
    Found f;
    { const ScopedLock l (stateLock); f = found; }
    if (! f.pending) return;
    setParam ("loopmode", f.loop ? 1.0f : 0.0f);
    setParam ("bars", (float) f.bars);
    setParam ("bpm", (float) f.bpm);
    setParam ("start", 0); setParam ("end", 0);
    const ScopedLock l (stateLock);
    found.pending = false;
}

void ShuffleProcessor::doLoad()
{
    std::unique_ptr<Request> r;
    { const ScopedLock l (stateLock); r = std::move (request); status = "Reading " + r->name + "..."; }

    const bool fromSet = r->bytes.getSize() > 0;
    std::unique_ptr<AudioFormatReader> reader (fromSet ? formats.createReaderFor (std::make_unique<MemoryInputStream> (r->bytes, false))
                                                       : formats.createReaderFor (r->file));
    auto fail = [&] (const String& why) { const ScopedLock l (stateLock); status = why; };
    if (reader == nullptr)
        return fail (r->file.existsAsFile() ? "Can't read " + r->name : "File is missing: " + r->file.getFullPathName());
    if (reader->sampleRate <= 0 || (double) reader->lengthInSamples / reader->sampleRate > 20 * 60)
        return fail ("Too long: 20 minutes is the limit");

    Clip::Ptr clip = new Clip();
    clip->audio.setSize ((int) jlimit (1u, 2u, reader->numChannels), (int) reader->lengthInSamples);
    if (! reader->read (&clip->audio, 0, (int) reader->lengthInSamples, 0, true, true))
        return fail ("Can't read " + r->name);
    clip->buildPeaks();
    if (r->detect) keepIntro = false;
    sourceClip = clip; sourceRate = reader->sampleRate; haveRendered = false;

    MemoryBlock bytes = std::move (r->bytes);
    if (! fromSet && r->file.getSize() <= (int64) maxEmbedded) r->file.loadFileAsData (bytes);
    const ScopedLock l (stateLock);
    embedded = std::move (bytes); currentFile = r->file; currentName = r->name; status = {};
    if (r->detect) wantDetect = true;
}

void ShuffleProcessor::doRender (const engine::Params& p)
{
    Render::Ptr r = new Render();
    const auto& in = sourceClip->audio;
    r->source = sourceClip; r->sampleRate = sourceRate; r->params = p;
    { const ScopedLock l (stateLock); r->name = currentName; }
    r->plan = engine::makePlan (p, in.getNumSamples(), sourceRate);
    r->result = new Clip();
    r->result->audio.setSize (in.getNumChannels(), (int) r->plan.outLength);
    const ScopedNoDenormals quick;
    for (int c = 0; c < in.getNumChannels(); ++c)
    {
        engine::render (r->plan, p, sourceRate, in.getReadPointer (c), in.getNumSamples(), r->result->audio.getWritePointer (c));
        engine::addReverb (r->plan, p, sourceRate, in.getReadPointer (c), in.getNumSamples(), c, r->result->audio.getWritePointer (c));
    }
    r->result->buildPeaks();
    lastRendered = p; haveRendered = true;
    keepAlive.add (r.get());
    const SpinLock::ScopedLockType l (renderLock);
    std::swap (latest, r);
}

//==============================================================================
void ShuffleProcessor::setParam (const String& id, float value)
{
    auto* p = params.getParameter (id);
    const float n = p->convertTo0to1 (value);
    if (std::abs (p->getValue() - n) > 1e-9f) { p->beginChangeGesture(); p->setValueNotifyingHost (n); p->endChangeGesture(); }
}

void ShuffleProcessor::userSetBpm (double bpm)
{
    bpm = jlimit (40.0, 250.0, bpm);
    auto r = getRender();
    if (r != nullptr && r->params.loop)
    {
        // In a loop the length is fixed, so a tempo is really a number of bars.
        const double bars = r->source->audio.getNumSamples() / r->sampleRate * bpm / 240;
        if (bars > 0.9 && std::abs (bars - std::round (bars)) < 0.04 * bars) return userSetBars (roundToInt (bars));
        setParam ("loopmode", 0); // it doesn't fit: trust the typed tempo instead
    }
    setParam ("bpm", (float) bpm);
}

void ShuffleProcessor::userSetBars (int bars)
{
    bars = jlimit (1, 64, bars);
    setParam ("bars", (float) bars);
    if (auto r = getRender()) setParam ("bpm", (float) jlimit (40.0, 250.0, 240.0 * bars * r->sampleRate / r->source->audio.getNumSamples()));
}

void ShuffleProcessor::userSetLoopMode (bool loop)
{
    if (auto r = getRender(); r != nullptr && loop)
        userSetBars (jmax (1, roundToInt (r->source->audio.getNumSamples() / r->sampleRate * r->sourceBpm() / 240)));
    if (loop) anchor = 0;
    setParam ("loopmode", loop ? 1.0f : 0.0f);
}

void ShuffleProcessor::scaleTempo (double f)
{
    if (auto r = getRender())
    {
        if (r->params.loop) { if (const double b = r->params.bars * f; b >= 1) userSetBars (roundToInt (b)); }
        else if (const double b = r->sourceBpm() * f; b >= 40 && b <= 250) setParam ("bpm", (float) b);
    }
}

void ShuffleProcessor::moveBeatOne (double s) { anchor = s; updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true)); }
void ShuffleProcessor::redetect() { wantDetect = true; }

void ShuffleProcessor::setShuffleStart (double s)
{
    if (! keepIntro) anchorBefore = anchor.load();
    anchor = jmax (0.0, s); keepIntro = true;
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

void ShuffleProcessor::clearShuffleStart()
{
    if (! keepIntro) return;
    keepIntro = false; anchor = anchorBefore.load();
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

double ShuffleProcessor::nearestHit (const Render& r, double seconds, double window)
{
    const auto& a = r.source->audio;
    const int hop = jmax (1, roundToInt (r.sampleRate * 0.001));
    const int from = roundToInt ((seconds - window) * 1000) - 6, count = roundToInt (window * 2000) + 16;
    std::vector<float> e ((size_t) count);
    for (int i = 0; i < count; ++i)
    {
        const int at = (from + i) * hop;
        if (at >= 0 && at + hop <= a.getNumSamples())
            for (int c = 0; c < a.getNumChannels(); ++c) e[(size_t) i] = jmax (e[(size_t) i], a.getMagnitude (c, at, hop));
    }
    int best = -1; float rise = 0, before = 0;
    for (int i = 5; i + 5 < count; ++i)
    {
        float was = 0, now = 0;
        for (int k = 1; k <= 5; ++k) { was = jmax (was, e[(size_t) (i - k)]); now = jmax (now, e[(size_t) (i + k - 1)]); }
        if (now - was > rise + 1e-6f) { rise = now - was; before = was; best = i; }
    }
    if (best < 0 || rise < 0.05f || rise < before * 0.4f) return seconds;
    // Walk to where the hit first rises out of what came before
    while (best < count - 1 && e[(size_t) best] < before + rise * 0.1f) ++best;
    return (from + best) * hop / r.sampleRate;
}

double ShuffleProcessor::moved (const engine::Plan& a, const engine::Plan& b, double f)
{
    const double ia = a.grid.introBeats(), ib = b.grid.introBeats(), ta = a.grid.beats(), tb = b.grid.beats(), at = f * ta;
    if (ta <= 0 || tb <= 0) return 0;
    const double to = at < ia ? at / ia * ib : ib + (at - ia) / (ta - ia) * (tb - ib);
    return jlimit (0.0, 0.9999, to / tb);
}

bool ShuffleProcessor::canLoad (const String& p)
{
    return p.endsWithIgnoreCase (".wav") || p.endsWithIgnoreCase (".aif") || p.endsWithIgnoreCase (".aiff") || p.endsWithIgnoreCase (".flac")
        || p.endsWithIgnoreCase (".mp3") || p.endsWithIgnoreCase (".m4a") || p.endsWithIgnoreCase (".ogg") || p.endsWithIgnoreCase (".caf");
}

void ShuffleProcessor::loadFile (const File& f)
{
    setPreview (false);
    const ScopedLock l (stateLock);
    request = std::make_unique<Request> (Request { f, {}, f.getFileNameWithoutExtension(), true });
}

ShuffleProcessor::Export ShuffleProcessor::getExport() const
{
    Export e;
    e.render = getRender();
    if (e.render != nullptr)
    {
        e.project = params.getRawParameterValue ("sync")->load() > 0.5f;
        e.bpm = e.project ? projectBpm.load() : e.render->outputBpm();
    }
    e.gain = Decibels::decibelsToGain (params.getRawParameterValue ("gain")->load());
    return e;
}

String ShuffleProcessor::Export::fileName() const
{
    auto b = String (bpm, 2);
    if (b.containsChar ('.')) b = b.trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    return File::createLegalFileName (render->name + " shuffle " + b + "bpm");
}

File ShuffleProcessor::Export::named (const File& chosen, const String& ending)
{
    auto name = chosen.getFileName(), use = ending;
    for (bool again = true; again;)
    {
        again = false;
        for (auto* e : { ".wav", ".mp3" })
            if (name.length() > 4 && name.endsWithIgnoreCase (e)) { use = e; name = name.dropLastCharacters (4); again = true; }
    }
    return chosen.getSiblingFile (name + use);
}

namespace
{
// LAME at 320 kbps, the best MP3 allows
struct Mp3Writer
{
    Mp3Writer (OutputStream& o, double sr, int channels) : stream (o), start (o.getPosition()), lame (lame_init())
    {
        if (lame == nullptr) return;
        lame_set_errorf (lame, nullptr); lame_set_msgf (lame, nullptr); lame_set_debugf (lame, nullptr);
        lame_set_in_samplerate (lame, roundToInt (sr));
        if (sr > 48000) lame_set_out_samplerate (lame, 48000);
        lame_set_num_channels (lame, channels); lame_set_mode (lame, channels == 1 ? MONO : JOINT_STEREO);
        lame_set_brate (lame, 320); lame_set_quality (lame, 2);
        ok = lame_init_params (lame) >= 0;
    }
    ~Mp3Writer() { if (lame != nullptr) lame_close (lame); }
    bool write (const AudioBuffer<float>& a, int n)
    {
        data.resize ((size_t) (n * 5 / 4 + 7200));
        return ok && put (lame_encode_buffer_ieee_float (lame, a.getReadPointer (0), a.getReadPointer (a.getNumChannels() - 1), n, data.data(), (int) data.size()));
    }
    bool finish()
    {
        data.resize (7200);
        if (! ok || ! put (lame_encode_flush (lame, data.data(), (int) data.size()))) return false;
        // The first frame says exactly how long the audio is, so players can skip MP3's padding
        const auto size = lame_get_lametag_frame (lame, data.data(), data.size());
        const auto end = stream.getPosition();
        return size == 0 || (size <= data.size() && stream.setPosition (start) && stream.write (data.data(), size) && stream.setPosition (end));
    }
    bool put (int n) { return n >= 0 && stream.write (data.data(), (size_t) n); }
    OutputStream& stream; const int64 start; lame_global_flags* lame; std::vector<unsigned char> data; bool ok = false;
};
}

bool ShuffleProcessor::Export::write (const File& file) const
{
    if (render == nullptr || render->plan.outLength < 2 || bpm <= 0) return false;
    const auto& in = render->result->audio;
    const double sr = render->sampleRate;
    const int channels = in.getNumChannels(), inLen = in.getNumSamples();
    // Input samples per output sample. An uncut intro is still at the song's first tempo.
    Warp warp;
    warp.split = render->plan.grid.introLength();
    if (project) { warp.inc = bpm / render->outputBpm(); warp.introInc = warp.split > 0 ? bpm / render->sourceBpm() : warp.inc; }
    const bool stretch = std::abs (warp.inc - 1) > 5e-4 || std::abs (warp.introInc - 1) > 5e-4; // the same rule as playback
    const int outLen = stretch ? roundToInt (warp.until (0, inLen)) : inLen;

    TemporaryFile temp (file); // a failed or cancelled save never leaves half a file behind
    {
        std::unique_ptr<OutputStream> stream = temp.getFile().createOutputStream();
        if (stream == nullptr) return false;
        std::unique_ptr<Mp3Writer> mp3;
        std::unique_ptr<AudioFormatWriter> writer;
        if (file.hasFileExtension ("mp3")) mp3 = std::make_unique<Mp3Writer> (*stream, sr, channels);
        else if (writer = WavAudioFormat().createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (channels).withBitsPerSample (24)); writer == nullptr) return false;

        constexpr int size = 4096;
        AudioBuffer<float> out (channels, size);
        Stretcher s;
        AudioBuffer<float> feed;
        int64 fed = 0;
        // The stretcher needs audio from slightly ahead of what it is putting out
        auto needed = [&] (int64 at)
        {
            const double p = warp.advance (0, (double) at);
            const int lead = p >= warp.split ? s.outputSeekLength ((float) warp.inc) : (int) (s.inputLatency() + warp.advance (p, s.outputLatency()) - p);
            return (int64) std::llround (p) + lead;
        };
        auto fill = [&] (int count)
        {
            feed.setSize (channels, jmax (1, count), false, false, true);
            for (int c = 0; c < channels; ++c)
                for (int i = 0; i < count; ++i)
                {
                    int64 k = fed + i;
                    // A loop runs into its own start, so it stays seamless. A song ends.
                    if (render->params.loop) k %= inLen;
                    feed.setSample (c, i, k < inLen ? in.getSample (c, (int) k) : 0.0f);
                }
            fed += count;
        };
        if (stretch)
        {
            s.configure (channels, roundToInt (sr * 0.08), roundToInt (sr * 0.02)); // as in playback
            const int lead = (int) needed (0);
            fill (lead);
            s.outputSeek (feed.getArrayOfReadPointers(), lead);
        }
        for (int done = 0; done < outLen; done += size)
        {
            const int n = jmin (size, outLen - done);
            if (stretch)
            {
                fill ((int) (needed (done + n) - fed));
                s.process (feed.getArrayOfReadPointers(), feed.getNumSamples(), out.getArrayOfWritePointers(), n);
            }
            else for (int c = 0; c < channels; ++c) out.copyFrom (c, 0, in, c, done, n);
            out.applyGain (0, n, gain);
            if (! (mp3 != nullptr ? mp3->write (out, n) : writer->writeFromAudioSampleBuffer (out, 0, n))) return false;
        }
        if (mp3 != nullptr && ! mp3->finish()) return false;
    }
    return temp.overwriteTargetFileWithTemporary();
}

std::shared_ptr<ShuffleProcessor::ExportJob> ShuffleProcessor::startExport (const Export& e, const File& file)
{
    auto job = std::make_shared<ExportJob>();
    job->what = e; job->file = file;
    exporter.addJob ([job] { job->state = job->what.write (job->file) ? ExportJob::done : ExportJob::failed; });
    return job;
}

//==============================================================================
void ShuffleProcessor::getStateInformation (MemoryBlock& out)
{
    ValueTree t ("ShuffleCutter"); // the original name, so older sets still open
    t.appendChild (params.copyState(), nullptr);
    t.setProperty ("anchor", anchor.load(), nullptr);
    if (keepIntro) { t.setProperty ("intro", true, nullptr); t.setProperty ("anchorBefore", anchorBefore.load(), nullptr); }
    {
        const ScopedLock l (stateLock);
        t.setProperty ("file", (request != nullptr ? request->file : currentFile).getFullPathName(), nullptr);
        t.setProperty ("name", request != nullptr ? request->name : currentName, nullptr);
        if (request == nullptr && embedded.getSize() > 0) t.setProperty ("audio", embedded, nullptr);
    }
    MemoryOutputStream s (out, false);
    t.writeToStream (s);
}

void ShuffleProcessor::setStateInformation (const void* data, int size)
{
    auto t = ValueTree::readFromData (data, (size_t) size);
    if (! t.hasType ("ShuffleCutter")) return;
    if (auto p = t.getChildWithName ("params"); p.isValid()) params.replaceState (p);
    anchor = (double) t["anchor"]; anchorBefore = (double) t["anchorBefore"]; keepIntro = (bool) t["intro"];
    const String path = t["file"], name = t["name"];
    if (name.isEmpty()) return;
    const ScopedLock l (stateLock);
    found.pending = false;
    auto* bytes = t["audio"].getBinaryData();
    if (request == nullptr && sourceClip != nullptr && path == currentFile.getFullPathName() && (bytes == nullptr || *bytes == embedded)) return; // undo: same audio
    request = std::make_unique<Request> (Request { File::isAbsolutePath (path) ? File (path) : File(), bytes != nullptr ? *bytes : MemoryBlock(), name, false });
}

//==============================================================================
void ShuffleProcessor::prepareToPlay (double sr, int)
{
    hostRate = sr;
    for (auto& v : voices) v = {};
    mode = Mode::none; heldNote = -1; notesInCharge = false;
    // 80 ms blocks: long enough for clean bass, short enough to keep most of a kick's punch
    for (auto& s : stretchers) s.configure (2, roundToInt (sr * 0.08), roundToInt (sr * 0.02));
    readBuffer.setSize (2, stretchers[0].outputSeekLength ((float) maxStretch) + (int) (chunk * maxStretch) + 64);
    voiceBuffer.setSize (2, chunk);
    gainSmooth.reset (sr, 0.02);
    gainSmooth.setCurrentAndTargetValue (Decibels::decibelsToGain (params.getRawParameterValue ("gain")->load()));
}

ShuffleProcessor::Speed ShuffleProcessor::speedFor (const Render& r, double projectBpm, double pitch) const
{
    const double natural = r.sampleRate / hostRate * pitch;
    if (params.getRawParameterValue ("sync")->load() < 0.5f) return { natural, natural, natural };
    const double uncut = r.plan.grid.length() / r.plan.grid.beats(); // samples per beat
    auto tempo = [&] (double perBeat) { return jlimit (natural / maxStretch, natural * maxStretch, perBeat * projectBpm / 60 / hostRate); };
    const double main = tempo (playOriginal ? uncut : r.plan.samplesPerBeat());
    return { main, r.plan.grid.introSteps > 0 ? tempo (uncut) : main, natural };
}

void ShuffleProcessor::stopVoice()
{
    auto& v = voices[(size_t) current];
    if (v.active) v.envStep = (float) (-1.0 / (0.004 * hostRate));
}

int ShuffleProcessor::claimStretcher()
{
    for (int i = 0; i < (int) stretchers.size(); ++i)
        if (std::none_of (voices.begin(), voices.end(), [i] (auto& v) { return v.active && v.stretcher == i; })) return i;
    // All busy: take the one that has faded out furthest
    Voice* quietest = nullptr;
    for (auto& v : voices)
        if (v.active && v.stretcher >= 0 && (quietest == nullptr || v.env < quietest->env)) quietest = &v;
    quietest->active = false;
    return quietest->stretcher;
}

void ShuffleProcessor::startVoice (Mode m, double fraction, Speed speed, float gain, bool fadeIn)
{
    auto r = voices[(size_t) current].render; // set by processBlock
    stopVoice();
    current = (current + 1) % (int) voices.size();
    auto& v = voices[(size_t) current];
    v.active = false; v.stretcher = -1;
    v.render = r; v.original = playOriginal; v.gain = gain; v.readInc = speed.readInc;
    v.warp = { r != nullptr && ! v.original ? r->plan.grid.introLength() : 0.0, speed.introInc, speed.inc };
    v.pos = r != nullptr && v.length() > 1 ? v.posAt (fraction * v.beats()) : 0;
    v.env = fadeIn ? 0.0f : 1.0f;
    v.envStep = fadeIn ? (float) (1.0 / (0.004 * hostRate)) : 0.0f;
    mode = m;
    if (r == nullptr || v.length() <= 1) return;
    if (speed.needsStretch())
    {
        const int s = claimStretcher();
        const int lead = jmin (readBuffer.getNumSamples(), stretchers[(size_t) s].outputSeekLength ((float) (v.rate() / v.readInc)));
        v.readPos = v.pos;
        read (v, v.readPos, v.readInc, readBuffer.getArrayOfWritePointers(), lead);
        stretchers[(size_t) s].outputSeek (readBuffer.getArrayOfReadPointers(), lead); // no added latency: the first sample out is the hit itself
        v.ahead = lead * v.readInc;
        v.stretcher = s;
    }
    v.active = true;
}

// Reads the clip, looping round, at any speed
void ShuffleProcessor::read (const Voice& v, double& pos, double inc, float* const* dest, int count) const
{
    const auto& a = v.original ? v.render->source->audio : v.render->result->audio;
    const double len = v.length();
    const int64 n = a.getNumSamples(), wrap = (int64) std::llround (len);
    const int64 base = v.original ? (int64) std::llround (v.render->plan.grid.start) : 0;
    const float* in[2] { a.getReadPointer (0), a.getReadPointer (a.getNumChannels() > 1 ? 1 : 0) };
    for (int i = 0; i < count; ++i)
    {
        const auto ip = (int64) std::floor (pos);
        const double frac = pos - (double) ip;
        const int ph = (int) (frac * phases);
        const float mix = (float) (frac * phases - ph);
        const float* t0 = &sinc[(size_t) (ph * taps)];
        for (int c = 0; c < 2; ++c)
        {
            float s = 0;
            for (int t = 0; t < taps; ++t)
            {
                int64 k = ip + t - (taps / 2 - 1);
                if (k < 0) k += wrap; else if (k >= wrap) k -= wrap;
                k += base;
                if (k >= 0 && k < n) s += in[c][k] * (t0[t] + mix * (t0[t + taps] - t0[t]));
            }
            dest[c][i] = s;
        }
        pos += inc;
        while (pos >= len) pos -= len;
    }
}

void ShuffleProcessor::renderVoice (Voice& v, AudioBuffer<float>& out, int start, int count)
{
    while (count > 0 && v.active)
    {
        int n = jmin (count, chunk);
        if (v.pos < v.warp.split && v.warp.introInc > 0) // change speed on the exact sample where the shuffle starts
            n = jlimit (1, n, (int) std::ceil (jmin (1e6, (v.warp.split - v.pos) / v.warp.introInc)));
        if (v.stretcher < 0)
            read (v, v.pos, v.rate(), voiceBuffer.getArrayOfWritePointers(), n);
        else
        {
            auto& s = stretchers[(size_t) v.stretcher];
            // Keep the read point exactly as far ahead as the stretcher needs, so nothing drifts
            const double next = v.warp.advance (v.pos, n), moves = next - v.pos;
            const double lead = s.inputLatency() * v.readInc + v.warp.advance (next, s.outputLatency()) - next;
            const int feed = jlimit (0, readBuffer.getNumSamples(), roundToInt ((moves + lead - v.ahead) / v.readInc));
            read (v, v.readPos, v.readInc, readBuffer.getArrayOfWritePointers(), feed);
            s.process (readBuffer.getArrayOfReadPointers(), feed, voiceBuffer.getArrayOfWritePointers(), n);
            v.ahead += feed * v.readInc - moves;
            v.pos = next;
            while (v.pos >= v.length()) v.pos -= v.length();
        }
        const float* in[2] { voiceBuffer.getReadPointer (0), voiceBuffer.getReadPointer (1) };
        float* o[2] { out.getWritePointer (0, start), out.getWritePointer (1, start) };
        for (int i = 0; i < n && v.active; ++i)
        {
            const float g = v.env * v.gain;
            o[0][i] += in[0][i] * g; o[1][i] += in[1][i] * g;
            if (v.envStep != 0)
            {
                v.env += v.envStep;
                if (v.env >= 1) { v.env = 1; v.envStep = 0; }
                else if (v.env <= 0) v.active = false;
            }
        }
        start += n; count -= n;
    }
}

void ShuffleProcessor::renderAll (AudioBuffer<float>& out, int start, int count)
{
    if (count > 0)
        for (auto& v : voices)
            if (v.active && v.render != nullptr) renderVoice (v, out, start, count);
}

void ShuffleProcessor::processBlock (AudioBuffer<float>& out, MidiBuffer& midi)
{
    ScopedNoDenormals nd;
    out.clear();
    const int n = out.getNumSamples();
    if (n == 0 || out.getNumChannels() < 2) return;

    double bpm = 120, ppq = 0; bool rolling = false;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            bpm = pos->getBpm().orFallback (120.0);
            if (! (bpm > 0 && std::isfinite (bpm))) bpm = 120;
            ppq = pos->getPpqPosition().orFallback (0.0);
            rolling = pos->getIsPlaying() && pos->getPpqPosition().hasValue() && std::isfinite (ppq);
        }

    auto notePitch = [this] { return mode == Mode::note && heldNote >= 0 ? std::exp2 ((heldNote - 60) / 12.0) : 1.0; };

    // Pick up new audio, crossfading if something is already playing
    {
        auto& v = voices[(size_t) current];
        const SpinLock::ScopedTryLockType l (renderLock);
        if (l.isLocked() && latest != nullptr && (v.render != latest || (v.active && v.original != playOriginal)))
        {
            const bool playing = v.active && v.envStep >= 0 && mode != Mode::none;
            double where = playing ? v.fraction() : 0;
            if (v.render != nullptr && v.render != latest)
            {
                if (playing) where = moved (v.render->plan, latest->plan, where);
                previewStart = moved (v.render->plan, latest->plan, previewStart);
            }
            const float g = v.gain;
            stopVoice();
            current = (current + 1) % (int) voices.size();
            auto& w = voices[(size_t) current];
            w.active = false; w.render = latest;
            if (playing && latest->plan.outLength > 1) startVoice (mode, where, speedFor (*latest, bpm, notePitch()), g, true); // beats line up, so the same fraction is the same beat
        }
    }
    auto r = voices[(size_t) current].render.get();

    const bool project = params.getRawParameterValue ("sync")->load() > 0.5f;
    const bool ready = r != nullptr && r->plan.outLength > 1;

    // At project tempo the song follows Live's play button. If the track has notes, they trigger it instead.
    if (! rolling || ! project) notesInCharge = mode == Mode::note;
    for (const auto meta : midi) if (meta.getMessage().isNoteOn()) notesInCharge = true;

    // The preview loops until stopped, so Live's play button must be able to take over from it
    if (project && rolling && ! wasRolling && mode == Mode::preview) previewWanted = false;
    wasRolling = rolling;

    int done = 0;
    if (! ready) { mode = Mode::none; if (previewWanted && r != nullptr) previewWanted = false; }
    else
    {
        const double beats = r->plan.grid.beats();
        const bool again = previewRestart.exchange (false);
        if (previewWanted && (again || mode != Mode::preview))
        {
            startVoice (Mode::preview, jlimit (0.0, 0.9999, previewStart.load()), speedFor (*r, bpm, 1), 1.0f, previewStart > 0);
            previewDone = 0;
        }
        else if (! previewWanted && mode == Mode::preview) { stopVoice(); mode = Mode::none; }

        // Follow changes of tempo while playing. Swapping stretching in or out needs a new voice.
        if (mode != Mode::none)
        {
            auto& v = voices[(size_t) current];
            const auto speed = speedFor (*r, bpm, notePitch());
            if (speed.needsStretch() != (v.stretcher >= 0)) startVoice (mode, v.fraction(), speed, v.gain, true);
            else { v.warp.inc = speed.inc; v.warp.introInc = speed.introInc; v.readInc = speed.readInc; }
        }

        if (mode == Mode::preview)
        {
            auto& v = voices[(size_t) current];
            // Go round the chosen bars until stopped, turning back on the exact sample. A song never runs past its end.
            const double most = previewBars * 4, from = jlimit (0.0, 0.9999, previewStart.load());
            const double span = r->params.loop ? most : jmin (most, (1 - from) * beats);
            auto beatsIn = [] (const Voice& w, int count) { return w.beatAt (w.warp.advance (w.pos, count)) - w.beatAt (w.pos); };
            const double turn = v.beatAt (v.pos) + span - previewDone; // the beat to go back at
            const double wait = jmax (0.0, v.warp.until (v.pos, v.posAt (turn)));
            if (wait >= n) previewDone += beatsIn (v, n);
            else if (const double laps = span / beats; r->params.loop && std::abs (laps - std::round (laps)) < 1e-9)
                previewDone += beatsIn (v, n) - span; // a short loop already comes back to the same place by itself
            else
            {
                done = (int) std::ceil (wait);
                const double late = jmax (0.0, previewDone + beatsIn (v, done) - span);
                renderAll (out, 0, done);
                startVoice (Mode::preview, jmin (0.9999, from + late / beats), speedFor (*r, bpm, 1), 1.0f, true);
                previewDone = late + beatsIn (voices[(size_t) current], n - done);
            }
        }
        else if (project && rolling && ! notesInCharge)
        {
            const double where = ppq / beats - std::floor (ppq / beats);
            const auto speed = speedFor (*r, bpm, 1);
            if (mode != Mode::transport) startVoice (Mode::transport, where, speed, 1.0f, where > 1e-5);
            auto& v = voices[(size_t) current];
            const double len = v.length();
            double err = v.posAt (where * beats) - v.pos;
            if (err > len / 2) err -= len; else if (err < -len / 2) err += len;
            if (std::abs (err) > 0.02 * r->sampleRate) startVoice (Mode::transport, where, speed, 1.0f, true); // the user jumped
            else // glide onto the exact position
            {
                v.warp.inc = jmax (0.0, speed.inc + err / n * 0.5);
                v.warp.introInc = jmax (0.0, speed.introInc + err / n * 0.5);
            }
        }
        else if (mode == Mode::transport) { stopVoice(); mode = Mode::none; }
    }

    for (const auto meta : midi)
    {
        const auto msg = meta.getMessage();
        const int at = jlimit (done, n, meta.samplePosition);
        if (msg.isNoteOn() && ready)
        {
            previewWanted = false;
            renderAll (out, done, at - done); done = at;
            heldNote = msg.getNoteNumber();
            startVoice (Mode::note, 0, speedFor (*r, bpm, std::exp2 ((heldNote - 60) / 12.0)), msg.getFloatVelocity(), false);
        }
        else if ((msg.isNoteOff() && msg.getNoteNumber() == heldNote) || msg.isAllNotesOff() || msg.isAllSoundOff())
        {
            renderAll (out, done, at - done); done = at;
            if (mode == Mode::note) { stopVoice(); mode = Mode::none; }
            heldNote = -1;
        }
    }
    renderAll (out, done, n - done);

    projectBpm = bpm;
    gainSmooth.setTargetValue (Decibels::decibelsToGain (params.getRawParameterValue ("gain")->load()));
    gainSmooth.applyGain (out, n);
    auto& v = voices[(size_t) current];
    playhead = v.active && mode != Mode::none ? v.fraction() : -1.0;
}

AudioProcessorEditor* ShuffleProcessor::createEditor() { return new ShuffleEditor (*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ShuffleProcessor(); }
