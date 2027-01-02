#pragma once
#include "../../../shared/wire_frames.h"
#include <windows.h>
#include <array>
#include <functional>
#include <mutex>

namespace tv {
bool touchSupported();
POINT touchPosition(const RECT& bounds, POINT origin, uint16_t x, uint16_t y);

class Touch {
public:
    using Notify = std::function<void(tr_wire_touch_cap_t)>;
    Touch();
    ~Touch();
    tr_wire_touch_cap_t capability();
    void subscribe(Notify notify);
    void handle(const tr_wire_touch_t& frame, const RECT& bounds);
    void releaseAllTouches();
    void reset();
    void close();

private:
    static VOID CALLBACK timeout(PTP_CALLBACK_INSTANCE, PVOID context, PTP_TIMER);
    void arm(ULONGLONG delay);
    bool emitActiveLocked(POINTER_FLAGS flags);
    void cancelLocked();
    void destroyLocked();
    tr_wire_touch_cap_t capabilityLocked() const { return {device_ != nullptr, epoch_}; }

    std::mutex mutex_;
    Notify notify_;
    HANDLE device_ = nullptr;
    PTP_TIMER timer_ = nullptr;
    ULONGLONG deadline_ = 0;
    uint8_t epoch_ = 0;
    uint16_t seq_ = 0;
    bool hasSeq_ = false;
    uint32_t active_ = 0;
    std::array<POINT, TR_WIRE_TOUCH_SLOTS> positions_{};
};
}
