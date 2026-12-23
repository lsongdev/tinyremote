.DEFAULT_GOAL := all

OS := $(shell uname -s)
MACHINE := $(shell uname -m)
ARCH := $(if $(filter x86_64 amd64,$(MACHINE)),amd64,$(if $(filter aarch64 arm64,$(MACHINE)),arm64,$(MACHINE)))
OUT := build
LINUX_BUILD := .build/linux
CMAKE_ARGS ?=

.PHONY: all macos linux clean

ifeq ($(OS),Darwin)
all: macos
else ifeq ($(OS),Linux)
all: linux
else
all:
	@echo 'Unsupported host OS; use windows/build.ps1 on Windows.' >&2; exit 1
endif

macos:
	./tailrtc/scripts/build_mbedtls_min.sh
	./macos/build.sh --host --release
	mkdir -p $(OUT)
	@set -e; tmp=$$(mktemp $(OUT)/.tailremoted-darwin-$(ARCH).XXXXXX); trap 'rm -f "$$tmp"' EXIT; cp macos/.build/host-dist/tailremote-host "$$tmp"; chmod 755 "$$tmp"; mv -f "$$tmp" $(OUT)/tailremoted-darwin-$(ARCH)
	cp LICENSE THIRD_PARTY_LICENSES.md $(OUT)/
	@echo 'Built $(OUT)/tailremoted-darwin-$(ARCH)'

linux:
	cmake -S linux -B $(LINUX_BUILD) -DCMAKE_BUILD_TYPE=Release -DTAILREMOTE_EMBED_WEB=ON $(CMAKE_ARGS)
	cmake --build $(LINUX_BUILD) --target tailremoted --parallel
	mkdir -p $(OUT)
	@set -e; tmp=$$(mktemp $(OUT)/.tailremoted-linux-$(ARCH).XXXXXX); trap 'rm -f "$$tmp"' EXIT; cp $(LINUX_BUILD)/tailremoted "$$tmp"; chmod 755 "$$tmp"; mv -f "$$tmp" $(OUT)/tailremoted-linux-$(ARCH)
	cp LICENSE THIRD_PARTY_LICENSES.md $(OUT)/
	@echo 'Built $(OUT)/tailremoted-linux-$(ARCH)'

clean:
	rm -rf $(OUT) $(LINUX_BUILD) macos/.build/host-scratch macos/.build/host-dist macos/.build/host-web
	rm -f macos/Sources/TailRemote/EmbeddedWebData.generated.swift
