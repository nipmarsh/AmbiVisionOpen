#!/bin/sh
# Firmware toolchain: GCC 14 + musl (STATIC ARMv7 binaries), then trimmed static libraries (libjpeg-turbo,
# alsa-lib, OpenCV 4 core/imgproc/imgcodecs).
#
# Why static musl: a single binary that depends on no system library. Static glibc would break getaddrinfo
# (NSS loaded dynamically); musl has its own DNS resolver.
# Why built here: musl-cross-make builds GCC natively in an arm64 container, from the official sources
# (gnu.org, musl.libc.org, kernel.org). On x86_64 hosts the arm64 container runs under qemu (slower).
#
# Cache: ${AMBI_TOOLCHAIN:-~/.ambi-toolchain}/  (idempotent: each step has its .stamp marker)
#   sources/                    checked archives (SHA-256 below)
#   arm-linux-musleabihf/       compiler (runs in a linux/arm64 container)
#   sysroot/                    static target libraries (include/, lib/)
#   toolchain.cmake, env.sh     to build the firmware (see firmware/README.md)
#
# Usage: sh tools/build-toolchain.sh           (≈ 1 h the first time on Apple Silicon, longer under emulation)
#        AMBI_TOOLCHAIN_REBUILD=opencv sh tools/build-toolchain.sh   (redo one step: toolchain|jpeg|alsa|opencv)
set -eu

CACHE="${AMBI_TOOLCHAIN:-$HOME/.ambi-toolchain}"
SRC="$CACHE/sources"
IMAGE=ambi-tc-builder:bookworm
TARGET=arm-linux-musleabihf

# --- Pinned versions and checksums (SHA-256; SHA-1 cross-checked with musl-cross-make/hashes) ---
MCM_REV=5e8042e63de29f8473fc3b0b831a587ba284e1a8   # musl-cross-make, 2026-10-21
GCC_VER=14.3.0; BINUTILS_VER=2.44; MUSL_VER=1.2.6; GMP_VER=6.3.0; MPC_VER=1.3.1; MPFR_VER=4.2.2
LINUX_VER=4.19.90                                   # kernel headers (≤ oldest targeted kernel: conservative)
CONFIG_SUB_REV=3d5db9ebe860
JPEG_VER=3.2.1; ALSA_VER=1.2.16.1; OPENCV_VER=4.14.0

SOURCES_LIST="
musl-cross-make-5e8042e6.tar.gz|https://github.com/richfelker/musl-cross-make/archive/$MCM_REV.tar.gz|c4553b236d4acb4e7990860597421f51bfb6ba2a7942f97388af335774397b7e
gcc-$GCC_VER.tar.xz|https://ftp.gnu.org/gnu/gcc/gcc-$GCC_VER/gcc-$GCC_VER.tar.xz|e0dc77297625631ac8e50fa92fffefe899a4eb702592da5c32ef04e2293aca3a
binutils-$BINUTILS_VER.tar.gz|https://ftp.gnu.org/gnu/binutils/binutils-$BINUTILS_VER.tar.gz|0cdd76777a0dfd3dd3a63f215f030208ddb91c2361d2bcc02acec0f1c16b6a2e
gmp-$GMP_VER.tar.xz|https://ftp.gnu.org/gnu/gmp/gmp-$GMP_VER.tar.xz|a3c2b80201b89e68616f4ad30bc66aee4927c3ce50e33929ca819d5c43538898
mpc-$MPC_VER.tar.gz|https://ftp.gnu.org/gnu/mpc/mpc-$MPC_VER.tar.gz|ab642492f5cf882b74aa0cb730cd410a81edcdbec895183ce930e706c1c759b8
mpfr-$MPFR_VER.tar.xz|https://ftp.gnu.org/gnu/mpfr/mpfr-$MPFR_VER.tar.xz|b67ba0383ef7e8a8563734e2e889ef5ec3c3b898a01d00fa0a6869ad81c6ce01
musl-$MUSL_VER.tar.gz|https://musl.libc.org/releases/musl-$MUSL_VER.tar.gz|d585fd3b613c66151fc3249e8ed44f77020cb5e6c1e635a616d3f9f82460512a
linux-$LINUX_VER.tar.xz|https://cdn.kernel.org/pub/linux/kernel/v4.x/linux-$LINUX_VER.tar.xz|29d86c0a6daf169ec0b4b42a12f8d55dc894c52bd901f876f52a05906a5cf7fd
config.sub|https://git.savannah.gnu.org/cgit/config.git/plain/config.sub?id=$CONFIG_SUB_REV|75d5d255a2a273b6e651f82eecfabf6cbcd8eaeae70e86b417384c8f4a58d8d3
libjpeg-turbo-$JPEG_VER.tar.gz|https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/$JPEG_VER/libjpeg-turbo-$JPEG_VER.tar.gz|c27ad72a68da151177929aa969ae773a2da5ac2af9ce946079314fdac8cece7f
alsa-lib-$ALSA_VER.tar.bz2|https://www.alsa-project.org/files/pub/lib/alsa-lib-$ALSA_VER.tar.bz2|f740db7f488255944ffd4428416ee3390a96742856916433df468c281436480e
opencv-$OPENCV_VER.tar.gz|https://github.com/opencv/opencv/archive/refs/tags/$OPENCV_VER.tar.gz|ee8fb9b30eb60850431b4656447080e3737b56e45719c92b67f245950609f86e
"

# Compiler id: changes when a version changes (the marker no longer matches -> rebuilt)
TC_ID="gcc$GCC_VER-binutils$BINUTILS_VER-musl$MUSL_VER-linux$LINUX_VER-mcm${MCM_REV%"${MCM_REV#????????}"}"

mkdir -p "$SRC"
echo "== sources: $SRC"
echo "$SOURCES_LIST" | while IFS='|' read -r name url sum; do
    [ -n "$name" ] || continue
    f="$SRC/$name"
    if [ ! -s "$f" ]; then
        echo "   downloading $name"
        curl -fsSL --retry 3 -o "$f.part" "$url"
        mv "$f.part" "$f"
    fi
    got=$( (command -v sha256sum >/dev/null && sha256sum "$f" || shasum -a 256 "$f") | cut -d' ' -f1)
    if [ "$got" != "$sum" ]; then
        echo "ERROR: wrong SHA-256 for $name ($got)"; mv "$f" "$f.bad"; exit 1
    fi
done

# Forced rebuild of one step
case "${AMBI_TOOLCHAIN_REBUILD:-}" in
    toolchain) rm -f "$CACHE"/.stamp-toolchain* ;;
    jpeg|alsa|opencv) rm -f "$CACHE/.stamp-$AMBI_TOOLCHAIN_REBUILD" ;;
    "") ;;
    *) echo "AMBI_TOOLCHAIN_REBUILD: toolchain|jpeg|alsa|opencv"; exit 1 ;;
esac

# --- Build image (build host tools only, nothing of it goes into the binary) ---
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
    echo "== image $IMAGE"
    docker build --platform linux/arm64 -t "$IMAGE" - <<'EOF'
FROM debian:bookworm
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    build-essential ca-certificates xz-utils bzip2 file rsync texinfo bison flex cmake ninja-build \
    pkg-config python3 && rm -rf /var/lib/apt/lists/*
EOF
fi

# --- Script run in the arm64 container (cache mounted on /opt/ambi) ---
mkdir -p "$CACHE/scripts"
cat > "$CACHE/scripts/inner.sh" <<EOF
#!/bin/sh
set -eu
TARGET=$TARGET; TC_ID=$TC_ID
GCC_VER=$GCC_VER; BINUTILS_VER=$BINUTILS_VER; MUSL_VER=$MUSL_VER; GMP_VER=$GMP_VER; MPC_VER=$MPC_VER
MPFR_VER=$MPFR_VER; LINUX_VER=$LINUX_VER; JPEG_VER=$JPEG_VER; ALSA_VER=$ALSA_VER; OPENCV_VER=$OPENCV_VER
EOF
cat >> "$CACHE/scripts/inner.sh" <<'EOF'
C=/opt/ambi; S=$C/sources; TC=$C/$TARGET; SYS=$C/sysroot
J=$(nproc)
W=/build; mkdir -p $W   # Docker volume "ambi-tc-build": faster than the mounted folder, and kept between
                        # runs (an error after the GCC build does not lose it)
CPUFLAGS="-mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard"

# 1. Compiler
if [ ! -f "$C/.stamp-toolchain-$TC_ID" ]; then
    echo "== compilateur $TC_ID"
    cd $W
    if [ ! -f mcm/.extracted ]; then
        rm -rf mcm tc-out && mkdir mcm && tar xzf $S/musl-cross-make-5e8042e6.tar.gz -C mcm --strip-components=1
        touch mcm/.extracted
    fi
    cd mcm
    cat > config.mak <<MAK
TARGET = $TARGET
OUTPUT = $W/tc-out
SOURCES = $S
GCC_VER = $GCC_VER
BINUTILS_VER = $BINUTILS_VER
MUSL_VER = $MUSL_VER
GMP_VER = $GMP_VER
MPC_VER = $MPC_VER
MPFR_VER = $MPFR_VER
LINUX_VER = $LINUX_VER
COMMON_CONFIG += CFLAGS="-g0 -O2" CXXFLAGS="-g0 -O2" LDFLAGS="-s" --disable-nls
GCC_CONFIG += --with-arch=armv7-a --with-tune=cortex-a7 --with-fpu=neon-vfpv4 --with-float=hard
GCC_CONFIG += --disable-libquadmath --disable-decimal-float --disable-libitm --disable-multilib
MAK
    make -j$J > $W/mcm.log 2>&1 || { tail -60 $W/mcm.log; exit 1; }
    make install >> $W/mcm.log 2>&1
    # The cache may live on a case-insensitive file system (macOS APFS, Windows): kernel netfilter headers that
    # only differ by case (xt_CONNMARK.h / xt_connmark.h...) would clash. The upper-case variants (unused here)
    # are removed.
    find $W/tc-out -path '*/include/linux/netfilter*' -name '*.h' | while read -r f; do
        b=$(basename "$f"); l=$(echo "$b" | tr 'A-Z' 'a-z')
        if [ "$b" != "$l" ] && [ -e "$(dirname "$f")/$l" ]; then rm -f "$f"; fi
    done
    rm -rf $TC && cp -a $W/tc-out $TC
    rm -f $C/.stamp-toolchain-*; touch "$C/.stamp-toolchain-$TC_ID"
    rm -f $C/.stamp-jpeg $C/.stamp-alsa $C/.stamp-opencv   # libraries to rebuild with this compiler
fi
export PATH=$TC/bin:$PATH

# CMake cross-compilation file (also used for the firmware)
cat > $C/toolchain.cmake <<CM
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR armv7-a)
set(AMBI_TC \${CMAKE_CURRENT_LIST_DIR}/$TARGET)
set(CMAKE_C_COMPILER \${AMBI_TC}/bin/$TARGET-gcc)
set(CMAKE_CXX_COMPILER \${AMBI_TC}/bin/$TARGET-g++)
set(CMAKE_AR \${AMBI_TC}/bin/$TARGET-gcc-ar)
set(CMAKE_RANLIB \${AMBI_TC}/bin/$TARGET-gcc-ranlib)
set(CMAKE_C_FLAGS_INIT "$CPUFLAGS -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS_INIT "$CPUFLAGS -ffunction-sections -fdata-sections")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static -Wl,--gc-sections")
set(CMAKE_FIND_ROOT_PATH \${CMAKE_CURRENT_LIST_DIR}/sysroot)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
CM
cat > $C/env.sh <<ENV
# . ~/.ambi-toolchain/env.sh  (in a linux/arm64 container where the cache is mounted on /opt/ambi)
export AMBI_TC=$TC AMBI_SYSROOT=$SYS PATH=$TC/bin:\$PATH
export CC=$TARGET-gcc CXX=$TARGET-g++ AR=$TARGET-gcc-ar
export AMBI_CPUFLAGS="$CPUFLAGS"
ENV
mkdir -p $SYS

# 2. libjpeg-turbo (SIMD NEON)
if [ ! -f $C/.stamp-jpeg ]; then
    echo "== libjpeg-turbo $JPEG_VER"
    cd $W && rm -rf jpeg && mkdir jpeg && tar xzf $S/libjpeg-turbo-$JPEG_VER.tar.gz -C jpeg --strip-components=1
    cmake -S jpeg -B jpeg/b -G Ninja -DCMAKE_TOOLCHAIN_FILE=$C/toolchain.cmake -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX=$SYS -DCMAKE_INSTALL_LIBDIR=lib -DENABLE_SHARED=OFF -DENABLE_STATIC=ON \
        -DWITH_SIMD=ON -DWITH_TURBOJPEG=OFF -DWITH_TOOLS=OFF -DWITH_TESTS=OFF > $W/jpeg.log 2>&1 \
        || { tail -40 $W/jpeg.log; exit 1; }
    grep -i "simd" $W/jpeg.log | head -5 || true
    ninja -C jpeg/b install >> $W/jpeg.log 2>&1 || { tail -40 $W/jpeg.log; exit 1; }
    touch $C/.stamp-jpeg; rm -f $C/.stamp-opencv
fi

# 3. alsa-lib (static: built-in plugins; configuration read from the system /usr/share/alsa)
if [ ! -f $C/.stamp-alsa ]; then
    echo "== alsa-lib $ALSA_VER"
    cd $W && rm -rf alsa && mkdir alsa && tar xjf $S/alsa-lib-$ALSA_VER.tar.bz2 -C alsa --strip-components=1
    cd alsa
    CFLAGS="$CPUFLAGS -O2 -ffunction-sections -fdata-sections" ./configure --host=$TARGET --prefix=$SYS \
        --enable-static --disable-shared --with-configdir=/usr/share/alsa --with-plugindir=/usr/lib/alsa-lib \
        --disable-python --disable-alisp --disable-topology --disable-ucm --disable-rawmidi --disable-hwdep \
        --disable-seq --disable-old-symbols --without-debug --with-libdl=no --without-versioned \
        > $W/alsa.log 2>&1 || { tail -40 $W/alsa.log; exit 1; }
    make -j$J >> $W/alsa.log 2>&1 && make install >> $W/alsa.log 2>&1 || { tail -40 $W/alsa.log; exit 1; }
    touch $C/.stamp-alsa
fi

# 4. Trimmed OpenCV 4: core, imgproc, imgcodecs (JPEG only), NEON + carotene HAL
if [ ! -f $C/.stamp-opencv ]; then
    echo "== OpenCV $OPENCV_VER"
    cd $W && rm -rf ocv && mkdir ocv && tar xzf $S/opencv-$OPENCV_VER.tar.gz -C ocv --strip-components=1
    cmake -S ocv -B ocv/b -G Ninja -DCMAKE_TOOLCHAIN_FILE=$C/toolchain.cmake -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX=$SYS -DBUILD_SHARED_LIBS=OFF -DENABLE_PIC=OFF \
        -DBUILD_LIST=core,imgproc,imgcodecs -DOPENCV_GENERATE_PKGCONFIG=ON \
        -DCPU_BASELINE="NEON;VFPV3;FP16" -DCPU_DISPATCH= -DENABLE_NEON=ON -DENABLE_VFPV3=ON -DWITH_CAROTENE=ON \
        -DWITH_JPEG=ON -DBUILD_JPEG=OFF -DJPEG_INCLUDE_DIR=$SYS/include -DJPEG_LIBRARY=$SYS/lib/libjpeg.a \
        -DBUILD_ZLIB=ON -DWITH_PNG=OFF -DWITH_SPNG=OFF -DWITH_TIFF=OFF -DWITH_WEBP=OFF -DWITH_OPENJPEG=OFF \
        -DWITH_JASPER=OFF -DWITH_OPENEXR=OFF -DWITH_AVIF=OFF -DWITH_JPEGXL=OFF -DWITH_IMGCODEC_HDR=OFF \
        -DWITH_IMGCODEC_SUNRASTER=OFF -DWITH_IMGCODEC_PXM=OFF -DWITH_IMGCODEC_PFM=OFF -DWITH_IMGCODEC_GIF=OFF \
        -DWITH_GDAL=OFF -DWITH_GDCM=OFF -DWITH_ITT=OFF -DWITH_IPP=OFF -DWITH_OPENCL=OFF -DWITH_LAPACK=OFF \
        -DWITH_EIGEN=OFF -DWITH_PROTOBUF=OFF -DWITH_FFMPEG=OFF -DWITH_GSTREAMER=OFF -DWITH_V4L=OFF \
        -DWITH_GTK=OFF -DWITH_QT=OFF -DWITH_VA=OFF -DWITH_OPENMP=OFF -DWITH_TBB=OFF -DWITH_PTHREADS_PF=ON \
        -DWITH_KLEIDICV=OFF -DWITH_FLATBUFFERS=OFF -DCV_TRACE=OFF -DOPENCV_ENABLE_ALLOCATOR_STATS=OFF \
        -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_opencv_apps=OFF -DBUILD_DOCS=OFF \
        -DBUILD_JAVA=OFF -DBUILD_opencv_python3=OFF -DBUILD_opencv_python2=OFF -DINSTALL_C_EXAMPLES=OFF \
        > $W/ocv.log 2>&1 || { tail -60 $W/ocv.log; exit 1; }
    sed -n '/CPU\/HW features/,/C\/C++/p' $W/ocv.log | head -12
    ninja -C ocv/b install >> $W/ocv.log 2>&1 || { tail -60 $W/ocv.log; exit 1; }
    touch $C/.stamp-opencv
fi

# 5. Check: static C++20
cat > $W/hello.cpp <<'CPP'
#include <cstdio>
#include <format>
#include <string>
#include <thread>
int main() { std::string s = std::format("{} {}", "static", __cplusplus); std::jthread t([]{}); std::puts(s.c_str()); }
CPP
$TARGET-g++ -std=c++20 -O2 -static $W/hello.cpp -o $C/hello-static
file $C/hello-static
$TARGET-g++ --version | head -1
EOF

echo "== build in the container (log below)"
docker run --rm --platform linux/arm64 -v "$CACHE:/opt/ambi" -v ambi-tc-build:/build "$IMAGE" sh /opt/ambi/scripts/inner.sh

# The check binary must start on an armhf Debian
echo "== check: debian:trixie-slim armhf"
docker run --rm --platform linux/arm/v7 -v "$CACHE:/opt/ambi:ro" debian:trixie-slim /opt/ambi/hello-static
echo "Ready: $CACHE"
