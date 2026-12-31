#include "../host/media/SceneRateBudget.h"

#include <cstdio>
#include <cstdlib>

#define CHECK(condition) do { \
    if (!(condition)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        std::exit(1); \
    } \
} while (0)

int main() {
    using namespace std::chrono;
    tv::SceneRateBudget budget;
    const auto start = tv::SceneRateBudget::Clock::time_point{};
    constexpr int ceiling = 10000000;
    uint64_t bytes = 0;
    int rate = budget.update(start, false, 60, ceiling, bytes);
    CHECK(rate == ceiling);
    for (int frame = 1; frame <= 1800; ++frame) {
        rate = budget.update(start + microseconds(frame * 1000000LL / 60), false, 60, ceiling, bytes);
        CHECK(rate >= 300000 && rate <= ceiling);
    }
    CHECK(rate == 8500000);
    for (int frame = 1801; frame <= 2400; ++frame) {
        bytes += 18000;
        rate = budget.update(start + microseconds(frame * 1000000LL / 60), true, 60, ceiling, bytes);
        CHECK(rate >= 300000 && rate <= ceiling);
    }
    CHECK(rate > 9500000);
    CHECK(budget.measuredBitrate() > 0);
    rate = budget.update(start + seconds(41), true, 120, 1000000, bytes);
    CHECK(rate <= 1000000);
    rate = budget.update(start + seconds(42), false, 120, 300000, 0);
    CHECK(rate == 300000);
    CHECK(budget.measuredBitrate() == 0);
    return 0;
}
