#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "signalsmith-stretch.h"
#include "Detect.h"
#include "Engine.h"

// How a position moves through audio whose intro may run at a different rate from the rest
struct Warp
{
    double split = 0, introInc = 1, inc = 1; // rates are per output sample
    double advance (double p, double n) const
    {
        if (p >= split) return p + n * inc;
        const double left = (split - p) / introInc;
        return n <= left ? p + n * introInc : split + (n - left) * inc;
    }
    double until (double p, double target) const
    {
        return p < split && target > split ? (split - p) / introInc + (target - split) / inc : (target - p) / (p < split ? introInc : inc);
    }
};

// Audio plus the loudest/quietest points per block, for drawing
struct Clip : juce::ReferenceCountedObject
{
    using Ptr = juce::ReferenceCountedObjectPtr<Clip>;
    static constexpr int block = 256;
    juce::AudioBuffer<float> audio;
    std::vector<juce::Range<float>> peaks;
    void buildPeaks();
    juce::Range<float> range (juce::int64 from, juce::int64 to) const;
};

struct Render : juce::ReferenceCountedObject
{
    using Ptr = juce::ReferenceCountedObjectPtr<Render>;
    Clip::Ptr source, result;
    engine::Plan plan;
    engine::Params params;
    double sampleRate = 44100;
    juce::String name;
    double outputBpm() const { return plan.outputBpm (sampleRate); }
    double sourceBpm() const { return plan.grid.bpm (sampleRate); }
};

class ShuffleProcessor : public juce::AudioProcessor, private juce::Thread, private juce::AsyncUpdater
{
public:
    ShuffleProcessor();
    ~ShuffleProcessor() override;

    void prepareToPlay (double, int) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& l) const override { return l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo(); }
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Slop Schaffler"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // --- called by the editor ---
    void loadFile (const juce::File&);
    static bool canLoad (const juce::String& path);
    Render::Ptr getRender() const { const juce::SpinLock::ScopedLockType l (renderLock); return latest; }
    juce::String getStatus() const { const juce::ScopedLock l (stateLock); return status; }
    bool isBusy() const { return busy; }
    // Everything needed to write exactly what is being heard: tempo, pitch and volume
    struct Export
    {
        Render::Ptr render;
        double bpm = 0;
        bool project = false; // follow bpm, rather than the audio's own speed
        float gain = 1;
        juce::String fileName() const;
        bool write (const juce::File&) const; // WAV, or MP3 if the name ends in .mp3
        // The name to save as. An ending the user typed wins over the button's: "x.mp3.wav" means x.mp3
        static juce::File named (const juce::File& chosen, const juce::String& ending);
        bool operator== (const Export& o) const { return render == o.render && project == o.project && std::abs (bpm - o.bpm) < 1e-6 && juce::approximatelyEqual (gain, o.gain); }
    };
    using Stretcher = signalsmith::stretch::SignalsmithStretch<float>;
    struct ExportJob { Export what; juce::File file; enum State { working, done, failed }; std::atomic<int> state { working }; };
    Export getExport() const;
    std::shared_ptr<ExportJob> startExport (const Export&, const juce::File&); // runs in the background
    void userSetBpm (double);
    void userSetBars (int);
    void userSetLoopMode (bool);
    void scaleTempo (double factor);
    void moveBeatOne (double seconds);
    double getAnchor() const { return anchor; }
    void redetect();
    // Everything before this point plays uncut, and the shuffle's beat 1 is here
    void setShuffleStart (double seconds);
    void clearShuffleStart();
    bool hasShuffleStart() const { return keepIntro; }
    // The start of the nearest drum hit, or the same time if there is no clear hit within `window`
    static double nearestHit (const Render&, double seconds, double window);
    // The same musical place after the grid has changed
    static double moved (const engine::Plan& from, const engine::Plan& to, double fraction);

    void setPreview (bool on) { previewStart = previewFrom.load(); previewWanted = on; previewRestart = on; } // starts again if already playing
    bool isPreviewing() const { return previewWanted; }
    std::atomic<int> previewBars { 8 };
    std::atomic<double> previewFrom { 0 };   // 0..1 through the song
    std::atomic<bool> playOriginal { false };
    std::atomic<double> projectBpm { 120 };
    std::atomic<double> playhead { -1 };     // 0..1, or -1 when silent

    juce::AudioProcessorValueTreeState params;
    static juce::String cutId (int step) { return "cut" + juce::String (step + 1); }

private:
    struct Voice
    {
        Render::Ptr render;
        bool active = false, original = false, loop = true;
        double pos = 0;         // what is being heard, in samples of the clip
        Warp warp;              // how fast that moves: the tempo
        double readInc = 1;     // how fast audio is read: the pitch
        int stretcher = -1;     // in use when tempo and pitch differ
        double readPos = 0, ahead = 0; // the stretcher reads slightly ahead of what is heard
        float gain = 1, env = 1, envStep = 0;
        double rate() const { return pos < warp.split ? warp.introInc : warp.inc; }
        double beats() const { return render->plan.grid.beats(); }
        double posAt (double beat) const { return original ? beat / beats() * length() : render->plan.outAt (beat); }
        double beatAt (double p) const { return original ? p / length() * beats() : render->plan.beatAt (p); }
        double fraction() const { return beatAt (pos) / beats(); }
        double length() const { return original ? render->plan.grid.length() : (double) render->plan.outLength; }
    };
    enum class Mode { none, preview, note, transport };

    void run() override;
    void handleAsyncUpdate() override;
    void doLoad();
    void doRender (const engine::Params&);
    engine::Params readParams() const;
    void setParam (const juce::String& id, float value);
    struct Speed { double inc, introInc, readInc; bool needsStretch() const { return std::abs (inc / readInc - 1) > 5e-4 || std::abs (introInc / readInc - 1) > 5e-4; } };
    Speed speedFor (const Render&, double projectBpm, double pitch) const;
    void startVoice (Mode, double fraction, Speed, float gain, bool fadeIn);
    int claimStretcher();
    void read (const Voice&, double& pos, double inc, float* const* dest, int count) const;
    void stopVoice();
    void renderVoice (Voice&, juce::AudioBuffer<float>&, int start, int count);
    void renderAll (juce::AudioBuffer<float>&, int start, int count);

    juce::AudioFormatManager formats;
    mutable juce::SpinLock renderLock;
    Render::Ptr latest;
    juce::ReferenceCountedArray<Render> keepAlive; // so the audio thread never frees memory

    mutable juce::CriticalSection stateLock;
    struct Request { juce::File file; juce::MemoryBlock bytes; juce::String name; bool detect = true; };
    std::unique_ptr<Request> request;
    juce::File currentFile;
    juce::String currentName, status { "Drop a song or loop here" };
    juce::MemoryBlock embedded;
    Clip::Ptr sourceClip;
    double sourceRate = 44100;
    engine::Params lastRendered;
    bool haveRendered = false;
    std::atomic<bool> busy { false }, wantDetect { false };
    std::atomic<double> anchor { 0 }, anchorBefore { 0 };
    std::atomic<bool> keepIntro { false };

    struct Found { bool pending = false, loop = false; int bars = 4; double bpm = 120; } found;

    std::array<Voice, 8> voices;
    int current = 0;
    Mode mode = Mode::none;
    int heldNote = -1;
    bool wasRolling = false;
    bool notesInCharge = false; // once a note plays, notes drive playback until Live stops
    double hostRate = 44100, previewDone = 0;
    std::atomic<bool> previewWanted { false }, previewRestart { false };
    std::atomic<double> previewStart { 0 };
    juce::SmoothedValue<float> gainSmooth;
    std::vector<float> sinc;
    juce::ThreadPool exporter { 1 };

    static constexpr double maxStretch = 8;
    static constexpr int chunk = 256;
    std::array<Stretcher, 4> stretchers;
    juce::AudioBuffer<float> readBuffer, voiceBuffer;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ShuffleProcessor)
};
