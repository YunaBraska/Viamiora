#!/bin/sh
set -eu
# The app signs in and stores a disposable login. Never run on a developer's desktop.
test "${GITHUB_ACTIONS:-}" = true && test "${RUNNER_ENVIRONMENT:-}" = github-hosted || exit 1
qt=$(sh scripts/prepare-qt.sh "$RUNNER_TEMP/Qt")
cmake -S tests/listing -B build-listing -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$qt" -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 -DBUILD_TESTING=OFF -DSPARKLE_ROOT= \
    -DVIAMIORA_VERSION=2026.12.23
cmake --build build-listing --target viamiora --parallel 4
python3 tests/listing/portal.py
