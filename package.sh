#!/bin/zsh
# Makes dist/Slop Schaffler <version>.zip from the last build. Run check.sh first.
set -e; cd "${0:a:h}"
V=$(sed -n 's/^project(.*VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt); P="build/ShuffleCutter_artefacts/Release/VST3/Slop Schaffler.vst3"
codesign --verify --strict "$P"
for a in arm64 x86_64; do lipo "$P/Contents/MacOS/Slop Schaffler" -verify_arch $a || { echo "missing $a"; exit 1 }; done
T=$(mktemp -d); F="$T/Slop Schaffler $V"; mkdir "$F" dist 2>/dev/null || mkdir -p "$F" dist
ditto "$P" "$F/Slop Schaffler.vst3"; cp installer/* "$F/"; chmod +x "$F/"*.command
{ echo "Slop Schaffler is built with these libraries."; echo; echo "JUCE 9 - https://juce.com"; echo
  echo "=== Signalsmith Stretch ==="; cat ThirdParty/signalsmith-stretch/LICENSE.txt; echo; echo "=== Signalsmith Linear ==="; cat ThirdParty/linear/LICENSE.txt; echo
  echo "=== LAME 4.1, the MP3 encoder - https://lame.sourceforge.io ==="; echo "Used unchanged, under the GNU Library General Public License:"; echo; cat ThirdParty/lame/COPYING; } > "$F/Licences.txt"
rm -f "dist/Slop Schaffler $V.zip"; ditto -c -k --norsrc --keepParent "$F" "dist/Slop Schaffler $V.zip"
echo "dist/Slop Schaffler $V.zip"
