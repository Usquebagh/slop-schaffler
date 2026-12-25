#!/bin/zsh
# Installs Slop Schaffler for this Mac user. No password needed.
# (Folders can be changed from outside only so the installer itself can be tested.)
setopt null_glob
here="${0:a:h}"; name="Slop Schaffler.vst3"; from="$here/$name"
to="${SCHAFFEL_DEST:-$HOME/Library/Audio/Plug-Ins/VST3}"; trash="${SCHAFFEL_TRASH:-$HOME/.Trash}"
fail() { echo; echo "Not installed: $1"; echo "Anything already installed has been left as it was."; exit 1 }

echo; echo "Installing Slop Schaffler by Lektroboy..."
[ -d "$from" ] || fail "\"$name\" must be in the same folder as this installer. Unzip everything first."
codesign --verify --strict "$from" 2>/dev/null || fail "the plugin looks damaged. Please download it again."
mkdir -p "$to" "$trash" || fail "couldn't open $to"

new="$to/.schaffel-installing.vst3"; rm -rf "$new"
ditto "$from" "$new" || { rm -rf "$new"; fail "couldn't copy to $to" }
# macOS marks downloads as quarantined, and Live won't load a quarantined plugin that has no
# paid Apple certificate. This clears the mark from this one plugin only.
xattr -dr com.apple.quarantine "$new" 2>/dev/null

# Older copies, including under its first names, go to the Trash. They are not erased.
stamp=$(date +%Y-%m-%d-%H%M%S)
for old in "$name" "Schaffel Slicer.vst3" "Shuffle Cutter.vst3"; do
  if [ -e "$to/$old" ]; then
    mv "$to/$old" "$trash/${old:r} $stamp.vst3" || { rm -rf "$new"; fail "couldn't move the old version to the Trash" }
    echo "Moved the old ${old:r} to the Trash."
  fi
done
mv "$new" "$to/$name" || fail "couldn't put the plugin in place"

echo; echo "Done! Slop Schaffler is installed."
pgrep -x Live >/dev/null && echo "Ableton Live is open: save your set, then quit and reopen Live."
echo "In Live, search the browser for \"Slop\" and drag it onto a MIDI track."
echo "If it isn't there: Live's Settings > Plug-Ins, and turn on \"Use VST3 Plug-In System Folders\"."
echo; echo "You can close this window."
