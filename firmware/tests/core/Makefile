# Core tests (src/core).
#   make -C firmware/tests/core portable   portable tests on the host (native compiler)
#   make -C firmware/tests/core cross      builds the tests for the target (arm64 container + toolchain)
#   make -C firmware/tests/core run        runs them in debian:trixie-slim (armhf)
CXX ?= c++
TC ?= $(HOME)/.ambi-toolchain
SRC := ../../src/core
CORE := $(SRC)/loop.cpp $(SRC)/net.cpp $(SRC)/http.cpp $(SRC)/process.cpp $(SRC)/audio.cpp
PORTABLE := $(SRC)/ini.cpp $(SRC)/json.cpp $(SRC)/sha256.cpp
OUT := ../../../build-core

portable: $(OUT)/test_portable_host
	$(OUT)/test_portable_host

$(OUT)/test_portable_host: test_portable.cpp $(PORTABLE) $(SRC)/*.h
	mkdir -p $(OUT)
	$(CXX) -std=c++20 -Wall -Wextra -O1 -o $@ test_portable.cpp $(PORTABLE)

# Cross build in an arm64 container (the compiler is a Linux aarch64 executable)
cross:
	mkdir -p $(OUT)
	docker run --rm --platform linux/arm64 -v $(TC):/opt/ambi:ro -v $(abspath ../../..):/w -w /w/firmware/tests/core \
	    ambi-tc-builder:bookworm sh -c '. /opt/ambi/env.sh && \
	    F="-std=c++20 -O2 -Wall -Wextra $$AMBI_CPUFLAGS -static -I$$AMBI_SYSROOT/include" && \
	    $$CXX $$F -o /w/build-core/test_portable test_portable.cpp $(PORTABLE) && \
	    $$CXX $$F -o /w/build-core/test_linux test_linux.cpp $(CORE) -L$$AMBI_SYSROOT/lib -lasound -lpthread && \
	    file /w/build-core/test_linux && ls -l /w/build-core/test_linux'

run: cross
	for img in debian:trixie-slim; do \
	    echo "== $$img"; \
	    docker run --rm --platform linux/arm/v7 -v $(abspath $(OUT)):/t:ro $$img sh -c \
	        'cat /etc/os-release | grep PRETTY; ldd --version 2>&1 | head -1; /t/test_portable && /t/test_linux' || exit 1; \
	done

.PHONY: portable cross run
