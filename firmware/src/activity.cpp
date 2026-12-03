#include "activity.h"
#include <algorithm>
#include <cmath>

namespace act {

float frameMotion(const uint8_t *cur, const uint8_t *prev, int n)
{
    if (n <= 0) return 0.f;
    double mc = 0, mp = 0;
    for (int i = 0; i < n; ++i) {
        mc += cur[i];
        mp += prev[i];
    }
    mc /= n;
    mp /= n;
    // contrast factor a = cov(cur, prev) / var(prev): compensates auto-exposure / gain
    double cov = 0, var = 0;
    for (int i = 0; i < n; ++i) {
        const double p = prev[i] - mp;
        cov += (cur[i] - mc) * p;
        var += p * p;
    }
    double a = var > 1e-9 ? cov / var : 1.0;
    a = std::max(0.5, std::min(2.0, a)); // beyond: scene change, not an exposure step
    double s = 0;
    for (int i = 0; i < n; ++i) s += std::fabs((cur[i] - mc) - a * (prev[i] - mp));
    return float(s / n);
}

void ActivityDetector::configure(float noise, int64_t wakeMs, int64_t idleMs)
{
    noise_ = noise;
    wakeMs_ = wakeMs;
    idleMs_ = idleMs;
}

bool ActivityDetector::update(float m, int64_t now)
{
    const bool activity = m > noise_;
    if (activity) {
        lastActive_ = now;
        if (activeSince_ < 0) activeSince_ = now; // wake-up armed
    } else if (now - lastActive_ > 300) {
        activeSince_ = -1; // sustained activity broken (an isolated calm frame does not count)
    }
    const bool was = active_;
    if (active_) {
        if (!activity && now - lastActive_ >= idleMs_) active_ = false; // idle since the last moving frame
    } else {
        if (activity && now - activeSince_ >= wakeMs_) active_ = true; // sustained activity
    }
    return active_ != was;
}

} // namespace act
