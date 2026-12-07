#!/bin/sh
set -eu

version=${1:?missing App Store marketing version}
build_number=${2:?missing App Store build number}
: "${MACOS_APP_STORE_APPLICATION_IDENTITY:?missing App Store signing identity}"
: "${MACOS_APP_STORE_PROFILE_PATH:?missing App Store provisioning profile}"
: "${RUNNER_TEMP:?missing temporary runner directory}"

qt_version=6.12.1
qt="$RUNNER_TEMP/Qt/$qt_version/macos"
brew install cmake ninja
python3 -m venv "$RUNNER_TEMP/aqt"
"$RUNNER_TEMP/aqt/bin/python" -m pip install --disable-pip-version-check aqtinstall==3.3.0
"$RUNNER_TEMP/aqt/bin/aqt" -c tools/aqt-sha1.ini install-qt -O "$RUNNER_TEMP/Qt" mac desktop "$qt_version" clang_64 \
  -m qtwebview --archives qtbase qtdeclarative qttools qttranslations qtsvg

cmake -S . -B build-store -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$qt" -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
  -DCMAKE_OSX_ARCHITECTURES='arm64;x86_64' -DBUILD_TESTING=OFF \
  -DVIAMIORA_VERSION="$version"
cmake --build build-store --parallel 4
python3 tools/package_macos.py --app build-store/viamiora.app \
  --qt "$qt" --output dist/app-store/Viamiora.app --timestamp \
  --identity "$MACOS_APP_STORE_APPLICATION_IDENTITY" \
  --app-store-profile "$MACOS_APP_STORE_PROFILE_PATH" \
  --app-store-build-number "$build_number"
