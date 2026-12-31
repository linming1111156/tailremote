#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace tv {

// A capture-thread controller. The transport rate remains the hard ceiling;
// this controller only trims spare budget during sustained low activity.
class SceneRateBudget {
public:
    using Clock = std::chrono::steady_clock;

    double measuredBitrate() const { return outputRate_; }

    int update(Clock::time_point now, bool changed, int requestedFps, int ceiling, uint64_t encodedBytes) {
        constexpr int minimum = 300000;
        ceiling = std::max(minimum, ceiling);
        if (!initialized_) {
            initialized_ = true;
            sampleStart_ = now;
            previousBytes_ = encodedBytes;
            applied_ = ceiling;
        }
        if (changed) ++updates_;
        const double elapsed = std::chrono::duration<double>(now - sampleStart_).count();
        if (elapsed >= 0.25) {
            const double activity = std::clamp(updates_ / (elapsed * std::max(1, requestedFps)), 0.0, 1.0);
            // Respond to motion immediately; decay slowly to avoid rate churn
            // between successive scrolling or animation bursts.
            const double weight = activity > activity_ ? 0.85 : 1.0 - std::exp(-elapsed / 2.0);
            activity_ += (activity - activity_) * weight;
            if (encodedBytes >= previousBytes_) {
                const double measured = static_cast<double>(encodedBytes - previousBytes_) * 8.0 / elapsed;
                // Smooth frame and keyframe bursts before reacting to sustained overshoot.
                const double blend = 1.0 - std::exp(-elapsed / 1.5);
                outputRate_ += (measured - outputRate_) * blend;
            } else {
                outputRate_ = 0;
            }
            previousBytes_ = encodedBytes;
            updates_ = 0;
            sampleStart_ = now;
            const double sceneFraction = 0.85 + 0.15 * activity_;
            const double feedback = outputRate_ > ceiling * 1.15
                ? std::clamp(ceiling * 1.15 / outputRate_, 0.90, 1.0) : 1.0;
            const double fraction = std::max(0.85, sceneFraction * feedback);
            const int desired = std::clamp(static_cast<int>(ceiling * fraction), minimum, ceiling);
            const double limit = std::clamp(elapsed, 0.0, 1.0);
            if (desired >= applied_) {
                applied_ += std::min(desired - applied_, static_cast<int>(ceiling * 0.6 * limit));
            } else {
                applied_ -= std::min(applied_ - desired, static_cast<int>(ceiling * 0.04 * limit));
            }
        }
        // A lowered transport ceiling takes effect without waiting for a sample.
        applied_ = std::clamp(applied_, minimum, ceiling);
        return applied_;
    }

private:
    bool initialized_ = false;
    Clock::time_point sampleStart_{};
    int updates_ = 0;
    int applied_ = 300000;
    double activity_ = 1.0;
    uint64_t previousBytes_ = 0;
    double outputRate_ = 0;
};

} // namespace tv
