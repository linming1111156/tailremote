#pragma once
#include <windows.h>

namespace tv {
using CreateSyntheticPointerDeviceFn = HANDLE(WINAPI*)(POINTER_INPUT_TYPE, ULONG, ULONG);
using InjectSyntheticPointerInputFn = BOOL(WINAPI*)(HANDLE, const POINTER_TYPE_INFO*, UINT32);
using DestroySyntheticPointerDeviceFn = void(WINAPI*)(HANDLE);

inline constexpr ULONG kPointerFeedbackDefault = 1u;

struct SyntheticPointerApi {
    CreateSyntheticPointerDeviceFn create = nullptr;
    InjectSyntheticPointerInputFn inject = nullptr;
    DestroySyntheticPointerDeviceFn destroy = nullptr;
    bool available = false;
};

inline const SyntheticPointerApi& syntheticPointerApi() {
    static const SyntheticPointerApi api = [] {
        SyntheticPointerApi f;
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        f.create = reinterpret_cast<CreateSyntheticPointerDeviceFn>(
            GetProcAddress(user32, "CreateSyntheticPointerDevice"));
        f.inject = reinterpret_cast<InjectSyntheticPointerInputFn>(
            GetProcAddress(user32, "InjectSyntheticPointerInput"));
        f.destroy = reinterpret_cast<DestroySyntheticPointerDeviceFn>(
            GetProcAddress(user32, "DestroySyntheticPointerDevice"));
        f.available = f.create && f.inject && f.destroy;
        return f;
    }();
    return api;
}
}
