# Build the D-PDU-to-J2534 shim with MinGW-w64 (no Visual Studio required).
#
# Tech2Win and J2534 interfaces are 32-bit, so the default target is a 32-bit
# DPDUPassthru.dll. Install MinGW-w64 i686 (e.g. MSYS2 MINGW32) and run `make`.
# Override with `make ARCH=64` to build a 64-bit DLL for testing only.
#
# Targets:
#   make            build build/DPDUPassthru.dll
#   make test       build and run the unit tests
#   make install    copy build/DPDUPassthru.dll into installer/
#   make clean      remove build artifacts

CXX ?= g++
BUILD_DIR ?= build
# Post-1.0.0 development (v1.0.0 tagged on the pre-1.1.0 state). CI overrides
# this with `git describe` output, so release builds carry the exact tag.
BUILD_VERSION ?= 1.1.0-dev

ifeq ($(ARCH),64)
  ARCH_FLAGS :=
else
  ARCH_FLAGS := -m32
endif

CXXFLAGS += -std=c++20 -O2 -Wall -Wextra \
	-Wno-missing-field-initializers -Wno-unused-parameter $(ARCH_FLAGS) \
	-DWIN32 -D_WIN32_WINNT=0x0601 -DUNICODE -D_UNICODE \
	-D_CRT_SECURE_NO_WARNINGS -DDRIVER_EXPORTS \
	-I$(BUILD_DIR) -Idriver
LDFLAGS += $(ARCH_FLAGS) -static -static-libgcc -static-libstdc++

DRIVER_CORE_SRCS := $(filter-out driver/pch.cpp driver/dllmain.cpp,$(wildcard driver/*.cpp))
DLL_SRCS := $(DRIVER_CORE_SRCS) driver/dllmain.cpp driver/j2534/shim_loader.cpp
TEST_SRCS := $(filter-out driver/pch.cpp,$(wildcard driver/*.cpp driver/tests/*.cpp))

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
RELEASE_FILES := DPDUPassthru.dll DPDUConfig.exe Install-DPDUPassthru.exe VirtualVehicle.exe pdu_api_root.xml MDF_DPDU.xml DPDUPassthru.ini pdu.reg
WIN_TAR := $(shell cygpath -m /c/Windows/System32/tar.exe 2>/dev/null || echo C:/Windows/System32/tar.exe)
ZIP_PATH := $(shell cygpath -m $(RELEASE_ZIP) 2>/dev/null || echo $(RELEASE_ZIP))

.PHONY: all test stage install release_pkg package dist clean

all: $(TARGET) $(CONFIG_TARGET) $(TOOLS_TARGET) $(VIRTUAL_TARGET)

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
	windres -I driver/driver-config-tool $< $@

$(CONFIG_TARGET): $(CONFIG_SRCS) $(BUILD_DIR)/ConfigApp.res.o $(BUILD_DIR)/version.h
	$(CXX) $(CXXFLAGS) -mwindows -municode $(CONFIG_SRCS) $(BUILD_DIR)/ConfigApp.res.o \
		$(LDFLAGS) -o $@ -lcomctl32 -lgdi32

$(TOOLS_RES): $(TOOLS_RC) installer/Install-DPDUPassthru.ico
	@mkdir -p $(dir $@)
	windres -I installer $< $@

$(TOOLS_TARGET): $(TOOLS_SRC) $(TOOLS_RES) $(BUILD_DIR)/version.h
	$(CXX) $(CXXFLAGS) -mwindows -municode $(TOOLS_SRC) $(TOOLS_RES) $(LDFLAGS) -o $@ -lole32 -lshell32 -luuid

# Virtual-vehicle ECU responder for bench testing with a second J2534 adapter.
$(VIRTUAL_TARGET): tools/VirtualVehicle.cpp driver/j2534/j2534_v0404.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -municode -Wno-array-bounds -Wno-stringop-overflow $< $(LDFLAGS) -o $@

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
