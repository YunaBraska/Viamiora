#!/bin/sh
set -eu

qt_input=${1:?pass the Qt macOS SDK directory}
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
test "$("$qt_input/bin/qtpaths" --qt-version)" = "$(cat "$root/tools/qt-version")"
work=$(mktemp -d "${TMPDIR:-/tmp}/viamiora-qt-rebuild.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
sdk="$work/sdk"
ditto "$qt_input" "$sdk"

# QtWebView is rebuilt against the same Qt kit in a disposable prefix.
# Its only change is a line emitted by QtWebView::initialize(), not by Viamiora.
revision=888911097a7bfe8ca865b3d5e89f4c7e944543cf
archive="$work/qtwebview.tar.gz"
curl --fail --silent --show-error --location \
  "https://codeload.github.com/qt/qtwebview/tar.gz/$revision" --output "$archive"
printf '%s  %s\n' 8e544d7069635ee8488ad16da41d3b30af3e5cc33d92464106b9400ee37752fd "$archive" | shasum -a 256 -c -
mkdir "$work/source"
tar -xf "$archive" --strip-components=1 -C "$work/source"
patch -d "$work/source" -p1 < "$root/tests/fixtures/qtwebview-rebuild.patch"

cmake -S "$work/source" -B "$work/webview" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$sdk" -DCMAKE_INSTALL_PREFIX="$sdk" \
  -DCMAKE_OSX_ARCHITECTURES="$(uname -m)" -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4
cmake --build "$work/webview" --parallel 4
cmake --install "$work/webview"

cmake -S "$root" -B "$work/app" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$sdk" -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
  -DCMAKE_OSX_ARCHITECTURES="$(uname -m)" -DBUILD_TESTING=OFF
cmake --build "$work/app" --parallel 4
python3 "$root/tools/package_macos.py" --app "$work/app/viamiora.app" \
  --qt "$sdk" --output "$work/Viamiora.app" --local-test
python3 "$root/tools/smoke_macos_bundle.py" "$work/Viamiora.app" \
  --expect-stderr 'Viamiora: modified QtWebView initialized'
printf '%s\n' 'Viamiora loaded the modified QtWebView without a publisher signing key.'
