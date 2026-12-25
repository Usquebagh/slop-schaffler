#include "Editor.h"
using namespace juce;

namespace
{
// After the TR-909: pale grey case, charcoal screens, ivory keys, red LEDs, orange lettering
const Colour bg (0xffcfcdc6), ink (0xff2e2e30), soft (0xff66655f), key (0xffebe8de), edge (0xff8f8d86); // the case
const Colour panel (0xff232426), line (0xff47484b), screenDim (0xffa3a29b), source (0xffb9b7ae);       // the screens
const Colour keep (0xffe8752a), cutCol (0xffd8322a), led (0xffff4a35), wave (0xffd39a6a);
Font font (float h, bool bold = false) { return Font (FontOptions (h, bold ? Font::bold : Font::plain)); }
// Songs are named by their round tempo, though a recording can run a hair off it
String friendlyTempo (double b) { return std::abs (b - std::round (b)) < 0.05 ? String (roundToInt (b)) : String (b, 2); }
void tab (Graphics& g, const String& t, int x, int y, bool fromRight)
{
    const int w = GlyphArrangement::getStringWidthInt (font (11), t) + 6;
    const Rectangle<int> r (fromRight ? x - w : x, y, w, 14);
    g.setColour (panel.withAlpha (0.85f)); g.fillRect (r);
    g.setColour (key); g.setFont (font (11)); g.drawText (t, r, Justification::centred);
}
String tempoText (double b) { auto s = String (b, 3); return s.trimCharactersAtEnd ("0").trimCharactersAtEnd ("."); }
}

Look::Look()
{
    setColour (Slider::textBoxTextColourId, ink);
    setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
    setColour (Slider::textBoxHighlightColourId, keep.withAlpha (0.4f));
    setColour (Label::textColourId, soft);
    setColour (Label::textWhenEditingColourId, ink);
    setColour (Label::backgroundWhenEditingColourId, key);
    setColour (TextEditor::backgroundColourId, key);
    setColour (TextEditor::highlightColourId, keep.withAlpha (0.4f));
    setColour (TextEditor::highlightedTextColourId, ink);
    setColour (TextEditor::textColourId, ink);
    setColour (TextEditor::focusedOutlineColourId, keep);
    setColour (CaretComponent::caretColourId, keep);
    setColour (TooltipWindow::backgroundColourId, panel);
    setColour (TooltipWindow::textColourId, key);
}

void Look::drawRotarySlider (Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, Slider& s)
{
    auto r = Rectangle<int> (x, y, w, h).toFloat().withSizeKeepingCentre ((float) jmin (w, h) - 4, (float) jmin (w, h) - 4);
    const float rad = r.getWidth() / 2, a = a0 + pos * (a1 - a0);
    const float zero = a0 + (float) s.valueToProportionOfLength (jlimit (s.getMinimum(), s.getMaximum(), 0.0)) * (a1 - a0);
    const auto c = r.getCentre();
    g.setColour (soft);
    for (int i = 0; i <= 10; ++i) // printed scale
    {
        const float t = a0 + (float) i / 10 * (a1 - a0);
        g.drawLine (Line<float> (c.getPointOnCircumference (rad - 3, t), c.getPointOnCircumference (rad, t)), 1.2f);
    }
    if (std::abs (a - zero) > 0.02f)
    {
        Path value; value.addCentredArc (c.x, c.y, rad - 1.5f, rad - 1.5f, 0, jmin (zero, a), jmax (zero, a), true);
        g.setColour (keep); g.strokePath (value, PathStrokeType (3));
    }
    const auto knob = r.reduced (7);
    g.setColour (edge); g.fillEllipse (knob.translated (0, 1.5f));
    g.setColour (ink); g.fillEllipse (knob);
    g.setColour (Colour (0xff48484b)); g.fillEllipse (knob.reduced (4));
    g.setColour (key); g.drawLine (Line<float> (c.getPointOnCircumference (4, a), c.getPointOnCircumference (rad - 8, a)), 2.5f);
}

void Look::drawButtonBackground (Graphics& g, Button& b, const Colour&, bool over, bool down)
{
    auto r = b.getLocalBounds().toFloat();
    const bool on = b.getToggleState(), isStep = b.getProperties().contains ("step");
    g.setColour (edge); g.fillRect (r);
    r = r.reduced (1);
    g.setColour (on && ! isStep ? keep : isStep && on ? key.darker (0.12f) : key); g.fillRect (r.withTrimmedBottom (1));
    if (over || down) { g.setColour (Colours::black.withAlpha (down ? 0.16f : 0.06f)); g.fillRect (r); }
    if (isStep) // LED on = this slice is cut
    {
        const auto lamp = r.withTrimmedTop (5).removeFromTop (7).withSizeKeepingCentre (22, 7);
        if (on) { g.setColour (led.withAlpha (0.28f)); g.fillRect (lamp.expanded (3)); }
        g.setColour (on ? led : Colour (0xff5c2f2b)); g.fillRect (lamp);
    }
    if (b.hasKeyboardFocus (true)) { g.setColour (ink); g.drawRect (r); }
}

void Look::drawButtonText (Graphics& g, TextButton& b, bool, bool)
{
    const bool step = b.getProperties().contains ("step");
    g.setColour (b.isEnabled() ? ink : ink.withAlpha (0.4f));
    g.setFont (font (step ? 14.0f : 12.0f, step || b.getToggleState()));
    g.drawText (b.getButtonText(), step ? b.getLocalBounds().withTrimmedTop (14) : b.getLocalBounds(), Justification::centred);
}

ShuffleEditor::ShuffleEditor (ShuffleProcessor& p) : AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&look);
    // The two that decide how clean or messy the effect is come first
    struct Info { const char *id, *name, *tip, *unit; };
    const Info info[] {
        { "size", "CUT SIZE", "How much of each slice to remove. Less than 100% is a gentler skip", " %" },
        { "start", "OFFSET", "Slides the whole grid when beat 1 is early or late", " ms" },
        { "shift", "CUT POSITION", "Slides only the cuts, earlier or later", " ms" },
        { "slice", "SLICE", "Length of each slice. The 16 squares are 16 slices of this size", "" },
        { "end", "END", "Moves the end point and evenly stretches the grid to meet it", " ms" },
        { "fade", "CROSSFADE", "Blends each join to remove clicks", " ms" },
        { "verb", "REVERB", "Lets the sound before each cut ring on over the join, to blend it. Try 20 to 40%", " %" },
        { "gain", "VOLUME", "Output volume", " dB" } };
    for (size_t i = 0; i < dials.size(); ++i)
    {
        auto& d = dials[i];
        d.s.setColour (Slider::textBoxTextColourId, ink); d.s.setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
        d.s.setSliderStyle (Slider::RotaryVerticalDrag);
        d.s.setTextBoxStyle (Slider::TextBoxBelow, false, 74, 18);
        d.a = std::make_unique<AudioProcessorValueTreeState::SliderAttachment> (proc.params, info[i].id, d.s);
        if (*info[i].unit != 0) d.s.textFromValueFunction = [u = String (info[i].unit)] (double v) { return String (v, 1) + u; };
        d.s.updateText();
        d.s.setTooltip (info[i].tip); d.s.setTitle (info[i].name);
        d.l.setText (info[i].name, dontSendNotification); d.l.setFont (font (11)); d.l.setJustificationType (Justification::centred);
        addAndMakeVisible (d.s); addAndMakeVisible (d.l);
    }
    for (auto* l : { &bpmBox, &barsBox })
    {
        l->setEditable (true); l->setFont (font (24, true)); l->setJustificationType (Justification::centred);
        l->setColour (Label::textColourId, led); l->setColour (Label::backgroundColourId, panel); l->setColour (Label::outlineColourId, ink);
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
    add (shuffleStart, "For intros with no steady beat. Press this, then click the first real beat, or drag the red marker there. Everything before it plays uncut. Press again to go back to the start", [this] {
        if (proc.hasShuffleStart()) proc.clearShuffleStart();
        else choosingStart = ! choosingStart;
        refresh(); });
    add (preview, "Loops from the orange marker until you stop it. Scroll to move it, or click a waveform to play from there", [this] { following = true; proc.setPreview (! proc.isPreviewing()); });
    add (original, "Hear the uncut audio at the same place", [this] { proc.playOriginal = ! proc.playOriginal; });
    add (saveWav, "Save what you hear as a full quality WAV, at the tempo chosen above", [this] { saveAs (".wav"); });
    add (saveMp3, "Save what you hear as a 320 kbps MP3, at the tempo chosen above", [this] { saveAs (".mp3"); });
    add (sampleTempo, "Plays at its own speed. Trigger it with MIDI notes (C3 is normal pitch) or the PLAY button", [this] { setProjectTempo (false); });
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
    const double lens[] { 64, 32, 8, 4, 1 }; // beats
    for (int i = 0; i < 5; ++i)
        add (zooms[i], i < 2 ? "Show and play this many bars" : "Zoom in. PLAY keeps its length", [this, i, l = lens[i]] {
            if (i < 2) proc.previewBars = i == 0 ? 16 : 8;
            wantedBeats = l;
            setView (markerInView() ? marker() : viewStart, l * perBar() / 4); refresh(); });
    add (zoomOut, "Zoom out. You can also pinch, or hold Cmd and scroll", [this] { zoom (2, markerInView() ? marker() : viewStart + viewLen / 2); });
    add (zoomIn, "Zoom in. You can also pinch, or hold Cmd and scroll", [this] { zoom (0.5, markerInView() ? marker() : viewStart + viewLen / 2); });
    wantedBeats = proc.previewBars * 4;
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

void ShuffleEditor::placeShuffleStart (double step)
{
    choosingStart = false;
    if (render == nullptr) return;
    const auto& g = render->plan.grid;
    const double clicked = (g.start + step * g.step) / render->sampleRate;
    const double perPixel = viewLen / wave1.getWidth() * g.step / render->sampleRate;
    proc.setShuffleStart (ShuffleProcessor::nearestHit (*render, clicked, jmin (0.08, perPixel * 12))); // zoomed in, trust the click more
    goToStart = true;
    refresh();
}

bool ShuffleEditor::overStartMarker (Point<int> p) const
{
    if (render == nullptr || render->params.loop || totalSteps() == 0) return false;
    const int x = wave1.getX() + roundToInt ((introSteps() - viewStart) / viewLen * wave1.getWidth());
    return (wave1.contains (p) && Rectangle<int> (x, wave1.getY() + 20, 112, 18).contains (p)) // its label
        || ((wave1.contains (p) || wave2.contains (p)) && std::abs (p.x - x) <= 4);
}

void ShuffleEditor::saveAs (const String& ending)
{
    const auto what = proc.getExport(); // as it is now, whatever changes while the window is open
    if (what.render == nullptr || saving != nullptr) return;
    static File folder = File::getSpecialLocation (File::userDesktopDirectory);
    chooser = std::make_unique<FileChooser> ("Save the result as", folder.getChildFile (what.fileName() + ending), "*" + ending);
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting, [this, what, ending] (const FileChooser& c) {
        if (c.getResult() == File()) return;
        auto file = ShuffleProcessor::Export::named (c.getResult(), ending);
        if (file != c.getResult()) file = file.getNonexistentSibling(); // the user was only asked about replacing the name they chose
        folder = file.getParentDirectory();
        saving = proc.startExport (what, file); refresh(); });
}

void ShuffleEditor::setView (double s, double l)
{
    const double total = jmax (1, totalSteps());
    viewLen = jmin (l, total);
    viewStart = jlimit (0.0, total - viewLen, s);
    repaint();
}

void ShuffleEditor::scrollTo (double s)
{
    setView (s, viewLen);
    if (totalSteps() == 0) return;
    const double u = snapUnit();
    const double m = std::ceil (viewStart / u - 0.01) * u; // the first whole bar in view
    proc.previewFrom = jlimit (0.0, 1.0, (m < totalSteps() ? m : viewStart) / totalSteps());
    // Let the user look around while it plays, without being pulled back
    following = head < 0 || (head * totalSteps() >= viewStart && head * totalSteps() <= viewStart + viewLen);
    repaint();
}

void ShuffleEditor::zoom (double factor, double around)
{
    if (totalSteps() == 0) return;
    const double len = jlimit (jmin (perBar() / 4.0, (double) totalSteps()), (double) totalSteps(), viewLen * factor);
    const double at = (around - viewStart) / viewLen;
    wantedBeats = len * 4 / perBar();
    setView (around - at * len, len);
    refresh();
}

void ShuffleEditor::playFrom (double step)
{
    if (totalSteps() == 0) return;
    proc.previewFrom = jlimit (0.0, 1.0, step / totalSteps());
    following = true;
    proc.setPreview (true);
    refresh(); repaint();
}

void ShuffleEditor::timerCallback()
{
    const double h = proc.playhead;
    if (h != head)
    {
        head = h;
        if (h < 0) following = true;
        else if (! scrubbing)
        {
            const double s = h * totalSteps();
            if (s >= viewStart && s <= viewStart + viewLen) following = true;
            else if (following) setView (std::floor (s / snapUnit()) * snapUnit(), viewLen);
        }
        repaint (wave1.getUnion (overview));
    }
    if (saving != nullptr && saving->state != ShuffleProcessor::ExportJob::working)
    {
        if (saving->state == ShuffleProcessor::ExportJob::done) saving->file.revealToUser();
        else AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Slop Schaffler", "Couldn't save " + saving->file.getFullPathName());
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
        const double keepBar = (viewStart - introSteps()) / perBar();
        if (newFile) { proc.previewFrom = 0; choosingStart = goToStart = false; }
        else proc.previewFrom = ShuffleProcessor::moved (render->plan, r->plan, proc.previewFrom);
        render = r;
        setView (newFile ? 0 : keepBar * perBar() + introSteps(), wantedBeats * perBar() / 4);
        if (goToStart && render->params.keepIntro)
        {
            goToStart = false;
            setView (introSteps() - jmin (perBar() * 1.0, viewLen / 4), viewLen); // show the end of the intro too
            playFrom (introSteps());
        }
    }
    if (st != status) { status = st; repaint(); }
    const bool have = render != nullptr, loop = have && render->params.loop;
    if (! bpmBox.isBeingEdited()) bpmBox.setText (have ? friendlyTempo (render->sourceBpm()) : "--", dontSendNotification);
    if (! barsBox.isBeingEdited()) barsBox.setText (have ? tempoText (std::round (totalSteps() * 10.0 / perBar()) / 10) : "--", dontSendNotification);
    barsBox.setEnabled (loop);
    barsBox.setColour (Label::textColourId, loop ? led : led.withAlpha (0.3f));
    loopMode.setToggleState (loop, dontSendNotification); trackMode.setToggleState (have && ! loop, dontSendNotification);
    if (loop) choosingStart = false;
    shuffleStart.setButtonText (choosingStart ? "CLICK FIRST BEAT" : "START OF SHUFFLE");
    shuffleStart.setToggleState (choosingStart || (have && render->params.keepIntro), dontSendNotification);
    shuffleStart.setEnabled (have && ! loop);
    setMouseCursor (choosingStart ? MouseCursor::CrosshairCursor : MouseCursor::NormalCursor);
    preview.setToggleState (proc.isPreviewing(), dontSendNotification); preview.setButtonText (proc.isPreviewing() ? String ("STOP") : "PLAY " + String (proc.previewBars.load()) + " BARS");
    const double playing = isProjectTempo() ? proc.projectBpm.load() : 0; // 0: its own tempo
    if (std::abs (playing - shownBpm) > 0.004) { shownBpm = playing; repaint(); }
    projectTempo.setToggleState (isProjectTempo(), dontSendNotification); sampleTempo.setToggleState (! isProjectTempo(), dontSendNotification);
    const bool mp3 = saving != nullptr && saving->file.hasFileExtension ("mp3");
    saveWav.setButtonText (saving != nullptr && ! mp3 ? "SAVING..." : "SAVE WAV"); saveMp3.setButtonText (mp3 ? "SAVING..." : "SAVE MP3");
    original.setToggleState (proc.playOriginal, dontSendNotification);
    for (auto* b : { &half, &twice, &detect, &loopMode, &trackMode, &earlier, &later, &preview, &original, &saveWav, &saveMp3, &zoomIn, &zoomOut }) b->setEnabled (have);
    const double lens[] { 64, 32, 8, 4, 1 }; // beats
    for (int i = 0; i < 5; ++i) zooms[i].setToggleState (approximatelyEqual (wantedBeats, lens[i]), dontSendNotification);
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
    shuffleStart.setBounds (tempo.removeFromRight (150));
    r.removeFromTop (10);
    wave1 = r.removeFromTop (138); r.removeFromTop (4);
    wave2 = r.removeFromTop (110); r.removeFromTop (6);
    overview = r.removeFromTop (22); r.removeFromTop (6);
    auto z = r.removeFromTop (22);
    for (auto& b : zooms) { b.setBounds (z.removeFromLeft (62)); z.removeFromLeft (4); }
    for (auto* b : { &zoomOut, &zoomIn }) { b->setBounds (z.removeFromLeft (30)); z.removeFromLeft (4); }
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
    for (auto* b : { &saveMp3, &saveWav }) { b->setBounds (last.removeFromRight (72)); last.removeFromRight (4); }
    dragTile = last;
    for (auto& d : dials) { auto c = r.removeFromLeft (81); d.l.setBounds (c.removeFromTop (16)); d.s.setBounds (c.removeFromTop (84)); }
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
    const double barWidth = perBar() / px;
    int labelEvery = 1; while (labelEvery * barWidth < 34) labelEvery *= 2; // numbers never overlap
    if (grid.introSteps > 0) { g.setColour (Colours::white.withAlpha (0.06f)); g.fillRect (Rectangle<float>::leftTopRightBottom (xOf (0), (float) b.getY(), xOf (grid.introSteps), (float) b.getBottom())); }
    const int first = (int) std::floor (viewStart), last = (int) std::ceil (viewStart + viewLen);
    for (int s = first; s <= last; ++s)
    {
        const bool bar = s % perBar() == 0, beat = s % (perBar() / 4) == 0;
        if (! beat && (viewLen > 70 || result)) continue;
        if (! bar && s < grid.introSteps) continue; // an intro has no steady beat to show
        if (! bar && barWidth < 24) continue;
        if (s / perBar() % labelEvery != 0 && barWidth < 6) continue;
        g.setColour (line.withAlpha (bar ? 1.0f : beat ? 0.7f : 0.4f));
        g.fillRect (xOf (s), (float) b.getY(), bar ? 2.0f : 1.0f, (float) b.getHeight());
    }
    if (result && viewLen <= 70)
    {
        g.setColour (cutCol.withAlpha (0.6f));
        for (auto& s : segs) if (s.outStart > 0) g.fillRect (xOf (render->plan.beatAt ((double) s.outStart) * perBar() / 4), (float) b.getY(), 1.0f, (float) b.getHeight());
    }
    const auto& clip = result ? *render->result : *render->source;
    const auto sampleAt = [&] (double step) { return result ? render->plan.outAt (step * 4 / perBar()) : grid.start + step * grid.step; };
    g.setColour (result ? wave : source);
    const float mid = (float) b.getCentreY(), h = (float) b.getHeight() * 0.46f;
    for (int x = 0; x < b.getWidth(); ++x)
    {
        const auto from = (int64) std::floor (sampleAt (viewStart + x * px)), to = jmax (from + 1, (int64) sampleAt (viewStart + (x + 1) * px));
        const auto r = clip.range (from, to);
        const float top = mid - jlimit (-1.0f, 1.0f, r.getEnd()) * h, bot = mid - jlimit (-1.0f, 1.0f, r.getStart()) * h;
        g.fillRect ((float) (b.getX() + x), top, 1.0f, jmax (1.0f, bot - top));
    }
    if (! result) // numbers sit on a dark tab so loud music can't hide them
        for (int s = first; s <= last; ++s)
            if (s % perBar() == 0 && s / perBar() % labelEvery == 0 && s < grid.steps) tab (g, String (s / perBar() + 1), (int) xOf (s) + 3, b.getY() + 4, false);
    if (! result) // a strip over the bars that PLAY will play
    {
        const double end = jmin ((double) grid.steps, marker() + proc.previewBars * perBar());
        g.setColour (keep.withAlpha (0.8f)); g.fillRect (Rectangle<float>::leftTopRightBottom (xOf (marker()), (float) b.getY(), xOf (end), (float) b.getY() + 3));
    }
    g.setColour (keep); g.fillRect (xOf (proc.previewFrom * grid.steps), (float) b.getY(), 2.0f, (float) b.getHeight());
    if (! render->params.loop) // drag this to move the start of the shuffle
    {
        const float x = xOf (startGhost >= 0 ? startGhost : grid.introSteps);
        g.setColour (led); g.fillRect (x - 1, (float) b.getY(), 3.0f, (float) b.getHeight());
        if (! result) tab (g, "SHUFFLE STARTS", (int) x + 4, b.getY() + 22, false);
    }
    if (head >= 0) { g.setColour (Colours::white); g.fillRect (xOf (head * grid.steps), (float) b.getY(), 2.0f, (float) b.getHeight()); }
}

void ShuffleEditor::paint (Graphics& g)
{
    g.fillAll (bg);
    g.setColour (keep.darker (0.15f)); g.setFont (Font (FontOptions (21, Font::bold | Font::italic)));
    g.drawText ("Slop Schaffler", 14, 10, 170, 24, Justification::centredLeft);
    g.setColour (ink); g.setFont (font (11, true)); g.drawText ("by Lektroboy", 15, 32, 170, 14, Justification::centredLeft);
    g.setFont (font (14));
    String info = render != nullptr ? render->name : String();
    if (render != nullptr && render->plan.outLength > 0)
        info << "   " << friendlyTempo (render->sourceBpm()) << " BPM"
             << (std::abs (render->sourceBpm() - std::round (render->sourceBpm())) > 0.0015 ? " (exactly " + tempoText (render->sourceBpm()) + ")" : String()) << " in, "
             << (shownBpm > 0 ? friendlyTempo (shownBpm) + " BPM out (project tempo, pitch locked)" : friendlyTempo (render->outputBpm()) + " BPM out");
    if (status.isNotEmpty()) info = render != nullptr && ! proc.isBusy() ? render->name + "   " + status : status;
    g.setColour (ink);
    g.drawText (info, 194, 14, getWidth() - 304, 32, Justification::centredLeft);

    g.setColour (soft); g.setFont (font (12));
    auto label = [&g] (const String& t, const Component& c, int w) { g.drawText (t, c.getX() - w - 6, c.getY(), w, c.getHeight(), Justification::centredRight); };
    label ("BPM", bpmBox, 40); label ("BARS", barsBox, 40); label ("BEAT 1", earlier, 60);

    drawWave (g, wave1, false); drawWave (g, wave2, true);
    g.setColour (screenDim); g.setFont (font (11));
    if (render == nullptr) { g.setFont (font (16)); g.drawText ("Drop a song or loop here", wave1, Justification::centred); }
    else { tab (g, "ORIGINAL", wave1.getRight() - 4, wave1.getBottom() - 18, true); tab (g, "RESULT", wave2.getRight() - 4, wave2.getBottom() - 18, true); }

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
        g.setColour (keep); g.fillRect ((float) (overview.getX() + marker() * k), (float) overview.getY(), 2.0f, (float) overview.getHeight());
        if (head >= 0) { g.setColour (Colours::white); g.fillRect ((float) (overview.getX() + head * overview.getWidth()), (float) overview.getY(), 2.0f, (float) overview.getHeight()); }
    }
    const bool can = render != nullptr && render->plan.outLength > 0;
    g.setColour (can ? ink : edge); g.fillRect (dragTile); g.setColour (can ? key : bg);
    g.setFont (font (13, true)); g.drawText (dragging != nullptr && dragging->state == ShuffleProcessor::ExportJob::working ? "PREPARING..." : "DRAG TO LIVE", dragTile, Justification::centred);
    if (dropping) { g.setColour (keep); g.drawRect (getLocalBounds(), 4); }
}

bool ShuffleEditor::isInterestedInFileDrag (const StringArray& f) { return ! f.isEmpty() && ShuffleProcessor::canLoad (f[0]); }
void ShuffleEditor::filesDropped (const StringArray& f, int, int) { dropping = false; proc.loadFile (File (f[0])); repaint(); }

void ShuffleEditor::mouseDown (const MouseEvent& e)
{
    movingStart = ! choosingStart && overStartMarker (e.getPosition());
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
        const auto folder = File::getSpecialLocation (File::userMusicDirectory).getChildFile ("Slop Schaffler");
        folder.createDirectory();
        dragging = proc.startExport (what, folder.getNonexistentChildFile (what.fileName(), ".wav", true));
        repaint (dragTile);
    }
}

void ShuffleEditor::mouseDrag (const MouseEvent& e)
{
    if (scrubbing)
    {
        // Land on whole bars, so the bars in view are exactly the bars that play
        const double s = (e.x - overview.getX()) / (double) overview.getWidth() * totalSteps() - viewLen / 2, u = snapUnit();
        return scrollTo (std::round (s / u) * u);
    }
    const auto down = e.getMouseDownPosition();
    if (movingStart)
    {
        if (e.mouseWasDraggedSinceMouseDown()) { startGhost = stepAt (jlimit (wave1.getX(), wave1.getRight() - 1, e.x)); repaint (wave1.getUnion (wave2)); }
        return;
    }
    if (wave1.contains (down) || wave2.contains (down)) { if (e.mouseWasDraggedSinceMouseDown()) scrollTo (dragView - e.getDistanceFromDragStartX() * viewLen / wave1.getWidth()); return; }
    if (dragTile.contains (down) && ! dragOutStarted && e.getDistanceFromDragStart() > 4)
    {
        if (dragging == nullptr || dragging->state != ShuffleProcessor::ExportJob::done) return; // still being made: keep holding
        dragOutStarted = true;
        DragAndDropContainer::performExternalDragDropOfFiles ({ dragging->file.getFullPathName() }, false, this);
    }
}

void ShuffleEditor::mouseUp (const MouseEvent& e)
{
    if (std::exchange (movingStart, false) && startGhost >= 0) return placeShuffleStart (std::exchange (startGhost, -1));
    if (std::exchange (scrubbing, false) && proc.isPreviewing()) return playFrom (marker()); // already playing: jump there
    if (render == nullptr || totalSteps() == 0 || e.mouseWasDraggedSinceMouseDown() || e.getNumberOfClicks() > 1) return;
    if (wave1.contains (e.getPosition()) || wave2.contains (e.getPosition()))
        choosingStart ? placeShuffleStart (stepAt (e.x)) : playFrom (std::floor (stepAt (e.x) / snapUnit()) * snapUnit());
}

void ShuffleEditor::mouseDoubleClick (const MouseEvent& e)
{
    if (render == nullptr || ! wave1.contains (e.getPosition())) return;
    if (proc.hasShuffleStart()) return placeShuffleStart (stepAt (e.x));
    const auto& g = render->plan.grid; // double-click = "beat 1 is exactly here"
    proc.moveBeatOne ((g.start + stepAt (e.x) * g.step) / render->sampleRate - render->params.startSec + proc.getAnchor());
}

void ShuffleEditor::mouseMagnify (const MouseEvent& e, float scale)
{
    if (scale > 0) zoom (1 / scale, stepAt (jlimit (wave1.getX(), wave1.getRight(), e.x)));
}

void ShuffleEditor::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    const double d = std::abs (w.deltaX) > std::abs (w.deltaY) ? w.deltaX : w.deltaY;
    if (e.mods.isCommandDown()) zoom (std::exp2 (-d * 2), stepAt (jlimit (wave1.getX(), wave1.getRight(), e.x)));
    else scrollTo (viewStart - d * viewLen * 0.5);
}
