#!/bin/zsh
# Builds, runs every check in parallel, and installs only if all pass.
# Usage: ./check.sh <pluginval binary> <audio file>...
set -e; cd "${0:a:h}"; PV="$1"; shift; O=$(mktemp -d)
clang++ -std=c++20 -O2 -Wall -Wextra -fsanitize=address,undefined Tests/EngineTests.cpp -o $O/engine & e=$!
cmake --build build > $O/build.log 2>&1 || { grep error: $O/build.log; exit 1 }
wait $e; V="$PWD/build/ShuffleCutter_artefacts/Release/VST3/Shuffle Cutter.vst3"; pids=()
$O/engine > $O/1.log 2>&1 & pids+=$!
"$PV" --strictness-level 8 --timeout-ms 60000 --validate "$V" > $O/pluginval.log 2>&1 & pids+=$!
mkdir $O/tempo; build/PluginTests_artefacts/Release/PluginTests $O/tempo > $O/0.log 2>&1 & pids+=$!
n=1; for f in "$@"; do n=$((n+1)); mkdir $O/$n; build/PluginTests_artefacts/Release/PluginTests "$f" $O/$n > $O/$n.log 2>&1 & pids+=$!; done
ok=1; for p in $pids; do wait $p || ok=0; done
cat $O/[0-9]*.log; echo "pluginval: $(tail -1 $O/pluginval.log)"
[ $ok = 1 ] || { echo "NOT INSTALLED"; exit 1 }
D=~/Library/Audio/Plug-Ins/VST3; mkdir -p "$D"; ditto "$V" "$D/.new.vst3"
# Swap rather than overwrite: Live may be running the old copy, and that would crash it
[ -e "$D/Shuffle Cutter.vst3" ] && mv "$D/Shuffle Cutter.vst3" $O/old.vst3; mv "$D/.new.vst3" "$D/Shuffle Cutter.vst3"; codesign -v "$D/Shuffle Cutter.vst3"; echo "installed"
