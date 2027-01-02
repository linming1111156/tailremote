#include "input/Touch.h"
#include "input/SyntheticPointer.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace tv {
namespace {
constexpr ULONGLONG kTimeoutMs = 1500;
constexpr ULONGLONG kHoldUpdateMs = 200;
constexpr POINTER_FLAGS kContact = POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
constexpr POINTER_FLAGS kCancel = POINTER_FLAG_UP | POINTER_FLAG_CANCELED;

void setContact(POINTER_TYPE_INFO& info, UINT32 slot, POINT pt, POINTER_FLAGS flags) {
    info.type = PT_TOUCH;
    auto& p = info.touchInfo.pointerInfo;
    p.pointerType = PT_TOUCH;
    p.pointerId = slot + 1;
    p.ptPixelLocation = pt;
    p.pointerFlags = flags;
}
}

bool touchSupported() {
    return syntheticPointerApi().available;
}

POINT touchPosition(const RECT& bounds, POINT origin, uint16_t x, uint16_t y) {
    return {
        bounds.left + std::lround(x * double(bounds.right - bounds.left - 1) / 65535.0) - origin.x,
        bounds.top + std::lround(y * double(bounds.bottom - bounds.top - 1) / 65535.0) - origin.y
    };
}

Touch::Touch() {
    if (!touchSupported()) return;
    timer_ = CreateThreadpoolTimer(timeout, this, nullptr);
    reset();
}

Touch::~Touch() {
    close();
    if (timer_) {
        WaitForThreadpoolTimerCallbacks(timer_, TRUE);
        CloseThreadpoolTimer(timer_);
    }
}

tr_wire_touch_cap_t Touch::capability() {
    std::lock_guard lock(mutex_);
    return capabilityLocked();
}

void Touch::subscribe(Notify notify) {
    std::lock_guard lock(mutex_);
    notify_ = std::move(notify);
    notify_(capabilityLocked());
}

void Touch::reset() {
    std::lock_guard lock(mutex_);
    if (!timer_) return;
    destroyLocked();
    device_ = syntheticPointerApi().create(PT_TOUCH, TR_WIRE_TOUCH_SLOTS, kPointerFeedbackDefault);
    epoch_ = uint8_t(epoch_ % 255 + 1);
    hasSeq_ = false;
    if (notify_) notify_(capabilityLocked());
}

void Touch::close() {
    std::lock_guard lock(mutex_);
    notify_ = {};
    destroyLocked();
}

void Touch::destroyLocked() {
    if (!device_) return;
    cancelLocked();
    syntheticPointerApi().destroy(device_);
    device_ = nullptr;
}

void Touch::releaseAllTouches() {
    std::lock_guard lock(mutex_);
    cancelLocked();
}

bool Touch::emitActiveLocked(POINTER_FLAGS flags) {
    POINTER_TYPE_INFO contacts[TR_WIRE_TOUCH_SLOTS]{};
    UINT32 count = 0;
    for (unsigned i = 0; i < TR_WIRE_TOUCH_SLOTS; ++i) {
        if (active_ & (1u << i)) setContact(contacts[count++], i, positions_[i], flags);
    }
    return syntheticPointerApi().inject(device_, contacts, count) != FALSE;
}

void Touch::cancelLocked() {
    if (!active_) return;
    SetThreadpoolTimer(timer_, nullptr, 0, 0);
    emitActiveLocked(kCancel);
    active_ = 0;
}

void Touch::arm(ULONGLONG delay) {
    LARGE_INTEGER time{};
    time.QuadPart = -static_cast<LONGLONG>(delay * 10000);
    FILETIME due{time.LowPart, static_cast<DWORD>(time.HighPart)};
    SetThreadpoolTimer(timer_, &due, 0, 0);
}

VOID CALLBACK Touch::timeout(PTP_CALLBACK_INSTANCE, PVOID context, PTP_TIMER) {
    auto& self = *static_cast<Touch*>(context);
    std::lock_guard lock(self.mutex_);
    if (!self.active_) return;
    const auto now = GetTickCount64();
    if (now >= self.deadline_) {
        self.cancelLocked();
    } else if (self.emitActiveLocked(POINTER_FLAG_UPDATE | kContact)) {
        self.arm(std::min(kHoldUpdateMs, self.deadline_ - now));
    } else {
        self.destroyLocked();
        if (self.notify_) self.notify_(self.capabilityLocked());
    }
}

void Touch::handle(const tr_wire_touch_t& frame, const RECT& bounds) {
    std::lock_guard lock(mutex_);
    if (!device_ || frame.epoch != epoch_) return;
    const uint16_t diff = uint16_t(frame.seq - seq_);
    if (hasSeq_ && (!diff || diff >= 0x8000u)) return;
    seq_ = frame.seq;
    hasSeq_ = true;
    if (active_ && GetTickCount64() >= deadline_) {
        cancelLocked();
    }
    if (!frame.phases) {
        cancelLocked();
        return;
    }

    const POINT origin{GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN)};
    POINTER_TYPE_INFO contacts[TR_WIRE_TOUCH_SLOTS]{};
    UINT32 count = 0, index = 0;
    uint32_t next = active_;
    auto positions = positions_;
    for (unsigned i = 0; i < TR_WIRE_TOUCH_SLOTS; ++i) {
        const auto phase = (frame.phases >> (3u * i)) & 7u;
        const auto bit = 1u << i;
        const bool live = (active_ & bit) != 0;
        if (!phase && !live) continue;
        POINTER_FLAGS flags = POINTER_FLAG_UPDATE | kContact;
        if (phase) {
            const auto& point = frame.points[index++];
            if (!live) {
                if (phase != TR_WIRE_TOUCH_BEGAN) continue;
                positions[i] = touchPosition(bounds, origin, point.x, point.y);
                flags = POINTER_FLAG_DOWN | kContact;
                next |= bit;
            } else if (phase == TR_WIRE_TOUCH_ENDED || phase == TR_WIRE_TOUCH_CANCELLED) {
                flags = phase == TR_WIRE_TOUCH_ENDED ? POINTER_FLAG_UP : kCancel;
                next &= ~bit;
            } else if (phase == TR_WIRE_TOUCH_MOVED) {
                positions[i] = touchPosition(bounds, origin, point.x, point.y);
            }
        }
        setContact(contacts[count++], i, positions[i], flags);
    }
    if (!count) return;
    if (!syntheticPointerApi().inject(device_, contacts, count)) {
        destroyLocked();
        if (notify_) notify_(capabilityLocked());
        return;
    }
    positions_ = positions;
    active_ = next;
    if (!active_) {
        SetThreadpoolTimer(timer_, nullptr, 0, 0);
    } else {
        deadline_ = GetTickCount64() + kTimeoutMs;
        arm(kHoldUpdateMs);
    }
}
}
