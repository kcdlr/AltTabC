#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace alttabc
{
enum class SwitcherMode { Closed, Cycling, ContextMenu, Sticky, Stopping };

struct WindowToken
{
    HWND hwnd{};
    std::uint64_t incarnation{};
    DWORD processId{};
    DWORD threadId{};
    std::optional<FILETIME> processCreationTime;
};

inline bool operator==(const WindowToken& left, const WindowToken& right) noexcept
{
    return left.hwnd == right.hwnd && left.incarnation == right.incarnation &&
           left.processId == right.processId && left.threadId == right.threadId;
}

inline bool FingerprintsCompatible(const WindowToken& left, const WindowToken& right) noexcept
{
    return !left.processCreationTime || !right.processCreationTime ||
           CompareFileTime(&*left.processCreationTime, &*right.processCreationTime) == 0;
}

struct WindowItem
{
    WindowToken token;
    std::wstring title;
    bool topMost{};
};

struct OverlaySnapshot
{
    std::vector<WindowItem> items;
    std::size_t selected{};
};

enum class HookAction : LPARAM
{
    CycleForward = 1,
    CycleBackward,
    AltStateChanged,
    Escape,
    Enter
};

enum class MenuCommand : LPARAM
{
    Rename = 1,
    ResetName,
    Defer,
    StoreToTray,
    ToggleTopMost,
    Close,
    ToggleMute
};

struct HookEvent
{
    HookAction action{};
    unsigned altMask{};
    bool pointerActive{};
    DWORD timestamp{};
};

[[nodiscard]] constexpr LPARAM PackHookEvent(HookAction action, unsigned altMask,
                                             DWORD timestamp, bool pointerActive = false) noexcept
{
    const auto value = static_cast<std::uint64_t>(static_cast<LPARAM>(action)) |
        (static_cast<std::uint64_t>(altMask & 0x3u) << 8) |
        (static_cast<std::uint64_t>(pointerActive) << 10) |
        (static_cast<std::uint64_t>(timestamp) << 16);
    return static_cast<LPARAM>(value);
}

[[nodiscard]] constexpr HookEvent UnpackHookEvent(LPARAM payload) noexcept
{
    const auto value = static_cast<std::uint64_t>(payload);
    return { static_cast<HookAction>(value & 0xffu),
             static_cast<unsigned>((value >> 8) & 0x3u),
             ((value >> 10) & 0x1u) != 0,
             static_cast<DWORD>((value >> 16) & 0xffffffffu) };
}

static_assert(sizeof(WPARAM) >= sizeof(std::uint64_t), "AltTabC requires an x64 build");

[[nodiscard]] constexpr WPARAM PackMenuPointerX(LONG x) noexcept
{
    return static_cast<WPARAM>(static_cast<std::uint32_t>(x));
}

[[nodiscard]] constexpr LONG UnpackMenuPointerX(WPARAM payload) noexcept
{
    return static_cast<LONG>(static_cast<std::int32_t>(static_cast<std::uint64_t>(payload) &
                                                       0xffffffffu));
}

[[nodiscard]] constexpr LPARAM PackMenuPointerY(LONG y) noexcept
{
    return static_cast<LPARAM>(y);
}

[[nodiscard]] constexpr LONG UnpackMenuPointerY(LPARAM payload) noexcept
{
    return static_cast<LONG>(payload);
}

constexpr UINT WM_APP_INPUT = WM_APP + 1;
constexpr UINT WM_APP_WINDOW_EVENT = WM_APP + 2;
constexpr UINT WM_APP_METADATA = WM_APP + 3;
constexpr UINT WM_APP_HOOK_FAILED = WM_APP + 4;
constexpr UINT WM_APP_TRAY = WM_APP + 5;
constexpr UINT WM_APP_STOP_HOOK = WM_APP + 6;
constexpr UINT WM_APP_TOGGLE_INPUT = WM_APP + 7;
constexpr UINT WM_APP_TRAY_WINDOW = WM_APP + 8;
constexpr UINT WM_APP_CANCEL_MENU = WM_APP + 9;
constexpr UINT WM_APP_MENU_COMMAND = WM_APP + 10;
constexpr UINT WM_APP_MENU_POINTER = WM_APP + 11;
constexpr UINT WM_APP_ACTIVATION_COMPLETE = WM_APP + 12;
constexpr UINT WM_APP_RESTART = WM_APP + 13;
constexpr UINT WM_APP_UPDATE_MOUSE_HOOK = WM_APP + 14;
constexpr UINT WM_APP_OVERLAY_POINTER = WM_APP + 15;
constexpr UINT WM_APP_TOGGLE_NATIVE_TITLE_RENAME = WM_APP + 16;
constexpr UINT WM_APP_CHAR_JUMP = WM_APP + 17;
constexpr UINT WM_APP_RESTART_ELEVATED = WM_APP + 18;
constexpr UINT WM_APP_TOGGLE_STARTUP_TASK = WM_APP + 19;
constexpr UINT WM_APP_STARTUP_TASK_COMPLETE = WM_APP + 20;
constexpr UINT WM_APP_ARROW_LEFT = WM_APP + 21;
constexpr UINT WM_APP_ARROW_RIGHT = WM_APP + 22;
constexpr UINT WM_APP_ARROW_UP = WM_APP + 23;
constexpr UINT WM_APP_ARROW_DOWN = WM_APP + 24;
constexpr UINT WM_APP_MENU_KEY = WM_APP + 25;
constexpr UINT_PTR TIMER_HEARTBEAT = 1;
constexpr UINT_PTR TIMER_FEEDBACK = 2;
constexpr UINT_PTR TIMER_TRAY_WINDOWS = 3;
constexpr UINT_PTR TIMER_ACTIVATION_DEADLINE = 4;
constexpr UINT_PTR TIMER_THUMBNAIL_RETRY = 5;
constexpr UINT_PTR TIMER_ACTIVATION_WORKER_RECOVERY = 6;
}
