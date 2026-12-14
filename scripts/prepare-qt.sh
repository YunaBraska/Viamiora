#!/bin/sh
# One macOS SDK for native tests and both distribution channels.
set -eu
dest=${1:?pass the Qt cache directory}
version=$(cat tools/qt-version)
sdk="$dest/$version/macos"
if [ ! -x "$sdk/bin/qtpaths" ]; then
    python3 -m venv "$RUNNER_TEMP/aqt"
    "$RUNNER_TEMP/aqt/bin/python" -m pip install --disable-pip-version-check -r tools/requirements.txt >&2
    "$RUNNER_TEMP/aqt/bin/aqt" -c tools/aqt-sha1.ini install-qt -O "$dest" mac desktop "$version" clang_64 \
        -m qtwebview --archives qtbase qtdeclarative qttools qttranslations qtsvg >&2
fi
test "$("$sdk/bin/qtpaths" --qt-version)" = "$version"
printf '%s\n' "$sdk"
