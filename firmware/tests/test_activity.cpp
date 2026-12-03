// Moving-picture detector (pure act:: module). Checks that the global level is removed (sun) and the
// wake/sleep logic (isolated spike, short pause, idle delay).
#include "../src/activity.h"
#include "check.h"

using namespace act;

int main()
{
    // frameMotion: a CONSTANT offset (sun) does not count; a changing pattern does.
    {
        uint8_t a[4] = {10, 20, 30, 40}, same[4] = {60, 70, 80, 90}; // a + 50 uniforme
        CHECK(frameMotion(a, same, 4) < 0.5f);
        uint8_t b[4] = {40, 30, 20, 10}; // inverted pattern
        CHECK(frameMotion(a, b, 4) > 5.f);
        CHECK_EQ(frameMotion(a, b, 0), 0.f); // n <= 0
        // AUTO-EXPOSURE / GAIN: the whole picture multiplied (contrast included) -> not motion
        uint8_t x[8] = {20, 40, 60, 80, 100, 30, 70, 50}, x2[8];
        for (int i = 0; i < 8; ++i) x2[i] = uint8_t(x[i] * 1.6 + 5); // exposure ×1.6, slight veil
        CHECK(frameMotion(x2, x, 8) < 0.5f);
        CHECK(frameMotion(x, x2, 8) < 0.5f);
        // a changing pattern stays motion, even with a simultaneous exposure change
        uint8_t y[8] = {100, 30, 70, 50, 20, 40, 60, 80};
        for (int i = 0; i < 8; ++i) x2[i] = uint8_t(y[i] * 1.6);
        CHECK(frameMotion(x2, x, 8) > 10.f);
    }

    // ActivityDetector: wake-up after wakeMs of sustained activity
    {
        ActivityDetector d;
        d.configure(2.f, 500, 45000);
        CHECK(!d.update(10.f, 0));
        CHECK(!d.active()); // activity, but wakeMs not reached
        CHECK(d.update(10.f, 600));
        CHECK(d.active()); // front -> actif
        // short pause ignored, resumes, then falls asleep idleMs after the LAST moving picture
        CHECK(!d.update(0.f, 1000));
        CHECK(d.active()); // short pause
        CHECK(!d.update(10.f, 2000));
        CHECK(d.active()); // resumes (last activity = 2000)
        CHECK(d.update(0.f, 2000 + 45000));
        CHECK(!d.active()); // edge -> inactive, 45 s after 2000
    }

    // an isolated spike does not wake
    {
        ActivityDetector s;
        s.configure(2.f, 500, 45000);
        s.update(10.f, 0);
        CHECK(!s.update(0.f, 100));
        CHECK(!s.active());
    }

    // Adaptive noise floor (measured 2026-12-03, projector off): at dawn / dusk the camera gain is high and
    // its noise sits at ~3.9 (up to 4.7), above a threshold of 4 -> the LEDs woke up with the screen off.
    // Noise drawn deterministically around a centre: c ± 0.4, one spike at c + 0.85 every 50 metrics.
    auto noise = [](float c, int i) { return c + 0.4f * float((i * 37) % 21 - 10) / 10.f + (i % 50 == 0 ? 0.85f : 0.f); };
    // 1. dusk, 30 min of noise around 3.9 with a set threshold of 4: never wakes
    {
        ActivityDetector d;
        d.configure(4.f, 500, 60000);
        d.prime(0); // starts awake (boot)
        int wakes = 0;
        int64_t t = 0;
        for (int i = 0; i < 12000; ++i, t += 150)
            if (d.update(noise(3.9f, i), t) && d.active()) ++wakes;
        CHECK(!d.active()); // fell asleep after the idle delay
        CHECK_EQ(wakes, 0);
        CHECK(d.floor() > 3.4f && d.floor() < 4.f);
    }
    // 2. dark film starting at dusk (motion ~7.5 between still shots): wakes up and stays awake
    {
        ActivityDetector d;
        d.configure(4.f, 500, 60000);
        int64_t t = 0;
        for (int i = 0; i < 2000; ++i, t += 150) d.update(noise(3.9f, i), t);
        CHECK(!d.active());
        bool awake = false, slept = false;
        for (int i = 0; i < 8000; ++i, t += 150) { // 20 min of film: 6 s of motion, 4 s still shot
            const bool moving = (i % 67) < 40;
            d.update(moving ? 7.5f + float(i % 5) * 0.3f : noise(3.9f, i), t);
            if (d.active()) awake = true;
            else if (awake) slept = true;
        }
        CHECK(awake);
        CHECK(!slept);
    }
    // 3. dark room (low noise ~0.7 at gain 250): an ordinary film still wakes at the set threshold
    {
        ActivityDetector d;
        d.configure(4.f, 500, 60000);
        int64_t t = 0;
        for (int i = 0; i < 2000; ++i, t += 150) d.update(noise(0.7f, i), t);
        CHECK(d.threshold() == 4.f); // floor + margin below the set threshold
        for (int i = 0; i < 10; ++i, t += 150) d.update(6.f, t);
        CHECK(d.active());
    }

    // 4. action film with no still shot (motion 7.5-8.7 all the time): the floor is capped, stays awake
    {
        ActivityDetector d;
        d.configure(4.f, 500, 60000);
        d.prime(0);
        int64_t t = 0;
        bool slept = false;
        for (int i = 0; i < 12000; ++i, t += 150) {
            d.update(7.5f + float(i % 5) * 0.3f, t);
            if (!d.active()) slept = true;
        }
        CHECK(!slept);
        CHECK(d.threshold() <= ActivityDetector::kFloorMax + ActivityDetector::kFloorMargin);
    }

    return report("activity");
}
