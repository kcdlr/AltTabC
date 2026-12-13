#include "VolumeDialog.h"
#include <commctrl.h>
#include <algorithm>
#include <format>

namespace alttabc
{
namespace
{
constexpr wchar_t kVolumeClass[] = L"AltTabC.VolumeDialog";
constexpr int kSliderId = 1001;

struct VolumeDialogState
{
    WindowAudio& audio;
    HWND slider{};
    HWND percent{};
    HWND hint{};
};

LRESULT CALLBACK VolumeProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* state = reinterpret_cast<VolumeDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        state = static_cast<VolumeDialogState*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return state != nullptr;
    }
    switch (message) {
    case WM_HSCROLL:
        if (state && reinterpret_cast<HWND>(lParam) == state->slider) {
            const int percent = static_cast<int>(SendMessageW(state->slider, TBM_GETPOS, 0, 0));
            const auto result = state->audio.SetVolume(percent);
            const auto text = std::format(L"{}%", percent);
            SetWindowTextW(state->percent, text.c_str());
            if (FAILED(result.error) || !result.changed) {
                SetWindowTextW(state->hint, result.changed
                    ? L"一部の音声セッションを変更できませんでした。"
                    : L"音量を変更できません。画面を閉じて開き直してください。");
                if (!result.changed) EnableWindow(state->slider, FALSE);
            } else {
                SetWindowTextW(state->hint, L"変更は即時反映されます。Escで閉じる");
            }
            return 0;
        }
        break;
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}
}

bool ShowVolumeDialog(HWND owner, const std::wstring& title, WindowAudio& audio)
{
    const auto initial = audio.ReadState();
    if (!initial.sessionCount) return false;
    INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_BAR_CLASSES };
    if (!InitCommonControlsEx(&controls)) return false;
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = VolumeProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kVolumeClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    const UINT dpi = owner ? GetDpiForWindow(owner) : 96;
    const auto scale = [dpi](int value) { return MulDiv(value, static_cast<int>(dpi ? dpi : 96), 96); };
    RECT ownerRect{};
    if (!GetWindowRect(owner, &ownerRect))
        ownerRect = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    MONITORINFO monitor{ sizeof(monitor) };
    GetMonitorInfoW(MonitorFromRect(&ownerRect, MONITOR_DEFAULTTONEAREST), &monitor);
    RECT bounds{ 0, 0, scale(420), scale(205) };
    constexpr DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    constexpr DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_CONTROLPARENT;
    AdjustWindowRectExForDpi(&bounds, style, FALSE, exStyle, dpi ? dpi : 96);
    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    const int x = std::clamp(static_cast<int>(ownerRect.left + (ownerRect.right - ownerRect.left - width) / 2),
        static_cast<int>(monitor.rcWork.left), (std::max)(static_cast<int>(monitor.rcWork.left),
        static_cast<int>(monitor.rcWork.right) - width));
    const int y = std::clamp(static_cast<int>(ownerRect.top + (ownerRect.bottom - ownerRect.top - height) / 2),
        static_cast<int>(monitor.rcWork.top), (std::max)(static_cast<int>(monitor.rcWork.top),
        static_cast<int>(monitor.rcWork.bottom) - height));
    VolumeDialogState state{ audio };
    HWND window = CreateWindowExW(exStyle, kVolumeClass, L"アプリの音量", style,
        x, y, width, height, owner, nullptr, instance, &state);
    if (!window) return false;

    const auto control = [&](const wchar_t* className, const wchar_t* text, DWORD flags,
                              int left, int top, int w, int h, int id = 0) {
        return CreateWindowExW(0, className, text, WS_CHILD | WS_VISIBLE | flags,
            scale(left), scale(top), scale(w), scale(h), window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
    };
    const HWND name = control(L"STATIC", title.c_str(), SS_ENDELLIPSIS | SS_NOPREFIX, 20, 16, 380, 22);
    state.percent = control(L"STATIC", std::format(L"{}%", initial.volumePercent).c_str(), SS_CENTER, 20, 46, 380, 24);
    state.slider = control(TRACKBAR_CLASSW, L"音量", WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 20, 76, 380, 36, kSliderId);
    const HWND minimum = control(L"STATIC", L"0%", 0, 24, 110, 50, 18);
    const HWND maximum = control(L"STATIC", L"100%", SS_RIGHT, 346, 110, 50, 18);
    state.hint = control(L"STATIC", initial.mixedVolume
        ? L"音量が混在しています。操作すると同じ音量に揃います。"
        : L"変更は即時反映されます。Escで閉じる", SS_NOPREFIX, 20, 134, 380, 32);
    const HWND close = control(L"BUTTON", L"閉じる", WS_TABSTOP | BS_DEFPUSHBUTTON, 300, 168, 100, 28, IDOK);
    if (!name || !state.percent || !state.slider || !minimum || !maximum || !state.hint || !close) {
        DestroyWindow(window);
        return false;
    }
    HFONT font = CreateFontW(-scale(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Yu Gothic UI");
    for (HWND child : { name, state.percent, state.slider, minimum, maximum, state.hint, close })
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font ? font : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    SendMessageW(state.slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    SendMessageW(state.slider, TBM_SETLINESIZE, 0, 1);
    SendMessageW(state.slider, TBM_SETPAGESIZE, 0, 10);
    SendMessageW(state.slider, TBM_SETPOS, TRUE, initial.volumePercent);

    const bool ownerWasEnabled = owner && IsWindowEnabled(owner);
    if (ownerWasEnabled) EnableWindow(owner, FALSE);
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(state.slider);
    bool repostQuit = false;
    int quitCode = 0;
    MSG message{};
    while (IsWindow(window)) {
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result <= 0) {
            if (result == 0) { repostQuit = true; quitCode = static_cast<int>(message.wParam); }
            break;
        }
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (IsWindow(window)) DestroyWindow(window);
    if (ownerWasEnabled && IsWindow(owner)) EnableWindow(owner, TRUE);
    if (font) DeleteObject(font);
    if (repostQuit) PostQuitMessage(quitCode);
    return true;
}
}
