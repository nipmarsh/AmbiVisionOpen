# Host tests of the pure modules (no OpenCV): make -C firmware/tests
CXX ?= c++
CXXFLAGS ?= -std=c++20 -Wall -Wextra -O1
SRC := ../src

all: test_effects test_magiclink test_remote test_audio test_calib test_activity test_hue_state test_hue_zone test_lens test_calib_auto test_lens_fit test_seal test_bt_finder test_ddp test_mdns test_mire test_camnode
	./test_effects
	./test_magiclink
	./test_remote
	./test_audio
	./test_calib
	./test_activity
	./test_hue_state
	./test_hue_zone
	./test_lens
	./test_calib_auto
	./test_lens_fit
	./test_seal
	./test_bt_finder
	./test_ddp
	./test_mdns
	./test_mire
	./test_camnode

test_magiclink: test_magiclink.cpp $(SRC)/magiclink_proto.cpp $(SRC)/magiclink_proto.h $(SRC)/curves_tables.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_magiclink.cpp $(SRC)/magiclink_proto.cpp

test_remote: test_remote.cpp $(SRC)/remote_proto.cpp $(SRC)/remote_proto.h $(SRC)/settings_store.h $(SRC)/model.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_remote.cpp $(SRC)/remote_proto.cpp

test_audio: test_audio.cpp $(SRC)/audio_fx.cpp $(SRC)/audio_fx.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_audio.cpp $(SRC)/audio_fx.cpp

test_calib: test_calib.cpp $(SRC)/calib.cpp $(SRC)/calib.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_calib.cpp $(SRC)/calib.cpp

test_effects: test_effects.cpp $(SRC)/effects.cpp $(SRC)/effects.h $(SRC)/bars.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_effects.cpp $(SRC)/effects.cpp

test_activity: test_activity.cpp $(SRC)/activity.cpp $(SRC)/activity.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_activity.cpp $(SRC)/activity.cpp

test_hue_zone: test_hue_zone.cpp $(SRC)/hue_zone.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_hue_zone.cpp

test_hue_state: test_hue_state.cpp $(SRC)/hue_state.cpp $(SRC)/hue_state.h $(SRC)/core/json.cpp check.h
	$(CXX) $(CXXFLAGS) -o $@ test_hue_state.cpp $(SRC)/hue_state.cpp $(SRC)/core/json.cpp

test_lens: test_lens.cpp $(SRC)/lens.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_lens.cpp

test_calib_auto: test_calib_auto.cpp $(SRC)/calib_auto.cpp $(SRC)/calib_auto.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_calib_auto.cpp $(SRC)/calib_auto.cpp

test_lens_fit: test_lens_fit.cpp $(SRC)/lens_fit.cpp $(SRC)/lens_fit.h $(SRC)/lens.h check.h
	$(CXX) $(CXXFLAGS) -O2 -o $@ test_lens_fit.cpp $(SRC)/lens_fit.cpp

test_bt_finder: test_bt_finder.cpp $(SRC)/bt_finder.cpp $(SRC)/bt_finder.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_bt_finder.cpp $(SRC)/bt_finder.cpp

test_seal: test_seal.cpp $(SRC)/seal.cpp $(SRC)/seal.h $(SRC)/core/sha256.cpp check.h
	$(CXX) $(CXXFLAGS) -o $@ test_seal.cpp $(SRC)/seal.cpp $(SRC)/core/sha256.cpp

test_ddp: test_ddp.cpp $(SRC)/ddp.cpp $(SRC)/ddp.h $(SRC)/magiclink_proto.cpp $(SRC)/magiclink_proto.h $(SRC)/core/json.cpp check.h
	$(CXX) $(CXXFLAGS) -o $@ test_ddp.cpp $(SRC)/ddp.cpp $(SRC)/magiclink_proto.cpp $(SRC)/core/json.cpp

test_mdns: test_mdns.cpp $(SRC)/mdns.cpp $(SRC)/mdns.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_mdns.cpp $(SRC)/mdns.cpp

clean:
	rm -f test_mire test_camnode test_ddp test_mdns test_magiclink test_remote test_audio test_calib test_activity test_hue_state test_hue_zone test_lens test_calib_auto test_lens_fit test_seal test_effects test_bt_finder

.PHONY: all clean

# Read the "5" answer back with public/protocol.js (Node; AMBI_PROTOCOL_JS outside the repository)
roundtrip: test_remote
	./test_remote --dump | node roundtrip.mjs

.PHONY: roundtrip

test_mire: test_mire.cpp $(SRC)/mire.cpp $(SRC)/mire.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_mire.cpp $(SRC)/mire.cpp

test_camnode: test_camnode.cpp $(SRC)/camnode.h check.h
	$(CXX) $(CXXFLAGS) -o $@ test_camnode.cpp
