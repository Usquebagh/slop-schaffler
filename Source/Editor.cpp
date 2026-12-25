#include "Editor.h"
using namespace juce;

namespace
{
const Colour bg (0xff1e2022), panel (0xff15171a), line (0xff3a3e43), text (0xffd8dadc), dim (0xff8b9096), keep (0xffffb347), cutCol (0xffe5484d), source (0xff7fb4c9);
Font font (float h, bool bold = false) { return Font (FontOptions (h, bold ? Font::bold : Font::plain)); }
// Songs are named by their round tempo, though a recording can run a hair off it
String friendlyTempo (double b) { return std::abs (b - std::round (b)) < 0.05 ? String (roundToInt (b)) : String (b, 2); }
String tempoText (double b) { auto s = String (b, 3); return s.trimCharactersAtEnd ("0").trimCharactersAtEnd ("."); }
}

Look::Look()
{
    setColour (Slider::textBoxTextColourId, text);
    setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
    setColour (Slider::textBoxHighlightColourId, keep.withAlpha (0.4f));
    setColour (Label::textColourId, dim);
    setColour (TextEditor::highlightColourId, keep.withAlpha (0.4f));
    setColour (TextEditor::textColourId, text);
    setColour (TextEditor::focusedOutlineColourId, keep);
    setColour (CaretComponent::caretColourId, keep);
}

void Look::drawRotarySlider (Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, Slider& s)
{
    auto r = Rectangle<int> (x, y, w, h).toFloat().withSizeKeepingCentre ((float) jmin (w, h) - 6, (float) jmin (w, h) - 6);
    const float rad = r.getWidth() / 2, a = a0 + pos * (a1 - a0);
    const float zero = a0 + (float) s.valueToProportionOfLength (jlimit (s.getMinimum(), s.getMaximum(), 0.0)) * (a1 - a0);
    Path track, value;
    track.addCentredArc (r.getCentreX(), r.getCentreY(), rad, rad, 0, a0, a1, true);
    value.addCentredArc (r.getCentreX(), r.getCentreY(), rad, rad, 0, jmin (zero, a), jmax (zero, a), true);
    g.setColour (line); g.strokePath (track, PathStrokeType (3));
    g.setColour (keep); g.strokePath (value, PathStrokeType (3));
    g.setColour (text);
    g.drawLine (Line<float> (r.getCentre().getPointOnCircumference (rad * 0.35f, a), r.getCentre().getPointOnCircumference (rad - 5, a)), 2);
}

void Look::drawButtonBackground (Graphics& g, Button& b, const Colour&, bool over, bool down)
{
    auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    const bool on = b.getToggleState(), isCut = b.getProperties().contains ("step");
    g.setColour (on ? (isCut ? cutCol : keep) : isCut ? Colour (0xff4a4436) : Colour (0xff2b2e32));
    g.fillRect (r);
    if (over || down) { g.setColour (Colours::white.withAlpha (down ? 0.16f : 0.07f)); g.fillRect (r); }
    if (b.hasKeyboardFocus (true)) { g.setColour (text); g.drawRect (r); }
}

void Look::drawButtonText (Graphics& g, TextButton& b, bool, bool)
{
    const bool step = b.getProperties().contains ("step");
    g.setColour (b.getToggleState() ? Colours::black : step ? keep : text);
    g.setFont (font (step ? 15.0f : 12.0f, b.getToggleState()));
    g.drawText (b.getButtonText(), b.getLocalBounds(), Justification::centred);
}

ShuffleEditor::ShuffleEditor (ShuffleProcessor& p) : AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&look);
    const char* ids[] { "slice", "start", "end", "shift", "size", "fade", "gain" };
    const char* names[] { "SLICE", "OFFSET", "END", "CUT POSITION", "CUT SIZE", "CROSSFADE", "VOLUME" };
    const char* tip[] { "Length of each slice. The 16 squares are 16 slices of this size", "Slides the whole grid when beat 1 is early or late", "Moves the end point and evenly stretches the grid to meet it",
                        "Slides only the cuts, earlier or later", "How much of each slice to remove. Less than 100% is a gentler skip",
                        "Blends each join to remove clicks", "Output volume" };
    const char* units[] { "", " ms", " ms", " ms", " %", " ms", " dB" };
    for (size_t i = 0; i < dials.size(); ++i)
    {
        auto& d = dials[i];
        d.s.setSliderStyle (Slider::RotaryVerticalDrag);
        d.s.setTextBoxStyle (Slider::TextBoxBelow, false, 74, 18);
        d.a = std::make_unique<AudioProcessorValueTreeState::SliderAttachment> (proc.params, ids[i], d.s);
        if (i > 0) d.s.textFromValueFunction = [u = String (units[i])] (double v) { return String (v, 1) + u; };
        d.s.updateText();
        d.s.setTooltip (tip[i]); d.s.setTitle (names[i]);
        d.l.setText (names[i], dontSendNotification); d.l.setFont (font (11)); d.l.setJustificationType (Justification::centred);
        addAndMakeVisible (d.s); addAndMakeVisible (d.l);
    }
    for (auto* l : { &bpmBox, &barsBox })
    {
        l->setEditable (true); l->setFont (font (24, true)); l->setJustificationType (Justification::centred);
        l->setColour (Label::textColourId, text); l->setColour (Label::backgroundColourId, panel); l->setColour (Label::outlineColourId, line);
        addAndMakeVisible (l);
    }
    bpmBox.setTooltip ("Click to type the BPM"); barsBox.setTooltip ("Loop mode: how many bars long the file is");
    bpmBox.onTextChange = [this] { if (const double v = bpmBox.getText().getDoubleValue(); v >= 40 && v <= 250) proc.userSetBpm (v); refresh(); };
    // Edit the exact value, so typing the round number really does change it
    bpmBox.onEditorShow = [this] { if (auto* e = bpmBox.getCurrentTextEditor(); e != nullptr && render != nullptr) { e->setText (tempoText (render->sourceBpm()), false); e->selectAll(); } };
    barsBox.onTextChange = [this] { if (const int v = barsBox.getText().getIntValue(); v >= 1) proc.userSetBars (v); refresh(); };

    auto add = [this] (TextButton& b, const String& t, std::function<void()> f) { b.setTooltip (t); b.onClick = std::move (f); addAndMakeVisible (b); };
    add (load, "Choose a song or loop", [this] {
        chooser = std::make_unique<FileChooser> ("Choose a song or loop", File::getSpecialLocation (File::userDesktopDirectory), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.m4a;*.ogg;*.caf");
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& c) { if (c.getResult().existsAsFile()) proc.loadFile (c.getResult()); }); });
    add (half, "Halve the tempo", [this] { proc.scaleTempo (0.5); });
    add (twice, "Double the tempo", [this] { proc.scaleTempo (2); });
    add (detect, "Listen again and reset the tempo and offset", [this] { proc.redetect(); });
    add (loopMode, "The file is an exact number of bars", [this] { proc.userSetLoopMode (true); });
    add (trackMode, "A full song: uses the BPM and beat 1", [this] { proc.userSetLoopMode (false); });
    add (earlier, "Move beat 1 one 16th earlier", [this] { shiftBeat (-1); });
    add (later, "Move beat 1 one 16th later", [this] { shiftBeat (1); });
    add (preview, "Plays from the marker. Click either waveform to move it", [this] { proc.setPreview (! proc.isPreviewing()); });
    add (original, "Hear the uncut audio at the same place", [this] { proc.playOriginal = ! proc.playOriginal; });
    add (save, "Save what you hear as a WAV, at the tempo chosen above", [this] {
        const auto what = proc.getExport(); // as it is now, whatever changes while the window is open
        if (what.render == nullptr || saving != nullptr) return;
        static File folder = File::getSpecialLocation (File::userDesktopDirectory);
        chooser = std::make_unique<FileChooser> ("Save the result as", folder.getChildFile (what.fileName() + ".wav"), "*.wav");
        chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting, [this, what] (const FileChooser& c) {
            if (c.getResult() == File()) return;
            const auto file = c.getResult().hasFileExtension ("wav") ? c.getResult() : c.getResult().getSiblingFile (c.getResult().getFileName() + ".wav");
            folder = file.getParentDirectory();
            saving = proc.startExport (what, file); refresh(); }); });
    add (sampleTempo, "Plays at its own speed. Trigger it with MIDI notes (C3 is normal pitch) or PLAY 8 BARS", [this] { setProjectTempo (false); });
    add (projectTempo, "Time-stretched to Live's tempo with the pitch locked. Starts with Live's play button, or with MIDI notes if the track has them", [this] { setProjectTempo (true); });
    using BA = AudioProcessorValueTreeState::ButtonAttachment;
    for (int i = 0; i < 16; ++i)
    {
        auto& b = steps[i];
        b.setButtonText (String (i + 1)); b.getProperties().set ("step", i); b.setClickingTogglesState (true);
        b.setTooltip ("Red slices are cut out");
        attachments.push_back (std::make_unique<BA> (proc.params, ShuffleProcessor::cutId (i), b));
        addAndMakeVisible (b);
    }
    const double lens[] { 32, 8, 4, 1 }; // beats
    for (int i = 0; i < 4; ++i)
        add (zooms[i], "Zoom", [this, l = lens[i]] { wantedBeats = l; setView (viewStart, l * perBar() / 4); });
    add (presets[0], "Cut the 2nd slice in every 4", [this] { preset ({ 2, 6, 10, 14 }); });
    add (presets[1], "Cut the 3rd slice in every 4: the classic skip at 1/16", [this] { preset ({ 3, 7, 11, 15 }); });
    add (presets[2], "Cut the 4th slice in every 4. Keeps the off-beat hat at 1/16", [this] { preset ({ 4, 8, 12, 16 }); });
    add (presets[3], "Cut slices 3, 6, 9, 12 and 15", [this] { preset ({ 3, 6, 9, 12, 15 }); });
    add (presets[4], "Cut nothing", [this] { preset ({}); });
    setSize (980, 582);
    refresh();
    startTimerHz (30);
}

ShuffleEditor::~ShuffleEditor() { setLookAndFeel (nullptr); }

bool ShuffleEditor::isProjectTempo() const { return proc.params.getRawParameterValue ("sync")->load() > 0.5f; }

void ShuffleEditor::setProjectTempo (bool on)
{
    auto* p = proc.params.getParameter ("sync");
    p->beginChangeGesture(); p->setValueNotifyingHost (on ? 1.0f : 0.0f); p->endChangeGesture();
    refresh();
}

void ShuffleEditor::preset (std::initializer_list<int> on)
{
    for (int i = 0; i < 16; ++i)
        steps[i].setToggleState (std::find (on.begin(), on.end(), i + 1) != on.end(), sendNotificationSync);
}

void ShuffleEditor::shiftBeat (int n)
{
    if (render != nullptr) proc.moveBeatOne (proc.getAnchor() + n * render->plan.grid.step * perBar() / 16 / render->sampleRate);
}

void ShuffleEditor::setView (double s, double l)
{
    const double total = jmax (1, totalSteps());
    viewLen = jmin (l, total);
    viewStart = jlimit (0.0, total - viewLen, s);
    repaint();
}

void ShuffleEditor::timerCallback()
{
    const double h = proc.playhead;
    if (h != head)
    {
        head = h;
        if (h >= 0 && ! scrubbing)
            if (const double s = h * totalSteps(); s < viewStart || s > viewStart + viewLen) setView (std::floor (s / viewLen) * viewLen, viewLen);
        repaint (wave1.getUnion (overview));
    }
    if (saving != nullptr && saving->state != ShuffleProcessor::ExportJob::working)
    {
        if (saving->state == ShuffleProcessor::ExportJob::done) saving->file.revealToUser();
        else AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Shuffle Cutter", "Couldn't save " + saving->file.getFullPathName());
        saving = nullptr;
    }
    if (const int now = dragging != nullptr ? dragging->state.load() : -1; now != dragState) { dragState = now; repaint (dragTile); }
    refresh();
}

void ShuffleEditor::refresh()
{
    auto r = proc.getRender();
    auto st = proc.isBusy() ? String ("Listening...") : proc.getStatus();
    if (r != render)
    {
        const bool newFile = render == nullptr || r == nullptr || r->source != render->source;
        const double keepBar = viewStart / perBar();
        render = r;
        setView (newFile ? 0 : keepBar * perBar(), wantedBeats * perBar() / 4);
        if (newFile) proc.previewFrom = 0;
    }
    if (st != status) { status = st; repaint(); }
    const bool have = render != nullptr, loop = have && render->params.loop;
    if (! bpmBox.isBeingEdited()) bpmBox.setText (have ? friendlyTempo (render->sourceBpm()) : "--", dontSendNotification);
    if (! barsBox.isBeingEdited()) barsBox.setText (have ? tempoText (std::round (totalSteps() * 10.0 / perBar()) / 10) : "--", dontSendNotification);
    barsBox.setEnabled (loop);
    barsBox.setColour (Label::textColourId, loop ? text : dim);
    loopMode.setToggleState (loop, dontSendNotification); trackMode.setToggleState (have && ! loop, dontSendNotification);
    preview.setToggleState (proc.isPreviewing(), dontSendNotification); preview.setButtonText (proc.isPreviewing() ? "STOP" : "PLAY 8 BARS");
    const double playing = isProjectTempo() ? proc.projectBpm.load() : 0; // 0: its own tempo
    if (std::abs (playing - shownBpm) > 0.004) { shownBpm = playing; repaint(); }
    projectTempo.setToggleState (isProjectTempo(), dontSendNotification); sampleTempo.setToggleState (! isProjectTempo(), dontSendNotification);
    save.setButtonText (saving != nullptr ? "SAVING..." : "SAVE WAV");
    original.setToggleState (proc.playOriginal, dontSendNotification);
    for (auto* b : { &half, &twice, &detect, &loopMode, &trackMode, &earlier, &later, &preview, &original, &save }) b->setEnabled (have);
    const double lens[] { 32, 8, 4, 1 }; // beats
    for (int i = 0; i < 4; ++i) zooms[i].setToggleState (approximatelyEqual (wantedBeats, lens[i]), dontSendNotification);
}

void ShuffleEditor::resized()
{
    auto r = getLocalBounds().reduced (14);
    auto top = r.removeFromTop (32);
    load.setBounds (top.removeFromRight (80));
    r.removeFromTop (8);
    auto tempo = r.removeFromTop (36);
    auto put = [&tempo] (Component& c, int w, int gap = 4) { c.setBounds (tempo.removeFromLeft (w)); tempo.removeFromLeft (gap); };
    tempo.removeFromLeft (36); put (bpmBox, 116); put (half, 34); put (twice, 34); put (detect, 66, 24);
    put (trackMode, 62); put (loopMode, 62, 46); put (barsBox, 62, 70); put (earlier, 34); put (later, 34, 24);
    r.removeFromTop (10);
    wave1 = r.removeFromTop (138); r.removeFromTop (4);
    wave2 = r.removeFromTop (110); r.removeFromTop (6);
    overview = r.removeFromTop (22); r.removeFromTop (6);
    auto z = r.removeFromTop (22);
    for (auto& b : zooms) { b.setBounds (z.removeFromLeft (62)); z.removeFromLeft (4); }
    z.removeFromLeft (z.getWidth() - 5 * 84 + 4);
    for (auto& b : presets) { b.setBounds (z.removeFromLeft (80)); z.removeFromLeft (4); }
    r.removeFromTop (8);
    stepRow = r.removeFromTop (40);
    const float w = (float) (stepRow.getWidth() - 3 * 10) / 16;
    for (int i = 0; i < 16; ++i) steps[i].setBounds (Rectangle<float> ((float) stepRow.getX() + (float) i * w + (float) (i / 4) * 10, (float) stepRow.getY(), w - 4, 40).toNearestInt());
    r.removeFromTop (12);
    auto right = r.removeFromRight (300);
    auto row = [&right] (Component& a, Component& b) { auto q = right.removeFromTop (28); a.setBounds (q.removeFromLeft (148)); b.setBounds (q.removeFromRight (148)); right.removeFromTop (4); };
    row (preview, original); row (sampleTempo, projectTempo);
    auto last = right.removeFromTop (34);
    save.setBounds (last.removeFromRight (90)); last.removeFromRight (4); dragTile = last;
    for (auto& d : dials) { auto c = r.removeFromLeft (92); d.l.setBounds (c.removeFromTop (16)); d.s.setBounds (c.removeFromTop (84)); }
}

void ShuffleEditor::drawWave (Graphics& g, Rectangle<int> b, bool result)
{
    g.setColour (panel); g.fillRect (b);
    if (render == nullptr || totalSteps() == 0) return;
    Graphics::ScopedSaveState ss (g); g.reduceClipRegion (b);
    const auto& grid = render->plan.grid;
    const double total = grid.length(), px = viewLen / b.getWidth();
    const auto xOf = [&] (double step) { return (float) (b.getX() + (step - viewStart) / px); };
    const auto& segs = render->plan.segments;

    if (! result)
    {
        // red = removed
        double pos = 0;
        auto shade = [&] (double a, double c) { if (c - a > 1) { g.setColour (cutCol.withAlpha (0.30f)); g.fillRect (Rectangle<float>::leftTopRightBottom (xOf (a / grid.step), (float) b.getY(), xOf (c / grid.step), (float) b.getBottom())); } };
        for (auto& s : segs) { shade (pos, s.srcStart); pos = s.srcEnd; }
        shade (pos, total);
    }
    const int first = (int) std::floor (viewStart), last = (int) std::ceil (viewStart + viewLen);
    for (int s = first; s <= last; ++s)
    {
        const bool bar = s % perBar() == 0, beat = s % (perBar() / 4) == 0;
        if (! beat && (viewLen > 70 || result)) continue;
        g.setColour (line.withAlpha (bar ? 1.0f : beat ? 0.7f : 0.4f));
        g.fillRect (xOf (s), (float) b.getY(), bar ? 2.0f : 1.0f, (float) b.getHeight());
        if (bar && ! result) { g.setColour (dim); g.setFont (font (11)); g.drawText (String (s / perBar() + 1), (int) xOf (s) + 5, b.getY() + 2, 40, 13, Justification::left); }
    }
    if (result && viewLen <= 70)
    {
        g.setColour (cutCol.withAlpha (0.6f));
        for (auto& s : segs) if (s.outStart > 0) g.fillRect (xOf ((double) s.outStart / (double) render->plan.outLength * grid.steps), (float) b.getY(), 1.0f, (float) b.getHeight());
    }
    const auto& clip = result ? *render->result : *render->source;
    const double perStep = result ? (double) render->plan.outLength / grid.steps : grid.step, base = result ? 0 : grid.start;
    g.setColour (result ? keep : source);
    const float mid = (float) b.getCentreY(), h = (float) b.getHeight() * 0.46f;
    for (int x = 0; x < b.getWidth(); ++x)
    {
        const auto from = (int64) std::floor (base + (viewStart + x * px) * perStep), to = jmax (from + 1, (int64) (base + (viewStart + (x + 1) * px) * perStep));
        const auto r = clip.range (from, to);
        const float top = mid - jlimit (-1.0f, 1.0f, r.getEnd()) * h, bot = mid - jlimit (-1.0f, 1.0f, r.getStart()) * h;
        g.fillRect ((float) (b.getX() + x), top, 1.0f, jmax (1.0f, bot - top));
    }
    g.setColour (keep); g.fillRect (xOf (proc.previewFrom * grid.steps), (float) b.getY(), 2.0f, (float) b.getHeight());
    if (head >= 0) { g.setColour (Colours::white); g.fillRect (xOf (head * grid.steps), (float) b.getY(), 2.0f, (float) b.getHeight()); }
}

void ShuffleEditor::paint (Graphics& g)
{
    g.fillAll (bg);
    g.setColour (text); g.setFont (font (20, true));
    g.drawText ("Shuffle Cutter", 14, 14, 160, 32, Justification::centredLeft);
    g.setFont (font (14));
    String info = render != nullptr ? render->name : String();
    if (render != nullptr && render->plan.outLength > 0)
        info << "   " << friendlyTempo (render->sourceBpm()) << " BPM"
             << (std::abs (render->sourceBpm() - std::round (render->sourceBpm())) > 0.0015 ? " (exactly " + tempoText (render->sourceBpm()) + ")" : String()) << " in, "
             << (shownBpm > 0 ? friendlyTempo (shownBpm) + " BPM out (project tempo, pitch locked)" : friendlyTempo (render->outputBpm()) + " BPM out");
    if (status.isNotEmpty()) info = render != nullptr && ! proc.isBusy() ? render->name + "   " + status : status;
    g.setColour (status.isNotEmpty() ? keep : dim);
    g.drawText (info, 180, 14, getWidth() - 290, 32, Justification::centredLeft);

    g.setColour (dim); g.setFont (font (12));
    auto label = [&g] (const String& t, const Component& c, int w) { g.drawText (t, c.getX() - w - 6, c.getY(), w, c.getHeight(), Justification::centredRight); };
    label ("BPM", bpmBox, 40); label ("BARS", barsBox, 40); label ("BEAT 1", earlier, 60);

    drawWave (g, wave1, false); drawWave (g, wave2, true);
    g.setColour (dim); g.setFont (font (11));
    if (render == nullptr) { g.setFont (font (16)); g.drawText ("Drop a song or loop here", wave1, Justification::centred); }
    else { g.drawText ("ORIGINAL", wave1.reduced (6, 2), Justification::bottomRight); g.drawText ("RESULT", wave2.reduced (6, 2), Justification::bottomRight); }

    g.setColour (panel); g.fillRect (overview);
    if (render != nullptr && totalSteps() > 0)
    {
        const auto& grid = render->plan.grid;
        g.setColour (source.withAlpha (0.6f));
        for (int x = 0; x < overview.getWidth(); ++x)
        {
            const double k = grid.length() / overview.getWidth();
            const auto r = render->source->range ((int64) (grid.start + x * k), (int64) (grid.start + (x + 1) * k) + 1);
            const float v = jmin (1.0f, jmax (-r.getStart(), r.getEnd())) * (float) overview.getHeight();
            g.fillRect ((float) (overview.getX() + x), (float) overview.getCentreY() - v / 2, 1.0f, v);
        }
        const double k = overview.getWidth() / (double) totalSteps();
        g.setColour (Colours::white.withAlpha (0.14f)); g.fillRect ((float) (overview.getX() + viewStart * k), (float) overview.getY(), (float) jmax (3.0, viewLen * k), (float) overview.getHeight());
        if (head >= 0) { g.setColour (Colours::white); g.fillRect ((float) (overview.getX() + head * overview.getWidth()), (float) overview.getY(), 2.0f, (float) overview.getHeight()); }
    }
    const bool can = render != nullptr && render->plan.outLength > 0;
    g.setColour (can ? keep : line); g.drawRect (dragTile, 2);
    g.setFont (font (13, true)); g.drawText (dragging != nullptr && dragging->state == ShuffleProcessor::ExportJob::working ? "PREPARING..." : "DRAG RESULT TO LIVE", dragTile, Justification::centred);
    if (dropping) { g.setColour (keep); g.drawRect (getLocalBounds(), 4); }
}

bool ShuffleEditor::isInterestedInFileDrag (const StringArray& f) { return ! f.isEmpty() && ShuffleProcessor::canLoad (f[0]); }
void ShuffleEditor::filesDropped (const StringArray& f, int, int) { dropping = false; proc.loadFile (File (f[0])); repaint(); }

void ShuffleEditor::mouseDown (const MouseEvent& e)
{
    dragOutStarted = false; scrubbing = overview.contains (e.getPosition());
    dragView = viewStart;
    if (scrubbing) mouseDrag (e);
    if (dragTile.contains (e.getPosition()))
    {
        // Make the file while the drag begins, unless this exact one was already made
        const auto what = proc.getExport();
        if (what.render == nullptr || what.render->plan.outLength < 2) return;
        if (dragging != nullptr && dragging->what == what && dragging->state != ShuffleProcessor::ExportJob::failed
            && (dragging->state == ShuffleProcessor::ExportJob::working || dragging->file.existsAsFile())) return;
        // Live plays dragged files from where they are, so keep them somewhere permanent
        const auto folder = File::getSpecialLocation (File::userMusicDirectory).getChildFile ("Shuffle Cutter");
        folder.createDirectory();
        dragging = proc.startExport (what, folder.getNonexistentChildFile (what.fileName(), ".wav", true));
        repaint (dragTile);
    }
}

void ShuffleEditor::mouseDrag (const MouseEvent& e)
{
    if (scrubbing) return setView ((e.x - overview.getX()) / (double) overview.getWidth() * totalSteps() - viewLen / 2, viewLen);
    const auto down = e.getMouseDownPosition();
    if (wave1.contains (down) || wave2.contains (down)) return setView (dragView - e.getDistanceFromDragStartX() * viewLen / wave1.getWidth(), viewLen);
    if (dragTile.contains (down) && ! dragOutStarted && e.getDistanceFromDragStart() > 4)
    {
        if (dragging == nullptr || dragging->state != ShuffleProcessor::ExportJob::done) return; // still being made: keep holding
        dragOutStarted = true;
        DragAndDropContainer::performExternalDragDropOfFiles ({ dragging->file.getFullPathName() }, false, this);
    }
}

void ShuffleEditor::mouseUp (const MouseEvent& e)
{
    scrubbing = false;
    if (render == nullptr || totalSteps() == 0 || e.mouseWasDraggedSinceMouseDown() || e.getNumberOfClicks() > 1) return;
    if (wave1.contains (e.getPosition()) || wave2.contains (e.getPosition()))
    {
        const double unit = viewLen > 2.5 * perBar() ? perBar() : perBar() / 4; // land on a bar or a beat
        proc.previewFrom = jlimit (0.0, 1.0, std::floor (stepAt (e.x) / unit) * unit / totalSteps());
        if (proc.isPreviewing()) { proc.setPreview (true); }
        repaint();
    }
}

void ShuffleEditor::mouseDoubleClick (const MouseEvent& e)
{
    if (render == nullptr || ! wave1.contains (e.getPosition())) return;
    const auto& g = render->plan.grid; // double-click = "beat 1 is exactly here"
    proc.moveBeatOne ((g.start + stepAt (e.x) * g.step) / render->sampleRate - render->params.startSec + proc.getAnchor());
}

void ShuffleEditor::mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w)
{
    setView (viewStart - (std::abs (w.deltaX) > std::abs (w.deltaY) ? w.deltaX : w.deltaY) * viewLen * 0.5, viewLen);
}
