#include "rtc/Session.h"
#include <winsock2.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

static std::vector<std::vector<uint8_t>> downlink;
static int failBinarySends = 0;
extern "C" int fixtureSendBinary(tailrtc_t*, const uint8_t* data, size_t size) {
    if (failBinarySends > 0) {
        --failBinarySends;
        return -3;
    }
    downlink.emplace_back(data, data + size);
    return 0;
}

namespace tv {
struct SessionBitrateTestAccess {
    static void open(Session& s, const char* label) { Session::onDataChannelOpenCb(&s, label); }
    static void receive(Session& s, const uint8_t* data, size_t size) {
        Session::onDataChannelMessageCb(&s, data, size);
    }
    static void drain(Session& s) { Session::onDataChannelDrainCb(&s); }
    static void disconnect(Session& s) { Session::onDisconnectedCb(&s); }
    static Input& input(Session& s) { return s.input_; }
};
}

namespace {
struct Event {
    UINT message;
    POINTER_INFO pointer;
};
std::vector<Event> events;

void check(bool ok, const char* condition, int line) {
    if (ok) return;
    std::fprintf(stderr, "FAIL line %d %s\n", line, condition);
    for (const auto& e : events) {
        const auto& p = e.pointer;
        std::fprintf(stderr, "msg=%x id=%u frame=%u flags=%x x=%ld y=%ld\n",
                     e.message, p.pointerId, p.frameId, p.pointerFlags,
                     p.ptPixelLocation.x, p.ptPixelLocation.y);
    }
    std::exit(1);
}
#define CHECK(c) check((c), #c, __LINE__)

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_POINTERDOWN || msg == WM_POINTERUPDATE || msg == WM_POINTERUP) {
        POINTER_TOUCH_INFO info{};
        if (GetPointerTouchInfo(GET_POINTERID_WPARAM(wp), &info)) {
            events.push_back({msg, info.pointerInfo});
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void pump(DWORD ms) {
    const auto end = GetTickCount64() + ms;
    do {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(2);
    } while (GetTickCount64() < end);
}

size_t count(UINT message, POINTER_FLAGS flags = 0) {
    return std::count_if(events.begin(), events.end(), [&](const Event& e) {
        return e.message == message && (e.pointer.pointerFlags & flags) == flags;
    });
}

void exercise() {
    const RECT secondary{-1600, -900, 0, 0};
    const POINT origin{-1920, -1080};
    const auto first = tv::touchPosition(secondary, origin, 0, 0);
    const auto last = tv::touchPosition(secondary, origin, 65535, 65535);
    CHECK(first.x == 320 && first.y == 180 && last.x == 1919 && last.y == 1079);

    tv::Rtc rtc;
    tv::Display display{};
    display.id = "touch";
    display.bounds = {100, 100, 500, 500};
    tv::Session session(rtc, display, 60, 25000000);
    CHECK(session.valid());
    auto& input = tv::SessionBitrateTestAccess::input(session);
    tv::SessionBitrateTestAccess::open(session, "mouse");
    CHECK(downlink.empty());
    tv::SessionBitrateTestAccess::open(session, "input");
    auto epoch = session.touchCapability().epoch;
    CHECK(epoch != 0 && downlink.size() == 1);
    CHECK(downlink.back() == std::vector<uint8_t>({0x19, 1, epoch}));
    downlink.clear();
    auto send = [&](uint16_t seq, uint32_t phases, uint16_t x = 16384, uint16_t y = 16384) {
        tr_wire_input_t frame{};
        frame.op = TR_WIRE_OP_TOUCH;
        auto& t = frame.u.touch;
        t.epoch = epoch;
        t.seq = seq;
        t.phases = phases;
        t.points[0] = {x, y};
        t.points[1] = {49152, 49152};
        for (int i = 2; i < 10; ++i) {
            t.points[i] = {uint16_t(8000 + 14000 * (i % 4)), uint16_t(8000 + 14000 * (i / 4))};
        }
        uint8_t bytes[48];
        size_t len = 0;
        CHECK(tr_wire_encode_input(&frame, bytes, sizeof(bytes), &len));
        tv::SessionBitrateTestAccess::receive(session, bytes, len);
        pump(40);
        CHECK(session.touchCapability().enabled);
    };

    send(65534, 1);
    send(65535, 2, 32768, 40000);
    CHECK(count(WM_POINTERDOWN, POINTER_FLAG_INCONTACT) == 1);
    CHECK(events.front().pointer.ptPixelLocation.x == 200);
    CHECK(count(WM_POINTERUPDATE, POINTER_FLAG_INCONTACT) > 0);
    CHECK(events.back().pointer.pointerId == events.front().pointer.pointerId);
    CHECK(events.back().pointer.ptPixelLocation.x == 300 && events.back().pointer.ptPixelLocation.y == 344);
    send(65535, 3);
    send(65534, 3);
    CHECK(count(WM_POINTERUP) == 0);
    send(0, 3);
    CHECK(count(WM_POINTERUP) == 1);

    events.clear();
    constexpr unsigned high = 1u << 27;
    send(1, 1 | high);
    send(2, 2 * high, 54000, 53000);
    CHECK(count(WM_POINTERDOWN) == 2);
    CHECK(events[0].pointer.frameId == events[1].pointer.frameId);
    CHECK(events[0].pointer.pointerId != events[1].pointer.pointerId);
    CHECK(count(WM_POINTERUPDATE, POINTER_FLAG_INCONTACT) >= 2);
    send(3, 0);
    CHECK(count(WM_POINTERUP) == 2);
    events.clear();
    send(4, high);
    send(5, 4 * high);
    CHECK(count(WM_POINTERDOWN) == 1 && count(WM_POINTERUP) == 1);

    events.clear();
    send(6, 1);
    pump(1250);
    CHECK(count(WM_POINTERDOWN) == 1 && count(WM_POINTERUP) == 0);
    pump(450);
    CHECK(count(WM_POINTERUP) == 1);
    events.clear();
    send(7, 3);
    CHECK(count(WM_POINTERDOWN) == 0 && count(WM_POINTERUP) == 0);
    send(8, 3 | (1u << 3));
    pump(220);
    CHECK(count(WM_POINTERDOWN, POINTER_FLAG_INCONTACT) == 1);
    CHECK(events.back().pointer.ptPixelLocation.x == 399 && events.back().pointer.ptPixelLocation.y == 399);
    send(9, 3u << 3);
    CHECK(count(WM_POINTERUP) == 1);
    events.clear();
    send(10, 1);
    failBinarySends = 2;
    input.setBounds({110, 110, 490, 490});
    input.setBounds({120, 120, 480, 480});
    pump(50);
    CHECK(count(WM_POINTERDOWN) == 1 && count(WM_POINTERUP) == 1);
    const auto next = session.touchCapability().epoch;
    CHECK(next != epoch && next != 0 && downlink.empty());
    tv::SessionBitrateTestAccess::drain(session);
    CHECK(downlink.size() == 1);
    CHECK(downlink.back() == std::vector<uint8_t>({0x19, 1, next}));
    events.clear();
    send(11, 1);
    send(12, 2);
    CHECK(count(WM_POINTERDOWN) == 0);
    epoch = next;
    constexpr unsigned all = 0x09249249u;
    send(65532, 1);
    send(65533, 2, 31000, 16000);
    CHECK(count(WM_POINTERDOWN) == 1);
    send(65534, all + 1, 24000, 16000);
    send(65535, all * 2, 23500, 17500);
    send(0, 0);
    CHECK(count(WM_POINTERDOWN) == 10);
    CHECK(count(WM_POINTERUP) == 10);
    events.clear();
    send(1, 1);
    send(2, 2, 32768, 40000);
    CHECK(count(WM_POINTERDOWN) == 1);
    tv::SessionBitrateTestAccess::disconnect(session);
    pump(50);
    CHECK(count(WM_POINTERUP) == 1);
    CHECK(!session.touchCapability().enabled);
}
}

int main() {
    WSADATA wsa{};
    CHECK(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    SetProcessDPIAware();
    WNDCLASSW wc{};
    wc.lpfnWndProc = windowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"TailRemoteTouchTest";
    CHECK(RegisterClassW(&wc) != 0);
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"TailRemote Touch Test",
        WS_POPUP | WS_VISIBLE, 100, 100, 400, 400, nullptr, nullptr, wc.hInstance, nullptr);
    CHECK(hwnd != nullptr);
    SetForegroundWindow(hwnd);
    pump(60);
    exercise();
    DestroyWindow(hwnd);
    WSACleanup();
    std::puts("PASS Windows PT_TOUCH");
}
