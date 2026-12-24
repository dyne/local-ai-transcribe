SHELL := /bin/sh
CMAKE ?= cmake
BUILD_DIR ?= build/native
CMAKE_OPTIONS ?=
PROFILE ?= local-preview
PWSH ?= pwsh
REVISION ?= $(shell git rev-parse HEAD)
VALIDATION_WORK ?=
VALIDATION_OPTIONS ?=
VALIDATION ?= NPU
HARDWARE_EXE ?= $(BUILD_DIR)/local-ai-transcribe$(if $(filter Windows_NT,$(OS)),.exe)
HARDWARE_EVIDENCE ?= $(BUILD_DIR)/hardware-evidence
HARDWARE_OPTIONS ?=

.PHONY: all configure build test test-quick test-desktop-quick package validate test-hardware install run clean
all: build

configure:
	$(CMAKE) -S . -B "$(BUILD_DIR)" -DCMAKE_BUILD_TYPE=Release -DTRANSCRIBE_PROFILE=$(PROFILE) $(CMAKE_OPTIONS) -DTRANSCRIBE_BUILD_GUI=ON

build: configure
	$(CMAKE) --build "$(BUILD_DIR)" --config Release --parallel 2 --verbose

test: build
	ctest --test-dir "$(BUILD_DIR)" -C Release --no-tests=error --output-on-failure

# Iterate locally without running the four-case desktop capture matrix.
test-quick: build
	ctest --test-dir "$(BUILD_DIR)" -C Release --no-tests=error --output-on-failure --exclude-regex '^desktop_application_journeys$$'

test-desktop-quick: configure
	$(CMAKE) --build "$(BUILD_DIR)" --config Release --parallel 2 --target desktop-journey-quick

ifeq ($(OS),Windows_NT)
package: build
	$(CMAKE) --build "$(BUILD_DIR)" --config Release --target native-package

validate:
	@test -n "$(VALIDATION_WORK)" || { printf '%s\n' 'Set VALIDATION_WORK to a directory outside the source tree.'; exit 1; }
	"$(PWSH)" -NoProfile -File tools/native/BuildAndPackage.ps1 -Work "$(VALIDATION_WORK)" -Revision "$(REVISION)" -Validation "$(VALIDATION)" $(VALIDATION_OPTIONS)

install: package
	@printf '%s\n' 'Extract the native archive in $(BUILD_DIR) to your chosen application directory.'
else
package validate install:
	@printf '%s\n' 'Release packaging and inference validation require Windows. Use make build and make test for Linux preview.'
	@exit 2
endif

test-hardware:
	"$(PWSH)" -NoProfile -File tools/native/SmokeNpu.ps1 -Executable "$(HARDWARE_EXE)" -Evidence "$(HARDWARE_EVIDENCE)" $(HARDWARE_OPTIONS)

run:
	"$(BUILD_DIR)/local-ai-transcribe" $(ARGS)

clean:
	$(CMAKE) -E rm -rf "$(BUILD_DIR)"
