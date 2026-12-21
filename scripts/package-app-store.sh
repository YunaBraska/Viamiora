#!/bin/sh
set -eu

version=${1:?missing App Store marketing version}
build_number=${2:?missing App Store build number}
: "${MACOS_APP_STORE_APPLICATION_IDENTITY:?missing App Store signing identity}"
: "${MACOS_SIGNING_KEYCHAIN:?Missing Store signing keychain}"
: "${MACOS_APP_STORE_PROFILE_PATH:?missing App Store provisioning profile}"
: "${RUNNER_TEMP:?missing temporary runner directory}"

cmake --version
ninja --version
qt=$(sh scripts/prepare-qt.sh "$RUNNER_TEMP/Qt")

cmake -S . -B build-store -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$qt" -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
  -DCMAKE_OSX_ARCHITECTURES='arm64;x86_64' -DBUILD_TESTING=OFF \
  -DVIAMIORA_VERSION="$version" -DSPARKLE_ROOT=
cmake --build build-store --parallel 4
python3 tools/package_macos.py --app build-store/viamiora.app \
  --qt "$qt" --output dist/app-store/Viamiora.app --timestamp \
  --keychain "$MACOS_SIGNING_KEYCHAIN" --identity "$MACOS_APP_STORE_APPLICATION_IDENTITY" \
  --app-store-profile "$MACOS_APP_STORE_PROFILE_PATH" \
  --app-store-build-number "$build_number"
