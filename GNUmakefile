SHELL := /bin/sh
CMAKE ?= cmake
BUILD_DIR ?= build/native
CMAKE_OPTIONS ?=
PWSH ?= pwsh
REVISION ?= $(shell git rev-parse HEAD)
VALIDATION_WORK ?=
VALIDATION_OPTIONS ?=
PYTHON ?= .venv/bin/python

.PHONY: all configure build test package validate install run clean reference-test
all: build

configure:
	$(CMAKE) -S . -B "$(BUILD_DIR)" -DCMAKE_BUILD_TYPE=Release $(CMAKE_OPTIONS)

build: configure
	$(CMAKE) --build "$(BUILD_DIR)" --config Release --parallel 2 --verbose

test: build
	ctest --test-dir "$(BUILD_DIR)" -C Release --no-tests=error --output-on-failure

package: build
	$(CMAKE) --build "$(BUILD_DIR)" --config Release --target native-package

validate:
	@test -n "$(VALIDATION_WORK)" || { printf '%s\n' 'Set VALIDATION_WORK to a directory outside the source tree.'; exit 1; }
	"$(PWSH)" -NoProfile -File tools/native/BuildAndPackage.ps1 -Work "$(VALIDATION_WORK)" -Revision "$(REVISION)" $(VALIDATION_OPTIONS)

install: package
	@printf '%s\n' 'Extract the native archive in $(BUILD_DIR) to your chosen application directory.'

run:
	"$(BUILD_DIR)/local-ai-transcribe" $(ARGS)

reference-test:
	$(PYTHON) -m pytest

clean:
	$(CMAKE) -E rm -rf "$(BUILD_DIR)"
