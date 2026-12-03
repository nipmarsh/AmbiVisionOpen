// 32-bit (ARM) kernel structures whose layout depends on time_t, declared explicitly.
//
// musl 1.2 has a 64-bit time_t: its `struct timeval` is 16 bytes, so that
//  - `struct v4l2_buffer` is 80 bytes there and VIDIOC_QUERYBUF/QBUF/DQBUF carry that "time64" number.
//    musl (src/misc/ioctl.c) sends that number as is and only falls back to the old one (68 bytes) when the
//    kernel answers ENOTTY; a driver answering otherwise (EINVAL...) would prevent the camera from starting.
//  - `struct input_event`: musl defines __USE_TIME_BITS64 and <linux/input.h> then uses the
//    `__kernel_ulong_t __sec, __usec` variant: 16 bytes, like the 32-bit kernel (checked by test_linux).
//    The layout is still fixed here (InputEvent32) so as not to depend on that header choice.
// The exact 32-bit kernel layout (timeval = 2 × 32 bits) and the original ioctl numbers are therefore used;
// recent 32-bit kernels accept them as VIDIOC_*_TIME32 under CONFIG_COMPAT_32BIT_TIME (=y in the Armbian
// kernel). Camera still falls back to the native numbers if refused.
#pragma once
#include <cstddef>
#include <cstdint>
#include <linux/ioctl.h>

namespace kabi {

struct Timeval32 {
    int32_t tv_sec;
    int32_t tv_usec;
};

struct V4l2Timecode {
    uint32_t type, flags;
    uint8_t frames, seconds, minutes, hours;
    uint8_t userbits[4];
};

// struct v4l2_buffer of the 32-bit kernel
struct V4l2Buffer32 {
    uint32_t index;
    uint32_t type;
    uint32_t bytesused;
    uint32_t flags;
    uint32_t field;
    Timeval32 timestamp;
    V4l2Timecode timecode;
    uint32_t sequence;
    uint32_t memory;
    union {
        uint32_t offset;
        uint32_t userptr; // unsigned long on 32 bits
        uint32_t planes;  // pointer on 32 bits
        int32_t fd;
    } m;
    uint32_t length;
    uint32_t reserved2;
    uint32_t reserved;
};
static_assert(sizeof(V4l2Timecode) == 16, "v4l2_timecode: 16 bytes");
static_assert(sizeof(V4l2Buffer32) == 68, "32-bit v4l2_buffer: 68 bytes");
static_assert(offsetof(V4l2Buffer32, field) == 16 && offsetof(V4l2Buffer32, timestamp) == 20 &&
                  offsetof(V4l2Buffer32, timecode) == 28 && offsetof(V4l2Buffer32, sequence) == 44 &&
                  offsetof(V4l2Buffer32, memory) == 48 && offsetof(V4l2Buffer32, m) == 52 &&
                  offsetof(V4l2Buffer32, length) == 56 && offsetof(V4l2Buffer32, reserved) == 64,
              "32-bit v4l2_buffer: kernel offsets");

// Original numbers (videodev2.h: _IOWR('V', 9/15/17, struct v4l2_buffer) with 68 bytes)
constexpr unsigned long VIDIOC_QUERYBUF_32 = _IOWR('V', 9, V4l2Buffer32);
constexpr unsigned long VIDIOC_QBUF_32 = _IOWR('V', 15, V4l2Buffer32);
constexpr unsigned long VIDIOC_DQBUF_32 = _IOWR('V', 17, V4l2Buffer32);
static_assert(VIDIOC_QUERYBUF_32 == 0xC0445609u && VIDIOC_QBUF_32 == 0xC044560Fu && VIDIOC_DQBUF_32 == 0xC0445611u,
              "32-bit VIDIOC_*BUF numbers");

// struct input_event of the 32-bit kernel: 16 bytes
struct InputEvent32 {
    uint32_t sec;
    uint32_t usec;
    uint16_t type;
    uint16_t code;
    int32_t value;
};
static_assert(sizeof(InputEvent32) == 16 && offsetof(InputEvent32, type) == 8 && offsetof(InputEvent32, value) == 12,
              "32-bit input_event: 16 bytes");

} // namespace kabi
