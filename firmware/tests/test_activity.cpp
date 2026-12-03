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

    return report("activity");
}
