# AmbiVision Pro — open firmware for the camera unit (C++20, trimmed OpenCV 4, static binary).
# Cross build: run inside the linux/arm64 toolchain container (tools/build-firmware.sh), where the cache
# ~/.ambi-toolchain is mounted on /opt/ambi (prepared by tools/build-toolchain.sh).
#   make                 build/ambivision (static, stripped) + build/ambivision.debug
#   make tests-cross     OpenCV and core tests for the target (run by tools/test-firmware.sh)
TC      ?= /opt/ambi
TARGET  := arm-linux-musleabihf
CXX     := $(TC)/$(TARGET)/bin/$(TARGET)-g++
STRIP   := $(TC)/$(TARGET)/bin/$(TARGET)-strip
SYSROOT := $(TC)/sysroot
CPU     := -mcpu=cortex-a7 -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard
# -O3; separate sections for --gc-sections; RTTI kept (std::function)
CXXFLAGS ?= -std=c++20 -O3 $(CPU) -Wall -Wextra -ffunction-sections -fdata-sections -fno-plt -g1 -MMD -MP
CPPFLAGS := -isystem $(SYSROOT)/include/opencv4 -isystem $(SYSROOT)/include
OPENCV_LIBS := $(shell PKG_CONFIG_LIBDIR=$(SYSROOT)/lib/pkgconfig pkg-config --static --libs opencv4 2>/dev/null)
# musl: 128 KB default thread stack (glibc: 8 MB); -z stack-size sets the default size of every thread
# (std::thread, OpenCV pool): 1 MB, virtual memory only (RSS unchanged)
LDFLAGS := -static -Wl,--gc-sections -Wl,-O1 -Wl,-z,stack-size=1048576
LDLIBS  := -L$(SYSROOT)/lib $(OPENCV_LIBS) -L$(SYSROOT)/lib -ljpeg -lasound -lpthread -lm

B := build
SRC := main.cpp app.cpp engine.cpp camera.cpp ledmapper.cpp effects.cpp magiclink.cpp magiclink_proto.cpp \
       remote_proto.cpp settings_store.cpp hue.cpp system.cpp log.cpp screenfinder.cpp audio_fx.cpp audio_input.cpp \
       ir.cpp updater.cpp calib.cpp calib_auto.cpp lens_fit.cpp activity.cpp hue_state.cpp seal.cpp bt_finder.cpp ddp.cpp wled.cpp mdns.cpp mire.cpp \
       core/loop.cpp core/net.cpp core/http.cpp core/process.cpp core/ini.cpp core/json.cpp core/sha256.cpp core/audio.cpp
OBJ := $(addprefix $(B)/obj/,$(SRC:.cpp=.o))

all: $(B)/ambivision

# Known GCC 14 false positive (-Wfree-nonheap-object on vector::push_back after reserve, ml::header)
$(B)/obj/magiclink_proto.o: CXXFLAGS += -Wno-free-nonheap-object

$(B)/obj/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(B)/ambivision.debug: $(OBJ) Makefile
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

$(B)/ambivision: $(B)/ambivision.debug
	$(STRIP) -o $@ $<

# Target tests (OpenCV and core); run in armhf containers by tools/test-firmware.sh
T := $(B)/tests
TESTS := $(T)/test_ledmapper $(T)/test_screen $(T)/bench_capture $(T)/test_core_linux $(T)/test_core_portable \
         $(T)/test_magiclink $(T)/test_remote $(T)/test_audio $(T)/test_hue $(T)/test_seal $(T)/test_bt_finder
tests-cross: $(TESTS)

$(T)/test_ledmapper: tests/test_ledmapper.cpp tests/capture_scenes.h tests/reference_ledmapper.h src/bars.h $(B)/obj/ledmapper.o $(B)/obj/effects.o $(B)/obj/log.o
	@mkdir -p $(T)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) -o $@ $(filter-out %.h,$^) $(LDLIBS)
$(T)/test_screen: tests/test_screen.cpp $(B)/obj/screenfinder.o $(B)/obj/remote_proto.o $(B)/obj/log.o
	@mkdir -p $(T)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(T)/bench_capture: tests/bench_capture.cpp $(B)/obj/ledmapper.o $(B)/obj/effects.o $(B)/obj/magiclink_proto.o $(B)/obj/log.o
	@mkdir -p $(T)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(T)/test_core_linux: tests/core/test_linux.cpp $(addprefix $(B)/obj/core/,loop.o net.o http.o process.o audio.o)
	@mkdir -p $(T)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(T)/test_core_portable: tests/core/test_portable.cpp $(addprefix $(B)/obj/core/,ini.o json.o sha256.o)
	@mkdir -p $(T)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(T)/test_magiclink: tests/test_magiclink.cpp $(B)/obj/magiclink_proto.o
	@mkdir -p $(T)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) -o $@ $^
$(T)/test_seal: tests/test_seal.cpp $(B)/obj/seal.o $(B)/obj/core/sha256.o
	@mkdir -p $(T)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(T)/test_bt_finder: tests/test_bt_finder.cpp $(B)/obj/bt_finder.o
	@mkdir -p $(T)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) -o $@ $^
$(T)/test_remote: tests/test_remote.cpp $(B)/obj/remote_proto.o
	@mkdir -p $(T)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) -o $@ $^
$(T)/test_audio: tests/test_audio.cpp $(B)/obj/audio_fx.o
	@mkdir -p $(T)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) -o $@ $^
$(T)/test_hue: tests/test_hue.cpp $(B)/obj/hue.o $(B)/obj/hue_state.o $(B)/obj/log.o \
              $(addprefix $(B)/obj/core/,loop.o net.o http.o json.o)
	@mkdir -p $(T)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

clean:
	rm -rf $(B)/obj $(B)/ambivision $(B)/ambivision.debug $(T)

-include $(OBJ:.o=.d)

.PHONY: all clean tests-cross
