.PHONY: build test run check package

VIAMIORA_QT ?= $(shell qtpaths --query QT_INSTALL_PREFIX)
BUNDLE := build/package-$(shell uuidgen)/Viamiora.app

build:
	cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
		-DCMAKE_PREFIX_PATH="$(VIAMIORA_QT)" \
		-DSPARKLE_ROOT="$$SPARKLE_ROOT" \
		$(if $(VIAMIORA_VERSION),-DVIAMIORA_VERSION="$$VIAMIORA_VERSION") \
		$(if $(filter true,$(UNIVERSAL)),'-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64')
	cmake --build build

test: build
	ctest --test-dir build --output-on-failure

run: build
	open build/viamiora.app

check: test package
	python3 tests/PackageArtifactTest.py $(BUNDLE)
	python3 tools/smoke_macos_bundle.py $(BUNDLE)

package: build
	python3 tools/package_macos.py --app build/viamiora.app --qt "$(VIAMIORA_QT)" --output $(BUNDLE) --local-test
	@echo "$(BUNDLE)"
