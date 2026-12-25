#pragma once
#include "Processor.h"

struct Look : juce::LookAndFeel_V4
{
    Look();
    void drawRotarySlider (juce::Graphics&, int, int, int, int, float, float, float, juce::Slider&) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool, bool) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool, bool) override;
};

class ShuffleEditor : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    explicit ShuffleEditor (ShuffleProcessor&);
    ~ShuffleEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int, int) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dropping = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dropping = false; repaint(); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    struct Dial { juce::Slider s; juce::Label l; std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> a; };
    void timerCallback() override;
    void refresh();
    void setView (double startStep, double lengthSteps);
    bool isProjectTempo() const;
    void setProjectTempo (bool);
    void preset (std::initializer_list<int>);
    void drawWave (juce::Graphics&, juce::Rectangle<int>, bool result);
    void shiftBeat (int sixteenths);
    int totalSteps() const { return render != nullptr ? render->plan.grid.steps : 0; }
    int perBar() const { return render != nullptr ? render->plan.grid.perBar : 16; }
    double stepAt (int x) const { return viewStart + (x - wave1.getX()) / (double) wave1.getWidth() * viewLen; }

    ShuffleProcessor& proc;
    Look look;
    Render::Ptr render;
    juce::String status;
    double shownBpm = 0, viewStart = 0, viewLen = 128, head = -1, wantedBeats = 32, dragView = 0;
    std::shared_ptr<ShuffleProcessor::ExportJob> saving, dragging;
    int dragState = -1;
    bool dropping = false, dragOutStarted = false, scrubbing = false;
    juce::Rectangle<int> wave1, wave2, overview, dragTile, stepRow;

    std::array<Dial, 7> dials;
    juce::Label bpmBox, barsBox;
    juce::TextButton load { "LOAD" }, half { "/2" }, twice { "x2" }, detect { "DETECT" }, loopMode { "LOOP" }, trackMode { "TRACK" };
    juce::TextButton earlier { "<" }, later { ">" }, preview { "PLAY 8 BARS" }, original { "HEAR ORIGINAL" }, sampleTempo { "SAMPLE TEMPO" }, projectTempo { "PROJECT TEMPO" }, save { "SAVE WAV" };
    juce::TextButton zooms[4] { juce::TextButton { "8 BARS" }, juce::TextButton { "2 BARS" }, juce::TextButton { "1 BAR" }, juce::TextButton { "1 BEAT" } };
    juce::TextButton presets[5] { juce::TextButton { "2ND OF 4" }, juce::TextButton { "3RD OF 4" }, juce::TextButton { "4TH OF 4" }, juce::TextButton { "EVERY 3RD" }, juce::TextButton { "NONE" } };
    juce::TextButton steps[16];
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>> attachments;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::TooltipWindow tips { this, 600 };
};
