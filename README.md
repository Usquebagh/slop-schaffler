# Slop Schaffler

**by Lektroboy**

Turns straight 4/4 songs into a shuffle. Drop in a whole track or a loop, and Slop Schaffler cuts a slice out of every beat and closes the gap, so four-on-the-floor becomes a rolling triplet *schaffel* groove.

It's a VST3 instrument for macOS, made for Ableton Live.

![Slop Schaffler, with a drum loop above and its shuffled result below](docs/slop-schaffler.png)

## How it works

Each beat of a 4/4 song has four 16th notes. Remove the third one, really remove it rather than mute it, and three are left:

```
before   | 1  2  3  4 | 1  2  3  4 |     straight
cut      | 1  2  x  4 | 1  2  x  4 |
after    | 1  2  4 | 1  2  4 |           shuffle
```

Every kick survives and the off-beat now falls two thirds of the way through the beat. The beats are shorter, so a 136 BPM song comes out at about 181 BPM. Slop Schaffler can then stretch it back to your project's tempo without changing the pitch.

## Features

- **Whole songs or loops.** It works out the tempo, the first beat, and whether the file is a loop or a full track. Type the BPM if it guesses wrong.
- **Project tempo or sample tempo.** Follow Live's tempo and play button with the pitch locked, or play at the song's own new speed.
- **Clean to messy.** CUT SIZE sets how much of each slice goes, from straight, through loose swing, to a full triplet shuffle. OFFSET slides the grid against the audio.
- **Blend the joins.** REVERB lets the sound just before each cut ring on over the join, with a short room that is mostly gone in a fifth of a second. At 0% it adds nothing.
- **Any pattern.** Sixteen step keys choose which slices are cut, with presets. Slices can be 8ths, 16ths, 32nds or 64ths, for slow beats or fast jungle.
- **Start of shuffle.** For songs with a loose intro, mark the first real beat. The intro plays uncut and the shuffle starts there, on a bar line.
- **Loop and explore.** Click the waveform to loop 8 or 16 bars from there. Scroll, zoom, and compare with the original.
- **Get it out.** Drag the result straight into Live, or save a WAV or a 320 kbps MP3 at the tempo you're hearing.

Here the shuffle starts at the red marker, and the intro before it is left uncut:

![The red marker showing where the shuffle starts, with an uncut intro to its left](docs/start-of-shuffle.png)

## Install

You need macOS 12 or later, on Apple silicon or Intel, and a host that loads VST3 instruments. There is no Windows version.

1. **[Download Slop Schaffler 1.3.0](https://github.com/Usquebagh/slop-schaffler/raw/main/download/Slop-Schaffler-1.3.0.zip)** (zip, 10 MB) and unzip it.
2. Double-click **Install Slop Schaffler.command**. It doesn't need a password.
3. Restart Live, search the browser for "Slop" and drag it onto a MIDI track.

The plugin isn't signed with a paid Apple certificate, so macOS will probably block the installer the first time. Open **System Settings > Privacy & Security** and click **Open Anyway**. The installer then clears macOS's download mark from this one plugin so that Live can load it.

To remove it, double-click **Uninstall Slop Schaffler.command**. It moves the plugin to the Trash and leaves your audio alone.

## Quick start

1. Drop a song on the window and check the BPM.
2. Click the waveform to loop from that bar.
3. Turn **CUT SIZE**, then **OFFSET**. These two decide how clean or messy it sounds.
4. Add a little **REVERB** if the joins sound too abrupt. Try 20 to 40%.
5. Choose **PROJECT TEMPO** to follow Live, or **SAMPLE TEMPO** for the song's own speed.
6. Drag the result into Live. Turn Warp off on the clip and set its Start to 0, as the file is already exactly in time.

| CUT SIZE (3rd of 4, at 1/16) | Off-beat lands at | Feel |
|---|---|---|
| 0% | 50% | Straight |
| 50% | 57% | Light swing |
| 70% | 61% | Loose swing |
| 100% | 67% | Full triplet shuffle |

## Good to know

- It expects a steady tempo. Songs that speed up and slow down will drift off the grid.
- Files can be up to 20 minutes long.
- Big tempo changes soften drums a little. The closer the project is to the "BPM out" figure, the punchier it stays.
- Only use music you have the right to use.

## Build it yourself

You need Apple's Command Line Tools, CMake and Ninja.

```bash
git clone --depth 1 --branch 9.0.7 https://github.com/juce-framework/JUCE.git JUCE
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The plugin is written to `build/ShuffleCutter_artefacts/Release/VST3`. The project was first called Shuffle Cutter, and still uses that name internally so that older Live sets keep working.

| Path | What it is |
|---|---|
| `Source/Engine.h` | The slicing itself, in plain C++ |
| `Source/Detect.h` | Finds the tempo, the first beat, and loop or track |
| `Source/Processor.*` | Playback, time-stretching and export |
| `Source/Editor.*` | The window |
| `Tests/` | Tests for the engine and the whole plugin |
| `check.sh` | Builds, tests, and installs only if everything passes. Needs [pluginval](https://github.com/Tracktion/pluginval) |
| `download/` | The ready-made zip |
| `package.sh` | Makes the zip, with the installer and uninstaller |

## Credits

- [JUCE](https://juce.com), used under its own [licence terms](https://github.com/juce-framework/JUCE/blob/master/LICENSE.md)
- [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) and [Signalsmith Linear](https://github.com/Signalsmith-Audio/linear), MIT licence, included in `ThirdParty`
- [LAME](https://lame.sourceforge.io) 4.1, the MP3 encoder, under the LGPL. The encoder's source is unchanged and included in `ThirdParty/lame`, with our own `config.h`
