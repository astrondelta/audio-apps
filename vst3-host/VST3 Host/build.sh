#!/bin/bash
# Builds "VST3 Host.app" with Xcode's compiler only. Expects JUCE next to this folder.
set -euo pipefail
cd "$(dirname "$0")"
export SDKROOT="$(xcode-select -p)/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk"
export J="$PWD/../JUCE/modules"; mkdir -p obj
export FLAGS="-O2 -arch arm64 -mmacosx-version-min=12.0 -DNDEBUG=1 -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 -DJUCE_STANDALONE_APPLICATION=1 -DJUCE_PLUGINHOST_VST3=1 -DJUCE_WEB_BROWSER=0 -DJUCE_USE_CURL=0 -DJUCE_VST3_HOST_CROSS_PLATFORM_UID=1 -w"
one() {
  src="$1"; o="obj/$(basename "$src").o"
  [ "$o" -nt "$src" ] && return 0
  case "$src" in *.c) clang $FLAGS -I"$J" -c "$src" -o "$o";; *.mm) clang++ -std=c++20 $FLAGS -I"$J" -I"$J/juce_audio_processors_headless/format_types/VST3_SDK" -c "$src" -o "$o";; *) clang++ -std=c++20 $FLAGS -I"$J" -I"$J/juce_audio_processors_headless/format_types/VST3_SDK" -c "$src" -o "$o";; esac || { echo "FAILED $src"; return 1; }
}
export -f one
{ for m in core events data_structures graphics gui_basics gui_extra audio_basics audio_devices audio_formats audio_processors_headless audio_processors audio_utils; do
    d="$J/juce_$m"
    for f in "$d"/juce_*.mm "$d"/juce_*.cpp "$d"/juce_*.c; do
      [ -f "$f" ] || continue
      case "$f" in *.cpp) [ -f "${f%.cpp}.mm" ] && continue;; esac
      printf '%s\0' "$f"
    done
  done; printf '%s\0' "$PWD/Main.cpp"; } | xargs -0 -n1 -P"$(sysctl -n hw.ncpu)" bash -c 'one "$0"'
APP="VST3 Host.app"; mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"; cp Info.plist "$APP/Contents/"; cp AppIcon.icns "$APP/Contents/Resources/"
FW=""; for f in Cocoa Foundation IOKit Security QuartzCore WebKit Accelerate CoreAudio CoreMIDI AudioToolbox CoreAudioKit DiscRecording AVFoundation AVFAudio UserNotifications; do FW="$FW -framework $f"; done
clang++ -arch arm64 -mmacosx-version-min=12.0 obj/*.o $FW -weak_framework Metal -weak_framework MetalKit -o "$APP/Contents/MacOS/VST3Host"
codesign --force --sign - "$APP"
echo "Built $APP"
