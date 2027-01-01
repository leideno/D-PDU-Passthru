# Build the D-PDU-to-J2534 shim with MinGW-w64 (no Visual Studio required).
#
# Tech2Win and J2534 interfaces are 32-bit, so the default target is a 32-bit
# DPDUPassthru.dll. Install MinGW-w64 i686 (e.g. MSYS2 MINGW32) and run `make`.
# Override with `make ARCH=64` to build a 64-bit DLL for testing only.
#
# LLVM-MinGW (clang/lld/libc++) is also supported. The compiler is
# auto-selected from PATH (g++ first, else the arch-prefixed clang++);
# force LLVM-MinGW with `make USE_LLVM=1` (legacy alias: USE_LLVM_MINGW=1).
# No toolchain paths are
# hardcoded: drivers are found on PATH (i686 by default, x86_64 with
# ARCH=64). If your toolchain is not on PATH, pass full paths instead:
#   make CXX=<...>/i686-w64-mingw32-clang++ WINDRES=<...>/i686-w64-mingw32-windres
# Note: GNU windres must NOT be mixed with ld.lld (it emits x64 .res.o).
#
# Targets:
#   make            build build/DPDUPassthru.dll
#   make test       build and run the unit tests
#   make install    copy build/DPDUPassthru.dll into installer/
#   make clean      remove build artifacts

# Compiler selection (first match wins):
#   1. USE_LLVM=1                -> arch-prefixed LLVM clang++/windres from PATH
#                                   (USE_LLVM_MINGW=1 accepted as legacy alias)
#   2. CXX set by the user       -> respected as-is (command line or environment)
#   3. auto-select               -> g++ if on PATH, else arch-prefixed clang++
#                                   if on PATH (no hardcoded toolchain paths)
CXX ?= g++
ifeq ($(ARCH),64)
  WINDRES_PFX := x86_64-w64-mingw32
else
  WINDRES_PFX := i686-w64-mingw32
endif
# Arch-prefixed windres by default: plain `windres` may resolve to
# LLVM-MinGW's, which defaults to x86_64 objects and breaks 32-bit links
# when llvm-mingw/bin precedes the GCC bin directory in PATH. Prefixed
# windres defaults to the right arch for both GCC and LLVM toolchains.
WINDRES ?= $(shell command -v $(WINDRES_PFX)-windres 2>/dev/null || command -v windres)
ifeq ($(USE_LLVM),1)
  USE_LLVM_MINGW := 1
endif
ifeq ($(USE_LLVM_MINGW),1)
  CXX := $(WINDRES_PFX)-clang++.exe
  WINDRES := $(WINDRES_PFX)-windres.exe
else ifeq ($(origin CXX),default)
  ifeq ($(shell command -v g++ 2>/dev/null),)
    ifneq ($(shell command -v $(WINDRES_PFX)-clang++ 2>/dev/null),)
      CXX := $(WINDRES_PFX)-clang++.exe
      WINDRES := $(WINDRES_PFX)-windres.exe
    endif
  endif
endif
# GCC-only warning flags (clang warns on unknown -Wno-* options). Detect
# clang by version output (name checks miss LLVM-MinGW's g++ alias).
ifeq ($(shell $(CXX) --version 2>/dev/null | grep -ci clang),1)
  STRINGOP_FLAG := -Wno-unknown-warning-option
else
  STRINGOP_FLAG := -Wno-stringop-overflow
endif
BUILD_DIR ?= build
# CI overrides this with `git describe` output, so tag builds carry the exact tag.
BUILD_VERSION ?= 1.2.5.2

ifeq ($(ARCH),64)
  ARCH_FLAGS :=
else
  ARCH_FLAGS := -m32
endif

CXXFLAGS += -std=c++20 -O2 -Wall -Wextra \
	-Wno-unused-parameter $(ARCH_FLAGS) \
	-DWIN32 -D_WIN32_WINNT=0x0601 -DUNICODE -D_UNICODE \
	-D_CRT_SECURE_NO_WARNINGS -DDRIVER_EXPORTS \
	-I$(BUILD_DIR) -Idriver
LDFLAGS += $(ARCH_FLAGS) -static -static-libgcc -static-libstdc++
# STRIP=1 strips symbols/debug sections at link time (much smaller binaries;
# MinGW builds emit DWARF by default even without -g). Off by default so
# bench builds keep debug info.
ifeq ($(STRIP),1)
  LDFLAGS += -s
endif

DRIVER_CORE_SRCS := $(filter-out driver/dllmain.cpp,$(wildcard driver/*.cpp))
DLL_SRCS := $(DRIVER_CORE_SRCS) driver/dllmain.cpp driver/j2534/shim_loader.cpp
TEST_SRCS := $(wildcard driver/*.cpp driver/tests/*.cpp)

DLL_OBJS := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(DLL_SRCS))
TEST_OBJS := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(TEST_SRCS))

TARGET := $(BUILD_DIR)/DPDUPassthru.dll
TEST_TARGET := $(BUILD_DIR)/protocol_tests.exe
CONFIG_TARGET := $(BUILD_DIR)/DPDUConfig.exe
CONFIG_SRCS := driver/driver-config-tool/ConfigApp.cpp
CONFIG_RC := driver/driver-config-tool/ConfigApp.rc
VIRTUAL_TARGET := $(BUILD_DIR)/VirtualVehicle.exe
TOOLS_TARGET := $(BUILD_DIR)/Install-DPDUPassthru.exe
TOOLS_SRC := installer/Install-DPDUPassthru.cpp
TOOLS_RC := installer/Install-DPDUPassthru.rc
TOOLS_RES := $(BUILD_DIR)/Install-DPDUPassthru.res.o

GIT_BRANCH := $(shell git rev-parse --abbrev-ref HEAD 2>/dev/null | tr '/\\ ' '___')
ifeq ($(GIT_BRANCH),)
GIT_BRANCH := unknown
endif
RELEASE_ZIP := D-PDU_Passthru_$(GIT_BRANCH).zip
RELEASE_FILES := DPDUPassthru.dll DPDUConfig.exe Install-DPDUPassthru.exe VirtualVehicle.exe pdu_api_root.xml MDF_DPDU.xml DPDUPassthru.ini
WIN_TAR := $(shell cygpath -m /c/Windows/System32/tar.exe 2>/dev/null || echo tar.exe)
ZIP_PATH := $(shell cygpath -m $(RELEASE_ZIP) 2>/dev/null || echo $(RELEASE_ZIP))

.PHONY: all test stage install release_pkg package dist clean help

all: $(TARGET) $(CONFIG_TARGET) $(TOOLS_TARGET) $(VIRTUAL_TARGET)

help:
	@echo "Usage: make [target] [variables]"
	@echo ""
	@echo "Targets:"
	@echo "  all           Build DPDUPassthru.dll + DPDUConfig + Install-DPDUPassthru + VirtualVehicle (default)"
	@echo "  test          Build and run the unit tests (20 tests, mock J2534)"
	@echo "  stage         Copy binaries into installer/"
	@echo "  install       Stage, then launch the installer GUI (INSTALL_ARGS=install for direct elevated CLI)"
	@echo "  release_pkg   Build D-PDU_Passthru_<branch>.zip (aliases: package, dist)"
	@echo "  clean         Remove build artifacts"
	@echo "  help          Show this help"
	@echo ""
	@echo "Variables:"
	@echo "  ARCH=64           Build 64-bit (testing only; Tech2Win needs 32-bit)"
	@echo "  USE_LLVM=1        Use LLVM-MinGW clang/lld (prefixed drivers from PATH; alias USE_LLVM_MINGW=1)"
	@echo "  CXX=<compiler>    Override compiler driver (default: g++ if on PATH, else LLVM clang++ if on PATH)"
	@echo "  BUILD_VERSION=x   Override embedded version (default 1.2.5.2; CI stamps it from the git tag)"
	@echo "  BUILD_DIR=dir     Build output directory (default build)"
	@echo "  STRIP=1           Strip symbols/debug sections at link time (much smaller binaries)"

stage: $(TARGET) $(CONFIG_TARGET) $(TOOLS_TARGET) $(VIRTUAL_TARGET)
	cp $(TARGET) installer/DPDUPassthru.dll
	cp $(CONFIG_TARGET) installer/DPDUConfig.exe
	cp $(TOOLS_TARGET) installer/Install-DPDUPassthru.exe
	cp $(VIRTUAL_TARGET) installer/VirtualVehicle.exe

$(BUILD_DIR)/version.h:
	@mkdir -p $(BUILD_DIR)
	@echo '#define BUILD_VERSION "$(BUILD_VERSION)"' > $@

$(BUILD_DIR)/%.o: %.cpp $(BUILD_DIR)/version.h $(wildcard driver/*.h driver/j2534/*.h driver/tests/*.h)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# --kill-at removes the @N stdcall decoration on 32-bit MinGW exports.
$(TARGET): $(DLL_OBJS)
	$(CXX) -shared $(LDFLAGS) -Wl,--kill-at -Wl,--output-def,$(BUILD_DIR)/driver.def $(DLL_OBJS) -o $@ -lgdi32 -lcomdlg32

$(TEST_TARGET): $(TEST_OBJS)
	$(CXX) $(LDFLAGS) $(TEST_OBJS) -o $@ -lgdi32 -lcomdlg32

$(BUILD_DIR)/ConfigApp.res.o: $(CONFIG_RC)
	@mkdir -p $(dir $@)
	$(WINDRES) -I driver/driver-config-tool $< $@

# Config tool theming manifest (see VirtualVehicle.res.o below for the
# MinGW default-manifest suppression this relies on).
CONFIG_MANIFEST_RES := $(BUILD_DIR)/ConfigApp.manifest.res.o
$(CONFIG_MANIFEST_RES): driver/driver-config-tool/ConfigApp.manifest.rc driver/driver-config-tool/ConfigApp.manifest
	@mkdir -p $(dir $@)
	$(WINDRES) -I driver/driver-config-tool $< $@

$(CONFIG_TARGET): $(CONFIG_SRCS) $(BUILD_DIR)/ConfigApp.res.o $(CONFIG_MANIFEST_RES) $(BUILD_DIR)/no-default-manifest/default-manifest.o $(BUILD_DIR)/version.h
	$(CXX) $(CXXFLAGS) -mwindows -municode $(CONFIG_SRCS) $(BUILD_DIR)/ConfigApp.res.o $(CONFIG_MANIFEST_RES) -B$(BUILD_DIR)/no-default-manifest \
		$(LDFLAGS) -o $@ -lcomctl32 -lgdi32

$(TOOLS_RES): $(TOOLS_RC) installer/Install-DPDUPassthru.ico
	@mkdir -p $(dir $@)
	$(WINDRES) -I installer $< $@

# Installer theming manifest (see VirtualVehicle.res.o below for the
# MinGW default-manifest suppression this relies on).
TOOLS_MANIFEST_RES := $(BUILD_DIR)/Install-DPDUPassthru.manifest.res.o
$(TOOLS_MANIFEST_RES): installer/Install-DPDUPassthru.manifest.rc installer/Install-DPDUPassthru.manifest
	@mkdir -p $(dir $@)
	$(WINDRES) -I installer $< $@

$(TOOLS_TARGET): $(TOOLS_SRC) $(TOOLS_RES) $(TOOLS_MANIFEST_RES) $(BUILD_DIR)/no-default-manifest/default-manifest.o $(BUILD_DIR)/version.h
	$(CXX) $(CXXFLAGS) -mwindows -municode $(TOOLS_SRC) $(TOOLS_RES) $(TOOLS_MANIFEST_RES) -B$(BUILD_DIR)/no-default-manifest $(LDFLAGS) -o $@ -lole32 -lshell32 -luuid

# Virtual-vehicle ECU responder for bench testing with a second J2534 adapter.
# GUI app (-mwindows); with CLI arguments it attaches to the parent console
# and runs in the original headless mode. The .rc embeds the application
# manifest (Common Controls v6 theming + supportedOS/DPI awareness).
$(BUILD_DIR)/VirtualVehicle.res.o: tools/VirtualVehicle.rc tools/VirtualVehicle.manifest
	@mkdir -p $(dir $@)
	$(WINDRES) -I tools $< $@

# MinGW auto-links a default-manifest.o (no Common Controls dependency) into
# every non-shared executable, which collides with our embedded manifest.
# An empty default-manifest.o earlier on the -B search path suppresses it.
$(BUILD_DIR)/no-default-manifest/default-manifest.o:
	@mkdir -p $(dir $@)
	@printf 'void __vv_no_default_manifest(void) {}\n' > $(BUILD_DIR)/no-default-manifest/empty.cpp
	$(CXX) -c $(ARCH_FLAGS) $(BUILD_DIR)/no-default-manifest/empty.cpp -o $@

$(VIRTUAL_TARGET): tools/VirtualVehicle.cpp driver/j2534/j2534_v0404.h $(BUILD_DIR)/VirtualVehicle.res.o $(BUILD_DIR)/no-default-manifest/default-manifest.o
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -mwindows -municode -Wno-array-bounds $(STRINGOP_FLAG) -B$(BUILD_DIR)/no-default-manifest $< $(BUILD_DIR)/VirtualVehicle.res.o $(LDFLAGS) -o $@ -lcomctl32 -lcomdlg32 -luxtheme

test: $(TEST_TARGET)
	$(TEST_TARGET)

# Stage release files, then launch Install-DPDUPassthru.exe (GUI with Install/Remove).
# Use `make install INSTALL_ARGS=install` for the direct elevated CLI install.
install: stage
	./installer/Install-DPDUPassthru.exe $(INSTALL_ARGS)

# Build the release zip (Windows' built-in bsdtar; no PowerShell/7-Zip needed).
release_pkg package dist: stage
	$(WIN_TAR) -a -cf "$(ZIP_PATH)" -C installer $(RELEASE_FILES)

clean:
	rm -rf $(BUILD_DIR)
