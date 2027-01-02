SHELL := /bin/sh

CONAN_VERSION ?= 2.36.0
NPM ?= npm
CONTAINER ?= docker
CONTAINER_ARGS ?=
JOBS ?= $(shell getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
SWITCH_IMAGE ?= devkitpro/devkita64:20260219
NODE_IMAGE ?= node:24-alpine
DEVKITPRO ?= /opt/devkitpro
DEVKITA64 ?= $(DEVKITPRO)/devkitA64
export DEVKITPRO DEVKITA64
export PATH := $(DEVKITA64)/bin:$(DEVKITPRO)/tools/bin:$(DEVKITPRO)/portlibs/switch/bin:$(PATH)

ROOT := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
CACHE_DIR := $(ROOT)/.cache
# The standalone Conan binary is platform-specific: the bootstrap downloads a
# Windows .exe or a macOS/Linux tgz depending on the host, so the path carries
# an .exe suffix on Windows only.
ifeq ($(OS),Windows_NT)
CONAN_EXE_EXT := .exe
endif
CONAN_BIN := $(CACHE_DIR)/conan-$(CONAN_VERSION)/bin/conan$(CONAN_EXE_EXT)
PYTHON ?= $(shell command -v python3 2>/dev/null || command -v python 2>/dev/null || echo python3)
CONAN_HOME := $(CACHE_DIR)/conan-home
CONAN_PROFILE := $(ROOT)/conan/profile
CONAN_HOST_DEPS := $(CACHE_DIR)/conan-host-deps
CONAN_DEVICE_DEPS := $(CACHE_DIR)/conan-device-deps
CONAN_HOST_STAMP := $(CONAN_HOST_DEPS)/.installed
CONAN_DEVICE_STAMP := $(CONAN_DEVICE_DEPS)/.installed
CONAN_INCLUDE := $(CONAN_DEVICE_DEPS)/direct_deploy/nlohmann_json/include
QUICKJS_BUNDLE := build/romfs/quickjs/bundle.js
QUICKJS_SOURCES := $(wildcard quickjs/*.ts) quickjs/build.mjs
ROMFS_SOURCES := $(shell find romfs -type f -o -type d)

# Linux keeps the pinned profile for reproducible CI; other hosts auto-detect
# their native toolchain (the lockfile still pins dependency versions).
HOST_UNAME := $(shell uname -s 2>/dev/null)
ifeq ($(HOST_UNAME),Linux)
CONAN_HOST_PROFILE_FLAGS := -pr:b $(CONAN_PROFILE) -pr:h $(CONAN_PROFILE)
else
CONAN_HOST_PROFILE := $(CONAN_HOME)/profiles/default
$(CONAN_HOST_PROFILE): $(CONAN_BIN)
	CONAN_HOME=$(CONAN_HOME) $(CONAN_BIN) profile detect --force
CONAN_HOST_PROFILE_FLAGS := -pr:b $(CONAN_HOST_PROFILE) -pr:h $(CONAN_HOST_PROFILE)
endif

.DEFAULT_GOAL := all
.SUFFIXES:

$(CONAN_BIN): $(ROOT)/tools/fetch_conan.py
	$(PYTHON) $(ROOT)/tools/fetch_conan.py $(CONAN_VERSION) $(CACHE_DIR) && touch $(CONAN_BIN)

$(CONAN_HOST_STAMP): $(CONAN_BIN) $(ROOT)/conanfile.txt \
                    $(ROOT)/conan/host.lock $(CONAN_PROFILE)
	mkdir -p $(CONAN_HOST_DEPS)
	CONAN_HOME=$(CONAN_HOME) $(CONAN_BIN) install $(ROOT)/conanfile.txt \
		$(CONAN_HOST_PROFILE_FLAGS) \
		--lockfile=$(ROOT)/conan/host.lock -of $(CONAN_HOST_DEPS)/generators \
		--deployer=direct_deploy --deployer-folder=$(CONAN_HOST_DEPS) --build=missing
	touch $@

$(CONAN_DEVICE_STAMP): $(CONAN_BIN) $(ROOT)/conanfile-device.txt \
                      $(ROOT)/conan/device.lock $(CONAN_PROFILE)
	mkdir -p $(CONAN_DEVICE_DEPS)
	CONAN_HOME=$(CONAN_HOME) $(CONAN_BIN) install $(ROOT)/conanfile-device.txt \
		-pr:b $(CONAN_PROFILE) -pr:h $(CONAN_PROFILE) \
		--lockfile=$(ROOT)/conan/device.lock -of $(CONAN_DEVICE_DEPS)/generators \
		--deployer=direct_deploy --deployer-folder=$(CONAN_DEVICE_DEPS) --build=missing
	touch $@

$(QUICKJS_BUNDLE): $(QUICKJS_SOURCES) $(ROMFS_SOURCES) package.json package-lock.json
	test -f node_modules/.package-lock.json || $(NPM) ci
	$(NPM) run build:quickjs

.PHONY: quickjs-bundle license-check conan-deps
quickjs-bundle: $(QUICKJS_BUNDLE)

license-check:
	@cmp -s LICENSE romfs/licenses/GPL-3.0.txt
	@grep -q '^SIL OPEN FONT LICENSE Version 1.1' romfs/licenses/OFL-1.1.txt
	@grep -q 'The Roboto Project Authors' romfs/licenses/OFL-1.1.txt
	@grep -q 'The Roboto Mono Project Authors' romfs/licenses/OFL-1.1.txt
	@test ! -e romfs/fonts/JetBrainsMono-Regular.ttf
	@test ! -e romfs/licenses/OFL-1.1-JetBrainsMono.txt
	@grep -q 'Copyright (c) 2023 Gioele Casazza' romfs/licenses/Gioele-Casazza-CC-BY-4.0.txt
	@grep -q 'creativecommons.org/licenses/by/4.0/' romfs/licenses/Gioele-Casazza-CC-BY-4.0.txt
	python3 tools/import_controller_icons.py --check
	test ! -e romfs/licenses/Apache-2.0.txt

conan-deps: $(CONAN_HOST_STAMP) $(CONAN_DEVICE_STAMP)

ifneq ($(filter host-test clean-host-test conan-deps quickjs-bundle license-check switch-container switch-host-test clean-switch,$(MAKECMDGOALS)),)
HOST_CXX ?= c++
HOST_CXXFLAGS ?= -std=c++20 -Wall -Wextra -Werror
HOST_TEST_DIR := build/host
HOST_TEST_NAMES := rop-parity rop-reports debugger-session debugger-socket debugger-wire \
                   execution-log exploit-inputs exploit-host ldn-state screen-flow \
                   exploit-gate pack-plan exploit-chain firmware-signer owned-resources nim-clients ui-cache \
                   stage-progress ui-controller stage-operations workflow log-store nsp-catalog \
                   update-content read-ahead

HOST_SOURCES_rop-parity := tests/rop_parity.cpp source/rop_stack.cpp source/rop_udp.cpp source/rop_image.cpp
HOST_SOURCES_rop-reports := tests/rop_reports.cpp source/rop_reports.cpp source/rop_collector.cpp
HOST_SOURCES_debugger-session := tests/debugger_session.cpp source/debugger_session.cpp
HOST_SOURCES_debugger-socket := tests/debugger_socket.cpp source/debugger_socket.cpp source/debugger_session.cpp
HOST_SOURCES_debugger-wire := tests/debugger_wire.cpp source/debugger_session.cpp \
    source/exploit_entry.cpp source/exploit_chain.cpp source/exploit_leak.cpp \
    source/exploit_arm.cpp source/exploit_staging.cpp source/exploit_payload.cpp \
    source/rop_image.cpp source/rop_stack.cpp source/rop_udp.cpp
HOST_SOURCES_execution-log := tests/execution_log.cpp source/execution_log.cpp
HOST_SOURCES_exploit-inputs := tests/exploit_inputs.cpp source/exploit_inputs.cpp
HOST_SOURCES_nsp-catalog := tests/nsp_catalog.cpp source/nsp_catalog.cpp
HOST_SOURCES_update-content := tests/update_content.cpp source/content_stream.cpp \
    source/ncz_format.cpp source/nsp_catalog.cpp
HOST_SOURCES_read-ahead := tests/read_ahead.cpp
HOST_SOURCES_exploit-host := tests/exploit_host.cpp source/exploit_host.cpp
HOST_SOURCES_ldn-state := tests/ldn_state.cpp
HOST_SOURCES_stage-progress := tests/stage_progress.cpp
HOST_SOURCES_ui-controller := tests/ui_controller.cpp source/ui_controller.cpp \
    source/stage_presentation.cpp source/stage_operations.cpp
HOST_SOURCES_stage-operations := tests/stage_operations.cpp source/stage_operations.cpp
HOST_SOURCES_log-store := tests/log_store.cpp source/log_store.cpp source/execution_log.cpp
HOST_LIBS_log-store := -pthread
HOST_SOURCES_workflow := tests/workflow.cpp source/workflow.cpp source/ui_controller.cpp \
    source/stage_presentation.cpp source/stage_operations.cpp source/screen_controller.cpp \
    source/screen_home.cpp source/screen_zip.cpp source/screen_target.cpp source/screen_share.cpp \
    source/screen_exploit.cpp source/screen_done.cpp source/exploit_host.cpp
HOST_SOURCES_screen-flow := tests/screen_flow.cpp
HOST_SOURCES_exploit-gate := tests/exploit_gate.cpp source/exploit_gate.cpp
HOST_SOURCES_pack-plan := tests/pack_plan.cpp source/pack_plan.cpp
HOST_SOURCES_firmware-signer := tests/firmware_signer.cpp
HOST_SOURCES_owned-resources := tests/owned_resources.cpp
HOST_SOURCES_nim-clients := tests/nim_clients.cpp
HOST_SOURCES_ui-cache := tests/ui_cache.cpp source/ui.cpp source/activity_view.cpp \
    source/log_view.cpp
HOST_SOURCES_exploit-chain := tests/exploit_chain.cpp source/exploit_chain.cpp \
    source/debugger_session.cpp source/exploit_payload.cpp source/exploit_staging.cpp \
    source/exploit_leak.cpp source/exploit_arm.cpp source/rop_stack.cpp source/rop_udp.cpp \
    source/rop_image.cpp

HOST_LIBS_rop-reports := -pthread
HOST_LIBS_debugger-socket := -pthread
HOST_LIBS_execution-log := -pthread
HOST_PKG_CONFIG = PKG_CONFIG_PATH=$(CONAN_HOST_DEPS)/generators pkg-config
HOST_CPPFLAGS = $(shell $(HOST_PKG_CONFIG) --cflags nlohmann_json gtest_main)
HOST_CPPFLAGS_pack-plan = $(shell $(HOST_PKG_CONFIG) --cflags minizip)
HOST_CPPFLAGS_rop-parity = $(shell $(HOST_PKG_CONFIG) --cflags openssl)
HOST_CPPFLAGS_exploit-chain = $(shell $(HOST_PKG_CONFIG) --cflags openssl)
HOST_CPPFLAGS_firmware-signer = $(shell $(HOST_PKG_CONFIG) --cflags openssl)
HOST_CPPFLAGS_update-content = $(shell $(HOST_PKG_CONFIG) --cflags openssl libzstd)
HOST_CPPFLAGS_ui-cache = $(shell $(HOST_PKG_CONFIG) --cflags sdl2 SDL2_ttf SDL2_image)
HOST_CPPFLAGS_workflow = $(shell $(HOST_PKG_CONFIG) --cflags sdl2 SDL2_ttf SDL2_image minizip)
HOST_LIBS_pack-plan = $(shell $(HOST_PKG_CONFIG) --libs minizip) -pthread
HOST_LIBS_rop-parity = $(shell $(HOST_PKG_CONFIG) --libs openssl)
HOST_LIBS_exploit-chain = $(shell $(HOST_PKG_CONFIG) --libs openssl)
HOST_LIBS_firmware-signer = $(shell $(HOST_PKG_CONFIG) --libs openssl)
HOST_LIBS_update-content = $(shell $(HOST_PKG_CONFIG) --libs openssl libzstd)
HOST_LIBS_nim-clients := -pthread
HOST_LIBS_ui-cache = $(shell $(HOST_PKG_CONFIG) --libs SDL2_ttf SDL2_image)
HOST_LIBS_TEST = $(shell $(HOST_PKG_CONFIG) --libs gtest_main)

HOST_HEADERS := $(wildcard source/*.hpp)

define host_test_rule
$(HOST_TEST_DIR)/$(1): $$(HOST_SOURCES_$(1)) $$(HOST_HEADERS) $(CONAN_HOST_STAMP)
	@mkdir -p $(HOST_TEST_DIR)
	$$(HOST_CXX) $$(HOST_CXXFLAGS) -Isource $$(HOST_CPPFLAGS) $$(HOST_CPPFLAGS_$(1)) $$(HOST_SOURCES_$(1)) \
	    $$(HOST_LDFLAGS) $$(HOST_LIBS_$(1)) $$(HOST_LIBS_TEST) -o $$@
endef
$(foreach name,$(HOST_TEST_NAMES),$(eval $(call host_test_rule,$(name))))

.PHONY: host-test clean-host-test
host-test: $(addprefix $(HOST_TEST_DIR)/,$(HOST_TEST_NAMES)) | $(QUICKJS_BUNDLE) license-check
	@! grep -nE '(^|[^[:alnum:]_])m_[[:alnum:]_]+' source/*.cpp source/*.hpp tests/*.cpp
	@mkdir -p $(HOST_TEST_DIR)/reports
	@set -e; for binary in $^; do \
		./"$$binary" --gtest_brief=1 --gtest_output=xml:$(HOST_TEST_DIR)/reports/; done
	@if [ -n "$(HOST_TEST_PACK)" ]; then \
		HOST_TEST_PACK="$(HOST_TEST_PACK)" ./$(HOST_TEST_DIR)/pack-plan \
			--gtest_brief=1 \
			--gtest_output=xml:$(HOST_TEST_DIR)/reports/pack-plan-override.xml; fi

clean-host-test:
	rm -rf $(HOST_TEST_DIR)

.PHONY: switch-container switch-host-test clean-switch
switch-container: license-check
	$(CONTAINER) run --rm $(CONTAINER_ARGS) \
		-e HOME=/tmp -v "$(CURDIR):/work" -v /work/node_modules \
		-w /work $(NODE_IMAGE) \
		sh -c 'npm ci && npm run build:quickjs'
	$(CONTAINER) run --rm $(CONTAINER_ARGS) \
		-v "$(CURDIR):/work" -w /work $(SWITCH_IMAGE) \
		sh -c 'export DEVKITPRO=/opt/devkitpro DEVKITA64=/opt/devkitpro/devkitA64; \
		export PATH="$$DEVKITA64/bin:$$DEVKITPRO/tools/bin:$$DEVKITPRO/portlibs/switch/bin:$$PATH"; \
		make -j$(JOBS)'

switch-host-test:
	$(CONTAINER) run --rm $(CONTAINER_ARGS) \
		-e HOME=/tmp -v "$(CURDIR):/work" -v /work/node_modules \
		-w /work $(NODE_IMAGE) \
		sh -c 'npm ci && npm run build:quickjs'
	$(CONTAINER) run --rm $(CONTAINER_ARGS) -v "$(CURDIR):/work" -w /work $(SWITCH_IMAGE) \
		make -j$(JOBS) host-test

clean-switch:
	rm -rf build

else

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

TARGET      := quickrop
BUILD       := build
SOURCES     := source
DATA        := data
INCLUDES    := include
ROMFS       := build/romfs

APP_TITLE   := QuickROP
APP_AUTHOR  := Luminger
APP_VERSION := 1.0.0
BUILD_REV   := $(shell git -C $(TOPDIR) rev-parse --short HEAD 2>/dev/null || echo unknown)
ifneq ($(shell git -C $(TOPDIR) status --porcelain --untracked-files=normal 2>/dev/null),)
BUILD_REV   := $(BUILD_REV)-dirty
endif

ARCH    := -mcpu=cortex-a57+crypto+crc -mtp=soft -fPIE

CFLAGS  := -g3 -fno-omit-frame-pointer -Wall -Wextra -O2 -std=c++20 \
           -ffunction-sections $(ARCH) $(DEFINES)
CFLAGS  += -D__SWITCH__ -I$(CONAN_INCLUDE) $(INCLUDE) `sdl2-config --cflags`

CXXFLAGS := $(CFLAGS) -fno-rtti -fno-exceptions -DQUICKROP_BUILD_REV=\"$(BUILD_REV)\" -DQUICKROP_VERSION=\"$(APP_VERSION)\"

ASFLAGS := -g $(ARCH)
LDFLAGS := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

LIBS := -lSDL2_image -lSDL2_ttf `sdl2-config --libs` -lfreetype -lharfbuzz -lpng16 -ljpeg -lwebp -lbz2 -lminizip -lzstd -lz -lnx

LIBDIRS := $(PORTLIBS) $(LIBNX)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT   := $(CURDIR)/$(BUILD)/$(TARGET)
export TOPDIR   := $(CURDIR)
export VPATH    := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) $(foreach dir,$(DATA),$(CURDIR)/$(dir))
export DEPSDIR  := $(CURDIR)/$(BUILD)

CFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES := $(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

ifeq ($(strip $(CPPFILES)),)
export LD := $(CC)
else
export LD := $(CXX)
endif

export OFILES_BIN := $(addsuffix .o,$(BINFILES))
export OFILES_SRC := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES     := $(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN := $(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE   := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                    $(foreach dir,$(LIBDIRS),-I$(dir)/include) -I$(CURDIR)/$(BUILD)
export LIBPATHS  := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

ifeq ($(strip $(ICON)),)
icons := $(wildcard *.jpg icon/*.jpg)
ifneq (,$(findstring $(TARGET).jpg,$(icons)))
export APP_ICON := $(TOPDIR)/$(TARGET).jpg
else ifneq (,$(filter icon/icon.jpg,$(icons)))
export APP_ICON := $(TOPDIR)/icon/icon.jpg
endif
else
export APP_ICON := $(TOPDIR)/$(ICON)
endif

ifeq ($(strip $(NO_ICON)),)
export NROFLAGS += --icon=$(APP_ICON)
endif
ifeq ($(strip $(NO_NACP)),)
export NROFLAGS += --nacp=$(CURDIR)/$(BUILD)/$(TARGET).nacp
endif
ifneq ($(strip $(APP_TITLEID)),)
export NACPFLAGS += --titleid=$(APP_TITLEID)
endif
ifneq ($(strip $(ROMFS)),)
export NROFLAGS += --romfsdir=$(CURDIR)/$(ROMFS)
endif

.PHONY: $(BUILD) clean all

.PHONY: switch
switch: all
all: $(BUILD)
$(BUILD): $(CONAN_DEVICE_STAMP) $(QUICKJS_BUNDLE) license-check
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD)

else
.PHONY: all force-config
DEPENDS := $(OFILES:.o=.d)
ROMFS_FILES := $(shell find $(TOPDIR)/$(ROMFS) -type f)
all: $(OUTPUT).nro
force-config:
.build-config: force-config
	@printf '%s\n' '$(CXXFLAGS)' '$(LDFLAGS)' '$(LIBS)' > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm -f $@.tmp
$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp $(ROMFS_FILES)
$(OUTPUT).elf: $(OFILES) .build-config
$(OFILES_SRC): $(HFILES_BIN) .build-config
%.bin.o %_bin.h: %.bin
	@echo $(notdir $<)
	@$(bin2o)
-include $(DEPENDS)
endif

endif
