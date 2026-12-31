# ps5-native-app-boilerplate - Linux/WSL build entry points.
# Copyright (C) 2026 BlackBearReloaded
# SPDX-License-Identifier: GPL-3.0-or-later

SHELL := /bin/bash
.DEFAULT_GOAL := app

-include .env

APP_DEFINITIONS ?=
APP_INCLUDE_PATHS ?=
APP_STATIC_ARCHIVES ?=
APP_RUNTIME_MODULES ?=
APP_WRAP_SYMBOLS ?=
APP_SOURCE_DIR ?=
APP_PARAM ?=
APP_SCE_SYS ?=
APP_ASSETS ?= assets
APP_ROOT_FILES ?=
# Bundle Lapy's exact-title one-shot helper (lapy.elf); the app needs it to
# reach /data when no resident Lapy daemon is running.
APP_LAPY_HELPER ?= 1
APP_IMPORT_STUBS ?=
# Empty selects the pinned ps5-opengl release (tools/fetch-opengl-sdk.sh).
PS5_OPENGL_PREFIX ?=

# The app always builds against ps5-opengl (the ps5-homebrew-ui kit draws with
# it); user APP_* values append. The OpenGL runtime needs the process-lifetime
# heap (src/runtime/app_heap.c) and the splash hold (src/runtime/runtime_shims.c).
OPENGL_SDK := .deps/ps5-opengl/current
override APP_DEFINITIONS := $(strip GL_GLEXT_PROTOTYPES=1 $(APP_DEFINITIONS))
override APP_INCLUDE_PATHS := $(strip src external/ps5-forwarder-format/include $(OPENGL_SDK)/include $(APP_INCLUDE_PATHS))
override APP_STATIC_ARCHIVES := $(strip .deps/ps5-opengl/libps5opengl-group.a $(APP_STATIC_ARCHIVES))
override APP_IMPORT_STUBS := $(strip $(OPENGL_SDK)/lib/libSceAgc.so \
	$(OPENGL_SDK)/lib/libSceAgcDriver.so $(APP_IMPORT_STUBS))
override APP_WRAP_SYMBOLS := $(strip sceSystemServiceHideSplashScreen \
	malloc calloc realloc free posix_memalign malloc_usable_size fcntl $(APP_WRAP_SYMBOLS))

# SteamGridDB API key: taken from the environment (an env var locally via .env,
# or the GitHub Actions secret in CI), never committed. When set, it is baked
# in as the default key the app uses when the user has not entered one in
# Settings. The value is alphanumeric, which the build's definition validator
# accepts without quoting.
STEAMGRIDDB_API_KEY ?=
ifneq ($(strip $(STEAMGRIDDB_API_KEY)),)
override APP_DEFINITIONS := $(strip STEAMGRIDDB_API_KEY=$(STEAMGRIDDB_API_KEY) $(APP_DEFINITIONS))
endif
export STEAMGRIDDB_API_KEY

# Feature flags (src/fwd/features.hpp): FEATURES="PAYLOAD_TARGET=1" turns a flag
# on for this build; each NAME=VALUE becomes FWD_FEATURE_NAME=VALUE.
FEATURES ?=
override APP_DEFINITIONS := $(strip $(addprefix FWD_FEATURE_,$(FEATURES)) $(APP_DEFINITIONS))
PACBREW_PACKAGES ?=
# SteamGridDB and YouTube use libcurl; the theme-music preview and the AT9
# conversion decode AAC with FAAD2.
override PACBREW_PACKAGES := $(strip libcurl faad2 $(filter-out libcurl faad2,$(PACBREW_PACKAGES)))
PACBREW_INCLUDE_PATHS ?=
PACBREW_STATIC_ARCHIVES ?=
PS5_HOST ?=
FTP_PORT ?= 2121
DEPLOY_FORMAT ?= folder
PS5_FTP_USER ?= anonymous
PS5_FTP_PASSWORD ?= codex
DEPLOY_DRY_RUN ?= 0
TITLE_ID ?=
APP_NAME ?=
APP_CATEGORY ?= game
CONTENT_SUFFIX ?=
HOST_CC ?= clang
HOST_CXX ?= clang++
HOST_CC ?= clang
HOST_TEST_CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic -Werror \
	-ffunction-sections -fdata-sections
HOST_TEST_CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror \
	-ffunction-sections -fdata-sections
HOST_TEST_LDFLAGS ?= -Wl,--gc-sections
GTEST_ARGS ?=
BUILD_JOBS ?= $(shell nproc 2>/dev/null || echo 2)
USE_CCACHE ?= 1
export BUILD_JOBS USE_CCACHE
export HOST_CC HOST_CXX HOST_TEST_CFLAGS HOST_TEST_CXXFLAGS HOST_TEST_LDFLAGS
export APP_DEFINITIONS APP_INCLUDE_PATHS APP_STATIC_ARCHIVES APP_RUNTIME_MODULES APP_WRAP_SYMBOLS
export APP_SOURCE_DIR APP_PARAM APP_SCE_SYS APP_ASSETS APP_ROOT_FILES
export APP_LAPY_HELPER APP_IMPORT_STUBS PS5_OPENGL_PREFIX
export PACBREW_PACKAGES PACBREW_INCLUDE_PATHS PACBREW_STATIC_ARCHIVES
export PS5_HOST FTP_PORT DEPLOY_FORMAT PS5_FTP_USER PS5_FTP_PASSWORD DEPLOY_DRY_RUN
export TITLE_ID APP_NAME APP_CATEGORY CONTENT_SUFFIX

RUNTIME := runtime/libc.prx
RUNTIME_INPUTS := tools/rebuild-libc.sh tools/build-host-tools.sh tools/ninja-build.sh \
	$(wildcard tooling/native/*.cpp tooling/native/*.hpp) \
	$(wildcard tooling/native/runtime/*.txt)

# The PS5 Forwarder Format (external/ps5-forwarder-format, a git submodule):
# its prebuilt template is what every forwarder is made from, and its
# launcher payload is what the app starts when no launcher is running. Plain
# builds copy them; `make standard-template` rebuilds them from the format's
# sources inside the submodule (then commit them there).
FWD_STD := external/ps5-forwarder-format
PAYLOAD_SDK := $(CURDIR)/.deps/native/ps5-payload-sdk
LAUNCHER_ELF := assets/launcher/fwd-launcher.elf
FORWARDER_EBOOT := assets/forwarder-template/eboot.bin

$(LAUNCHER_ELF): $(FWD_STD)/template/launcher.elf
	@mkdir -p $(dir $@)
	@cp $< $@

$(FORWARDER_EBOOT): $(FWD_STD)/template/eboot.bin $(FWD_STD)/template/sce_module/libc.prx
	@mkdir -p assets/forwarder-template/sce_module
	@cp $(FWD_STD)/template/eboot.bin $@
	@cp $(FWD_STD)/template/sce_module/libc.prx assets/forwarder-template/sce_module/libc.prx

.PHONY: standard-template
standard-template: $(RUNTIME)
	@printf '%s\n' '==> [format] Rebuilding the launcher payload and the forwarder program'
	@$(MAKE) --no-print-directory -C $(FWD_STD) launcher embed PS5_PAYLOAD_SDK=$(PAYLOAD_SDK)
	@APP_SOURCE_DIR=$(FWD_STD)/forwarder/src APP_PARAM=$(FWD_STD)/forwarder/param.json \
		APP_INCLUDE_PATHS=$(FWD_STD)/include APP_SCE_SYS=sce_sys APP_ASSETS= \
		APP_DEFINITIONS= APP_STATIC_ARCHIVES= APP_IMPORT_STUBS= APP_WRAP_SYMBOLS= \
		APP_RUNTIME_MODULES= APP_ROOT_FILES= APP_LAPY_HELPER=0 bash tools/build.sh Folder >/dev/null
	@mkdir -p $(FWD_STD)/template/sce_module
	@cp dist/PPSA99100/eboot.bin $(FWD_STD)/template/eboot.bin
	@cp dist/PPSA99100/sce_module/libc.prx $(FWD_STD)/template/sce_module/libc.prx
	@printf '%s\n' '==> [format] Template rebuilt in $(FWD_STD)/template; commit it there'

.PHONY: opengl
opengl:
	@printf '%s\n' '==> [opengl] Preparing the ps5-opengl SDK link group'
	@bash tools/prepare-opengl.sh

.PHONY: all app build init doctor test test-deps test-unit test-integration libc deps pacbrew pacbrew-list assets-check format format-check tidy lint check ffpkg ffpfsc packages sandbox-elevation-example sandbox-elevation-ffpfsc update-check-example test-update-check test-rom-name test-settings test-features test-x360-library test-psx-library test-youtube test-at9-trim test-at9-encode test-mp4-aac test-at9-convert self-update-helper self-update-example test-self-update deploy undeploy clean distclean help

all: app
build: app

init:
	@printf '%s\n' '==> [init] Configuring the application identity in sce_sys/param.json'
	@bash tools/init-project.sh sce_sys/param.json

doctor:
	@printf '%s\n' '==> [doctor] Checking the Linux/WSL host without changing it'
	@bash tools/doctor.sh

test: test-unit test-integration test-elevation test-update-check test-self-update test-rom-name test-settings test-features test-x360-library test-psx-library test-eden-library test-youtube test-at9-trim test-at9-encode test-mp4-aac test-at9-convert

.PHONY: app-assets
# Rebuild the app's own sce_sys presentation assets (icon0.png, pic0.dds,
# pic1.dds) from the source artwork kept next to them, with the in-tree
# encoders. Run after replacing sce_sys/icon-source.png or
# sce_sys/background-source.png.
app-assets:
	@printf '%s\n' '==> [assets] Building tools/make-app-assets'
	@$(HOST_CXX) -std=c++20 -O2 -I src tools/make-app-assets.cpp src/fwd/image.cpp \
		-o build/make-app-assets
	@printf '%s\n' '==> [assets] Encoding sce_sys/icon0.png, pic0.dds, pic1.dds'
	@build/make-app-assets --icon sce_sys/icon-source.png \
		--background sce_sys/background-source.png --out sce_sys

.PHONY: test-elevation
test-elevation:
	@bash tools/setup-native-dependencies.sh >/dev/null
	@mkdir -p build/tests
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -idirafter .deps/native/ps5-payload-sdk/target/include \
		tests/test_elevation.cpp $(HOST_TEST_LDFLAGS) -o build/tests/test_elevation
	@build/tests/test_elevation
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc -idirafter .deps/native/ps5-payload-sdk/target/include \
		tests/test_app_elevation.cpp $(HOST_TEST_LDFLAGS) -o build/tests/test_app_elevation
	@build/tests/test_app_elevation
	@printf '%s\n' 'Resident/one-shot Lapy client, exchange, and proof checks passed.'

test-update-check:
	@mkdir -p build/tests
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -g -fsanitize=address,undefined -fno-sanitize-recover=all \
		tests/test_update_check.cpp $(HOST_TEST_LDFLAGS) -o build/tests/test_update_check
	@build/tests/test_update_check
	@printf '%s\n' 'Update-check version, parsing and decision checks passed.'
test-features:
	@mkdir -p build/tests
	@$(HOST_CC) -Iexternal/ps5-forwarder-format/include -c external/ps5-forwarder-format/src/psfwd.c \
		-o build/tests/psfwd.o
	@for payload in 0 1; do \
		$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc -Iexternal/ps5-forwarder-format/include \
			-DFWD_FEATURE_PAYLOAD_TARGET=$$payload -DEXPECT_PAYLOAD=$$payload \
			tests/test_features.cpp src/fwd/forwarder.cpp build/tests/psfwd.o $(HOST_TEST_LDFLAGS) \
			-o build/tests/test_features_$$payload && build/tests/test_features_$$payload || exit 1; \
	done

test-x360-library:
	@mkdir -p build/tests
	@$(HOST_CC) -Iexternal/ps5-forwarder-format/include -c external/ps5-forwarder-format/src/psfwd.c \
		-o build/tests/psfwd.o
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc -Iexternal/ps5-forwarder-format/include -g \
		-fsanitize=address,undefined -fno-sanitize-recover=all tests/test_x360_library.cpp \
		src/fwd/x360_library.cpp src/fwd/forwarder.cpp src/fwd/store.cpp src/core/json.cpp \
		build/tests/psfwd.o $(HOST_TEST_LDFLAGS) -o build/tests/test_x360_library
	@build/tests/test_x360_library

test-psx-library:
	@mkdir -p build/tests
	@$(HOST_CC) -Iexternal/ps5-forwarder-format/include -c external/ps5-forwarder-format/src/psfwd.c \
		-o build/tests/psfwd.o
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc -Iexternal/ps5-forwarder-format/include -g \
		-fsanitize=address,undefined -fno-sanitize-recover=all tests/test_psx_library.cpp \
		src/fwd/psx_library.cpp src/fwd/x360_library.cpp src/fwd/library_game.cpp src/fwd/eden_library.cpp \
		src/fwd/forwarder.cpp src/fwd/store.cpp src/core/json.cpp build/tests/psfwd.o \
		$(HOST_TEST_LDFLAGS) -o build/tests/test_psx_library
	@build/tests/test_psx_library

.PHONY: test-eden-library
test-eden-library:
	@mkdir -p build/tests
	@$(HOST_CC) -Iexternal/ps5-forwarder-format/include -c external/ps5-forwarder-format/src/psfwd.c \
		-o build/tests/eden-psfwd.o
	@# stb's SIMD sRGB lookup biases a pointer before its table; use ASan for that unit.
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc -g -fsanitize=address -c src/fwd/image.cpp \
		-o build/tests/eden-image.o
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc -Iexternal/ps5-forwarder-format/include -g \
		-fsanitize=address,undefined -fno-sanitize-recover=all tests/test_eden_library.cpp \
		src/fwd/eden_library.cpp src/fwd/library_game.cpp src/fwd/psx_library.cpp src/fwd/x360_library.cpp \
		src/fwd/forwarder.cpp src/fwd/store.cpp src/core/json.cpp build/tests/eden-psfwd.o build/tests/eden-image.o \
		$(HOST_TEST_LDFLAGS) -o build/tests/test_eden_library
	@build/tests/test_eden_library

test-youtube:
	@mkdir -p build/tests
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc -g -fsanitize=address,undefined -fno-sanitize-recover=all \
		tests/test_youtube.cpp src/net/youtube.cpp src/core/json.cpp -pthread $(HOST_TEST_LDFLAGS) \
		-o build/tests/test_youtube
	@build/tests/test_youtube

# at9.cpp links the vendored LibAtrac9 decoder; its C sources are built
# without the strict test flags or UBSan (third-party code: it shifts by a
# word's width, which x86 gives the result it wants for).
.PHONY: test-libatrac9
test-libatrac9:
	@mkdir -p build/tests/libatrac9
	@for src in src/third_party/libatrac9/*.c; do \
		$(HOST_CC) -std=c11 -O2 -g -fsanitize=address -c $$src \
			-o build/tests/libatrac9/$$(basename $$src .c).o || exit 1; \
	done

test-at9-trim: test-libatrac9
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc -g -fsanitize=address,undefined -fno-sanitize-recover=all \
		tests/test_at9_trim.cpp src/audio/at9.cpp build/tests/libatrac9/*.o $(HOST_TEST_LDFLAGS) \
		-o build/tests/test_at9_trim
	@build/tests/test_at9_trim

test-at9-encode: test-libatrac9
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc -g -fsanitize=address,undefined -fno-sanitize-recover=all \
		tests/test_at9_encode.cpp src/audio/at9_encode.cpp src/audio/loudness.cpp src/audio/at9.cpp \
		build/tests/libatrac9/*.o -pthread $(HOST_TEST_LDFLAGS) -o build/tests/test_at9_encode
	@build/tests/test_at9_encode

# The AAC decoder test needs FAAD2 on the host: pkg-config faad2, or
# FAAD2_DIR=<a faad2 source tree built with cmake into build/>. Without
# either it is skipped (the app itself links PacBrew's faad2).
FAAD2_DIR ?=
test-mp4-aac:
	@mkdir -p build/tests
	@if [ -n "$(FAAD2_DIR)" ]; then \
		flags="-I$(FAAD2_DIR)/include"; libs="$(FAAD2_DIR)/build/libfaad.a -lm"; \
	elif pkg-config --exists faad2 2>/dev/null; then \
		flags="$$(pkg-config --cflags faad2)"; libs="$$(pkg-config --libs faad2)"; \
	else \
		echo "test_mp4_aac: skipped (no FAAD2 on the host; set FAAD2_DIR)"; exit 0; \
	fi; \
	$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc $$flags -g -fsanitize=address,undefined \
		-fno-sanitize-recover=all tests/test_mp4_aac.cpp src/audio/mp4_aac.cpp $$libs \
		$(HOST_TEST_LDFLAGS) -o build/tests/test_mp4_aac && build/tests/test_mp4_aac

# The whole conversion, from each format the file picker offers; it needs
# FAAD2 as above. The vendored decoders are built like LibAtrac9. A damaged
# file can ask for more memory than there is, which must fail as malloc does.
test-at9-convert: test-libatrac9
	@mkdir -p build/tests/decoders
	@for src in minimp3/mp3 dr_libs/flac stb/vorbis; do \
		$(HOST_CC) -std=c11 -O2 -w -g -fsanitize=address -c src/third_party/$$src.c \
			-o build/tests/decoders/$$(basename $$src).o || exit 1; \
	done
	@if [ -n "$(FAAD2_DIR)" ]; then \
		flags="-I$(FAAD2_DIR)/include"; libs="$(FAAD2_DIR)/build/libfaad.a -lm"; \
	elif pkg-config --exists faad2 2>/dev/null; then \
		flags="$$(pkg-config --cflags faad2)"; libs="$$(pkg-config --libs faad2)"; \
	else \
		echo "test_at9_convert: skipped (no FAAD2 on the host; set FAAD2_DIR)"; exit 0; \
	fi; \
	$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc $$flags -g -fsanitize=address,undefined \
		-fno-sanitize-recover=all tests/test_at9_convert.cpp src/net/at9_convert.cpp \
		src/audio/music_file.cpp src/audio/loudness.cpp src/audio/at9_encode.cpp src/audio/at9.cpp \
		src/audio/mp4_aac.cpp build/tests/libatrac9/*.o build/tests/decoders/*.o $$libs -pthread \
		$(HOST_TEST_LDFLAGS) -o build/tests/test_at9_convert && \
	ASAN_OPTIONS=allocator_may_return_null=1 build/tests/test_at9_convert

test-rom-name:
	@mkdir -p build/tests
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc -g -fsanitize=address,undefined -fno-sanitize-recover=all \
		tests/test_rom_name.cpp $(HOST_TEST_LDFLAGS) -o build/tests/test_rom_name
	@build/tests/test_rom_name

test-settings:
	@mkdir -p build/tests
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -Isrc -g -fsanitize=address,undefined -fno-sanitize-recover=all \
		tests/test_settings.cpp src/app/settings.cpp src/core/save_file.cpp \
		src/platform/app_paths.cpp $(HOST_TEST_LDFLAGS) -o build/tests/test_settings
	@build/tests/test_settings

test-self-update:
	@mkdir -p build/tests/self-update
	@for name in miniz miniz_tinfl miniz_tdef miniz_zip; do \
		$(HOST_CC) -std=c11 -O2 -w -g -fsanitize=address,undefined \
			-c third_party/miniz/$$name.c -o build/tests/self-update/$$name.o || exit 1; \
	done
	@$(HOST_CXX) $(HOST_TEST_CXXFLAGS) -g -fsanitize=address,undefined -fno-sanitize-recover=all \
		-Ithird_party -Iexamples/self-update -Iexamples/update-check \
		tests/test_self_update.cpp examples/self-update-helper/updater.cpp \
		examples/self-update-helper/archive.cpp examples/self-update-helper/files.cpp \
		build/tests/self-update/*.o -pthread $(HOST_TEST_LDFLAGS) -o build/tests/test_self_update
	@build/tests/test_self_update
	@printf '%s\n' 'Self-update check, download, staging, apply and refusal checks passed.'

test-deps:
	@printf '%s\n' '==> [test-deps] Fetching the pinned host-only GoogleTest source'
	@bash tools/setup-test-dependencies.sh >/dev/null

# The app's unit tests are the forwarder format's (the template demo they
# replaced is gone): its library and the launcher protocol, on the host.
test-unit:
	@printf '%s\n' '==> [test-unit] Running the forwarder format library and launcher tests'
	@$(MAKE) --no-print-directory -C external/ps5-forwarder-format test

test-integration:
	@printf '%s\n' '==> [test-integration] Running host tooling integration tests'
	@python3 -m unittest discover -s tests -p 'test_*.py' -v

deps: test-deps
	@printf '%s\n' '==> [deps] Fetching declared native dependencies'
	@bash tools/setup-native-dependencies.sh
	@bash tools/setup-pacbrew-dependencies.sh --environment

pacbrew:
	@printf '%s\n' '==> [pacbrew] Fetching the pinned prebuilt ports sysroot'
	@bash tools/setup-pacbrew-dependencies.sh --all

pacbrew-list:
	@printf '%s\n' '==> [pacbrew] Listing available pkg-config modules'
	@bash tools/setup-pacbrew-dependencies.sh --list

assets-check:
	@printf '%s\n' '==> [assets] Validating icon, backgrounds, and selection audio'
	@bash tools/validate-assets.sh

libc:
	@printf '%s\n' '==> [libc] Rebuilding and verifying the clean-room runtime'
	@bash tools/rebuild-libc.sh

$(RUNTIME): $(RUNTIME_INPUTS)
	@printf '%s\n' '==> [libc] Generating the missing or outdated runtime'
	@bash tools/rebuild-libc.sh

app: $(RUNTIME) opengl $(LAUNCHER_ELF) $(FORWARDER_EBOOT)
	@printf '%s\n' '==> [app] Compiling, linking, signing, and assembling the app folder'
	@bash tools/build.sh Folder

ffpkg: $(RUNTIME) opengl
	@printf '%s\n' '==> [ffpkg] Building the app folder and UFS2 image'
	@bash tools/build.sh Ffpkg

ffpfsc: $(RUNTIME) opengl
	@printf '%s\n' '==> [ffpfsc] Building the app folder and compressed image'
	@bash tools/build.sh Ffpfsc

packages: $(RUNTIME) opengl
	@printf '%s\n' '==> [packages] Building the app folder and both package formats'
	@bash tools/build.sh All

# The example titles are separate apps: they get none of this app's build
# settings (its OpenGL link group, runtime wrappers and include paths).
EXAMPLE_ENV := APP_DEFINITIONS= APP_INCLUDE_PATHS= APP_STATIC_ARCHIVES= APP_IMPORT_STUBS= \
	APP_WRAP_SYMBOLS= APP_RUNTIME_MODULES= APP_ROOT_FILES= PACBREW_PACKAGES= APP_LAPY_HELPER=0

sandbox-elevation-example: $(RUNTIME)
	@printf '%s\n' '==> [sandbox-elevation] Building the embedded upstream-Lapy proof folder and ZIP'
	@$(EXAMPLE_ENV) APP_SOURCE_DIR=examples/sandbox-elevation/src \
		APP_PARAM=examples/sandbox-elevation/sce_sys/param.json \
		APP_SCE_SYS=sce_sys APP_ASSETS= APP_LAPY_HELPER=1 \
		bash tools/build.sh Folder

sandbox-elevation-ffpfsc: $(RUNTIME)
	@printf '%s\n' '==> [sandbox-elevation] Building the embedded upstream-Lapy proof image'
	@$(EXAMPLE_ENV) APP_SOURCE_DIR=examples/sandbox-elevation/src \
		APP_PARAM=examples/sandbox-elevation/sce_sys/param.json \
		APP_SCE_SYS=sce_sys APP_ASSETS= APP_LAPY_HELPER=1 \
		bash tools/build.sh Ffpfsc

update-check-example: $(RUNTIME)
	@printf '%s\n' '==> [update-check] Building the catalog update-check example title'
	@$(EXAMPLE_ENV) APP_SOURCE_DIR=examples/update-check \
		APP_PARAM=examples/update-check/sce_sys/param.json \
		APP_SCE_SYS=sce_sys APP_ASSETS=examples/update-check/assets \
		PACBREW_PACKAGES="libcurl $(PACBREW_PACKAGES)" \
		APP_WRAP_SYMBOLS="fcntl" \
		bash tools/build.sh Folder

SELF_UPDATE_HELPER := build/self-update/self-updater.elf

self-update-helper:
	@printf '%s\n' '==> [self-update] Building the helper for the payload loader'
	@bash tools/setup-native-dependencies.sh >/dev/null
	@$(MAKE) --no-print-directory -s -C examples/self-update-helper \
		PS5_PAYLOAD_SDK="$(CURDIR)/.deps/native/ps5-payload-sdk" \
		OUTPUT="$(CURDIR)/$(SELF_UPDATE_HELPER)"
	@python3 tools/validate-loader-elf.py "$(SELF_UPDATE_HELPER)"

self-update-example: $(RUNTIME) self-update-helper
	@printf '%s\n' '==> [self-update] Building the self-update example title'
	@$(EXAMPLE_ENV) APP_SOURCE_DIR=examples/self-update \
		APP_PARAM=examples/self-update/sce_sys/param.json \
		APP_SCE_SYS=sce_sys APP_ASSETS=examples/self-update/assets \
		APP_INCLUDE_PATHS="examples/update-check" \
		PACBREW_PACKAGES="libcurl $(PACBREW_PACKAGES)" \
		APP_WRAP_SYMBOLS="fcntl" \
		APP_ROOT_FILES="$(SELF_UPDATE_HELPER)" \
		bash tools/build.sh Folder

deploy:
	@printf '%s\n' '==> [deploy] Building and publishing the selected app output over FTP'
	@bash tools/deploy.sh

undeploy:
	@printf '%s\n' '==> [undeploy] Removing staged development files for this title over FTP'
	@bash tools/deploy.sh undeploy

format:
	@printf '%s\n' '==> [format] Formatting C and C++ sources'
	@bash tools/run_clang_format.sh

format-check:
	@printf '%s\n' '==> [format] Checking C and C++ formatting'
	@bash tools/run_clang_format.sh --check

tidy:
	@printf '%s\n' '==> [tidy] Running Clang static analysis'
	@bash tools/run_clang_tidy.sh

lint:
	@printf '%s\n' '==> [lint] Running source, metadata, and shell checks'
	@bash tools/lint.sh

check: lint test app

clean:
	@printf '%s\n' '==> [clean] Removing generated build outputs'
	@rm -rf -- build dist
	@rm -f -- $(RUNTIME)

distclean: clean
	@printf '%s\n' '==> [distclean] Removing downloaded dependency caches'
	@rm -rf -- .deps

help:
	@printf '%s\n' \
	  'make                 Generate libc.prx and build the Hello World folder' \
	  'make init TITLE_ID=PPSA12345 APP_NAME="My App"  Configure app identity' \
	  'make doctor          Check required and optional Linux/WSL tools' \
	  'make test            Run all host unit and integration tests' \
	  'make test-deps       Fetch verified host-only GoogleTest source' \
	  'make test-unit       Run host-native GoogleTest application tests' \
	  'make test-integration  Run host tooling integration tests' \
	  'make deps            Fetch native dependencies into .deps/' \
	  'make pacbrew         Fetch the pinned PacBrew ports sysroot' \
	  'make pacbrew-list    List PacBrew pkg-config module names' \
	  'make assets-check    Validate the current presentation assets' \
	  'make libc            Force a deterministic runtime/libc.prx rebuild' \
	  'make format          Apply the shared Clang formatting policy' \
	  'make format-check    Check formatting without modifying files' \
	  'make tidy            Run the shared Clang static-analysis policy' \
	  'make lint            Run format, tidy, metadata, and shell checks' \
	  'make check           Run lint and build the skeleton app' \
	  'make ffpkg           Build the folder and UFS2 .ffpkg image' \
	  'make ffpfsc          Switched off for now; ENABLE_FFPFSC=1 builds the .ffpfsc image' \
	  'make packages        Build folder and .ffpkg (and .ffpfsc with ENABLE_FFPFSC=1)' \
	  'make sandbox-elevation-example  Build the official-Lapy client proof folder and ZIP' \
	  'make update-check-example  Build the catalog update-check example title' \
	  'make test-update-check     Run the update-check host tests' \
	  'make self-update-example   Build the self-update example title and its helper' \
	  'make test-self-update      Run the self-update host tests' \
	  'make deploy PS5_HOST=<address>  Build and FTP-deploy the app folder' \
	  'make undeploy PS5_HOST=<address>  Remove this title from /data/homebrew' \
	  'Build variables:     APP_DEFINITIONS, APP_INCLUDE_PATHS, APP_STATIC_ARCHIVES, APP_RUNTIME_MODULES, APP_WRAP_SYMBOLS, APP_LAPY_HELPER' \
	  'PacBrew variables:   PACBREW_PACKAGES, PACBREW_INCLUDE_PATHS, PACBREW_STATIC_ARCHIVES' \
	  'Deploy variables:    FTP_PORT=2121, DEPLOY_FORMAT=folder|ffpfsc|ffpkg, DEPLOY_DRY_RUN=0|1' \
	  'Local defaults:      Copy .env.example to the ignored .env file' \
	  'Build speed:         BUILD_JOBS defaults to all CPUs; USE_CCACHE=0 disables ccache' \
	  'make clean           Remove build/, dist/, and generated libc.prx' \
	  'make distclean       Also remove the ignored .deps/ cache'
