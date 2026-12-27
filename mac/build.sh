#!/bin/bash
# builds mac/out/Flux.app and Flux-mac-<version>.zip (on a Mac, or GitHub's: .github/workflows/mac.yml)
set -eo pipefail
cd "$(dirname "$0")"
F=; V=$(cat VERSION); T=arm64-apple-macos14.0; O=out; A=$O/Flux.app/Contents
rm -rf $O; mkdir -p $A/MacOS $A/Resources $O/o
clang -target $T -Os -Wall -Wextra -c src/smc.c -o $O/o/smc.o || F=1
clang -target $T -Os -Wall -Wextra -c src/hw.c -o $O/o/hw.o || F=1
clang -target $T -Os -Wall -Wextra src/fand.c src/smc.c -framework IOKit -framework CoreFoundation -o $A/MacOS/flux-fand || F=1
swiftc -target $T -swift-version 5 -O -whole-module-optimization -import-objc-header src/hw.h src/Core.swift src/UI.swift src/main.swift $O/o/smc.o $O/o/hw.o \
  -framework AppKit -framework SwiftUI -framework IOKit -framework ServiceManagement -framework UserNotifications -framework CryptoKit -o $A/MacOS/Flux || F=1
[ -z "$F" ]
cp res/*.ttf res/flux_wordmark.png $A/Resources/
mkdir $O/i.iconset
for s in 16 32 128 256 512; do sips -z $s $s res/icon.png --out $O/i.iconset/icon_${s}x$s.png >/dev/null; sips -z $((s*2)) $((s*2)) res/icon.png --out $O/i.iconset/icon_${s}x$s@2x.png >/dev/null; done
iconutil -c icns $O/i.iconset -o $A/Resources/Flux.icns
cat > $A/Info.plist <<P
<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd"><plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>com.flux.mac</string><key>CFBundleName</key><string>Flux</string><key>CFBundleExecutable</key><string>Flux</string><key>CFBundleIconFile</key><string>Flux</string>
<key>CFBundlePackageType</key><string>APPL</string><key>CFBundleShortVersionString</key><string>$V</string><key>CFBundleVersion</key><string>$V</string><key>LSMinimumSystemVersion</key><string>14.0</string>
<key>LSUIElement</key><true/><key>NSHighResolutionCapable</key><true/><key>ATSApplicationFontsPath</key><string>.</string><key>NSAppleEventsUsageDescription</key><string>To install the fan helper.</string></dict></plist>
P
codesign --force --sign - -i com.flux.fand $A/MacOS/flux-fand
codesign --force --sign - $O/Flux.app
codesign --verify --strict $O/Flux.app
ditto -c -k --keepParent $O/Flux.app $O/Flux-mac-$V.zip
rm -rf $O/o $O/i.iconset
