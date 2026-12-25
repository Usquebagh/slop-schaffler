#!/bin/zsh
# Moves Slop Schaffler to the Trash. Nothing is erased, and songs are never touched.
# (Folders can be changed from outside only so this can be tested.)
from="${SCHAFFEL_DEST:-$HOME/Library/Audio/Plug-Ins/VST3}"; trash="${SCHAFFEL_TRASH:-$HOME/.Trash}"
found=()
for name in "Slop Schaffler" "Schaffel Slicer" "Shuffle Cutter"; do # current and earlier names
  [ -e "$from/$name.vst3" ] && found+=("$name")
done

echo
if [ ${#found} = 0 ]; then
  echo "Slop Schaffler isn't installed for this user, so there's nothing to remove."
  echo; echo "You can close this window."; exit 0
fi
echo "This will move to the Trash:"
for name in $found; do echo "  $name"; done
echo "Live sets that use it will show it as missing until you install it again."
echo; printf "Type y and press Return to uninstall, or just press Return to cancel: "
read -r answer
[[ "$answer" == [yY]* ]] || { echo; echo "Cancelled. Nothing was changed."; exit 0 }

echo; mkdir -p "$trash"; stamp=$(date +%Y-%m-%d-%H%M%S); failed=0
for name in $found; do
  if mv "$from/$name.vst3" "$trash/$name $stamp.vst3"; then echo "Moved $name to the Trash."
  else echo "Couldn't move $name. You can drag it to the Trash yourself from: $from"; failed=1; fi
done
[ $failed = 0 ] || exit 1
echo; echo "Done! Slop Schaffler is uninstalled."
pgrep -x Live >/dev/null && echo "Ableton Live is open: quit and reopen it to finish."
echo "Clips you dragged into Live are still in your Music folder, because your sets may use them."
echo; echo "You can close this window."
