#!/bin/bash
# Build Ace6Logs.app and Ace6Logs.ipa on a macOS runner (iphoneos SDK, ad-hoc signed).
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC="$ROOT/app/Ace6Logs"
OUT="$ROOT/app/build"
APP="$OUT/Payload/Ace6Logs.app"
SDK=$(xcrun --sdk iphoneos --show-sdk-path)

rm -rf "$OUT"
mkdir -p "$APP"

xcrun --sdk iphoneos clang \
	-arch arm64e -miphoneos-version-min=26.0 -isysroot "$SDK" \
	-fobjc-arc -O2 -Wall -Wextra \
	-framework UIKit -framework Foundation -lobjc \
	"$SRC/main.m" "$SRC/AppDelegate.m" "$SRC/SceneDelegate.m" "$SRC/LogViewController.m" \
	-o "$APP/Ace6Logs"

cp "$SRC/Info.plist" "$APP/Info.plist"
cp "$SRC"/AppIcon*.png "$APP/" 2>/dev/null || true

codesign --force --sign - --timestamp=none "$APP"
(cd "$OUT" && /usr/bin/zip -qry Ace6Logs.ipa Payload)
shasum -a 256 "$OUT/Ace6Logs.ipa"
