#include "TrayIcon.h"
#include "Diagnostics.h"
#include "RestartProcess.h"
#include "UniqueHandles.h"
#include <algorithm>
#include <objbase.h>
#include <gdiplus.h>
#include <shellapi.h>

namespace alttabc
{
namespace
{
constexpr UINT kToggleInput = 201;
constexpr UINT kRestart = 202;
constexpr UINT kToggleNativeTitleRename = 203;
constexpr UINT kRestartElevated = 204;
constexpr UINT kToggleStartupTask = 205;
constexpr UINT kExit = 200;
constexpr GUID kTrayGuid = { 0x991d3cb4, 0xad25, 0x4f4d, { 0x84, 0xe1, 0x1d, 0x69, 0xb0, 0x62, 0x41, 0xec } };

void AddRoundedRectangle(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& rect, Gdiplus::REAL radius)
{
    const Gdiplus::REAL diameter = radius * 2.0F;
    path.AddArc(rect.X, rect.Y, diameter, diameter, 180.0F, 90.0F);
    path.AddArc(rect.GetRight() - diameter, rect.Y, diameter, diameter, 270.0F, 90.0F);
    path.AddArc(rect.GetRight() - diameter, rect.GetBottom() - diameter, diameter, diameter, 0.0F, 90.0F);
    path.AddArc(rect.X, rect.GetBottom() - diameter, diameter, diameter, 90.0F, 90.0F);
    path.CloseFigure();
}

HICON CreatePausedTrayIcon()
{
    constexpr INT size = 32;
    Gdiplus::Bitmap bitmap(size, size, PixelFormat32bppARGB);
    if (bitmap.GetLastStatus() != Gdiplus::Ok) return nullptr;

    Gdiplus::Graphics graphics(&bitmap);
    if (graphics.GetLastStatus() != Gdiplus::Ok) return nullptr;
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    graphics.Clear(Gdiplus::Color(0, 0, 0, 0));

    Gdiplus::GraphicsPath rearWindow;
    AddRoundedRectangle(rearWindow, Gdiplus::RectF(2.5F, 3.5F, 21.0F, 16.5F), 3.2F);
    Gdiplus::Pen rearPen(Gdiplus::Color(190, 112, 112, 112), 2.4F);
    rearPen.SetLineJoin(Gdiplus::LineJoinRound);
    graphics.DrawPath(&rearPen, &rearWindow);

    Gdiplus::GraphicsPath frontWindow;
    AddRoundedRectangle(frontWindow, Gdiplus::RectF(3.0F, 4.0F, 28.0F, 25.0F), 5.0F);
    Gdiplus::SolidBrush frontBrush(Gdiplus::Color(255, 112, 112, 112));
    graphics.FillPath(&frontBrush, &frontWindow);
    Gdiplus::Pen frontPen(Gdiplus::Color(210, 255, 255, 255), 1.2F);
    frontPen.SetLineJoin(Gdiplus::LineJoinRound);
    graphics.DrawPath(&frontPen, &frontWindow);

    Gdiplus::Pen glyphPen(Gdiplus::Color(255, 255, 255, 255), 3.2F);
    glyphPen.SetStartCap(Gdiplus::LineCapRound);
    glyphPen.SetEndCap(Gdiplus::LineCapRound);
    glyphPen.SetLineJoin(Gdiplus::LineJoinRound);

    graphics.DrawLine(&glyphPen, 12.0F, 11.0F, 12.0F, 24.5F);
    graphics.DrawLine(&glyphPen, 22.0F, 11.0F, 22.0F, 24.5F);

    HICON icon{};
    return bitmap.GetHICON(&icon) == Gdiplus::Ok ? icon : nullptr;
}

class TrayMenuOwnerSession
{
public:
    explicit TrayMenuOwnerSession(HWND owner) : owner_(owner)
    {
        const int x = GetSystemMetrics(SM_XVIRTUALSCREEN) - 2;
        const int y = GetSystemMetrics(SM_YVIRTUALSCREEN) - 2;
        shown_ = SetWindowPos(owner_, HWND_TOPMOST, x, y, 1, 1,
                              SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE;
        foreground_ = shown_ && SetForegroundWindow(owner_) != FALSE;
    }

    ~TrayMenuOwnerSession()
    {
        if (shown_) {
            SetWindowPos(owner_, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_HIDEWINDOW);
        }
    }

    TrayMenuOwnerSession(const TrayMenuOwnerSession&) = delete;
    TrayMenuOwnerSession& operator=(const TrayMenuOwnerSession&) = delete;

    [[nodiscard]] bool Ready() const noexcept { return foreground_; }

private:
    HWND owner_{};
    bool shown_{};
    bool foreground_{};
};

TPMPARAMS* BuildExclusionAtPoint(POINT point, TPMPARAMS& parameters)
{
    const HWND hit = WindowFromPoint(point);
    const HWND root = hit ? GetAncestor(hit, GA_ROOT) : nullptr;
    if (!root || root == GetDesktopWindow() || !IsWindowVisible(root)) return nullptr;

    RECT bounds{};
    if (!GetWindowRect(root, &bounds) || !PtInRect(&bounds, point)) return nullptr;
    parameters.cbSize = sizeof(parameters);
    parameters.rcExclude = bounds;
    return &parameters;
}
}

void TrayIcon::Initialize(HWND controller)
{
    controller_ = controller;
    activeIcon_ = reinterpret_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    pausedIcon_ = CreatePausedTrayIcon();

    data_ = {};
    data_.cbSize = sizeof(data_);
    data_.hWnd = controller;
    data_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_GUID | NIF_SHOWTIP;
    data_.guidItem = kTrayGuid;
    data_.uCallbackMessage = WM_APP_TRAY;
    UpdateAppearance();
    RegisterIcon(GetTickCount64());
}

void TrayIcon::RegisterIcon(ULONGLONG now)
{
    // At sign-in Explorer may still be creating the notification area.
    // The controller heartbeat retries without blocking the message loop.
    if (notify_(NIM_ADD, &data_)) {
        data_.uVersion = NOTIFYICON_VERSION_4;
        if (notify_(NIM_SETVERSION, &data_)) {
            if (retryAt_) Diagnostics::Log(L"tray", L"registration recovered");
            retryAt_ = 0;
            retryDelayMs_ = 0;
            return;
        }
        notify_(NIM_DELETE, &data_);
    }

    if (!retryAt_) Diagnostics::Log(L"tray", L"registration failed; retry scheduled");
    retryDelayMs_ = retryDelayMs_ ? std::min(retryDelayMs_ * 2, 15000u) : 1000u;
    retryAt_ = now + retryDelayMs_;
}

void TrayIcon::RetryIfDue(ULONGLONG now)
{
    if (retryAt_ && now >= retryAt_) RegisterIcon(now);
}

void TrayIcon::Shutdown()
{
    retryAt_ = 0;
    retryDelayMs_ = 0;
    if (controller_) notify_(NIM_DELETE, &data_);
    controller_ = nullptr;
    data_.hIcon = nullptr;
    if (activeIcon_) { DestroyIcon(activeIcon_); activeIcon_ = nullptr; }
    if (pausedIcon_) { DestroyIcon(pausedIcon_); pausedIcon_ = nullptr; }
}

void TrayIcon::ReRegister()
{
    if (!controller_) return;
    notify_(NIM_DELETE, &data_);
    RegisterIcon(GetTickCount64());
}

void TrayIcon::UpdateAppearance()
{
    data_.hIcon = !inputEnabled_ && pausedIcon_ ? pausedIcon_ : activeIcon_;
    if (!data_.hIcon) data_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(data_.szTip, inputEnabled_ ? L"AltTabC（実行中）" : L"AltTabC（一時停止中）");
}

void TrayIcon::SetInputEnabled(bool enabled)
{
    inputEnabled_ = enabled;
    if (!controller_) return;
    UpdateAppearance();
    if (retryAt_) return;
    NOTIFYICONDATAW update = data_;
    update.uFlags = NIF_ICON | NIF_TIP | NIF_GUID | NIF_SHOWTIP;
    if (!notify_(NIM_MODIFY, &update)) ReRegister();
}

void TrayIcon::SetNativeTitleRenameEnabled(bool enabled) noexcept
{
    nativeTitleRenameEnabled_ = enabled;
}

void TrayIcon::SetStartupTaskState(bool available, bool checked, bool enabled) noexcept
{
    startupTaskAvailable_ = available;
    startupTaskEnabled_ = checked;
    startupTaskCommandEnabled_ = enabled;
}

bool TrayIcon::HandleCallback(LPARAM eventCode)
{
    const UINT event = LOWORD(eventCode);
    if (event == WM_CONTEXTMENU || event == WM_RBUTTONUP) { ShowMenu(); return true; }
    return false;
}

void TrayIcon::ShowMenu()
{
    if (menuShowing_) return;
    menuShowing_ = true;
    struct MenuShowingScope
    {
        bool& showing;
        ~MenuShowingScope() { showing = false; }
    } menuShowingScope{ menuShowing_ };

    UniqueMenu menu(CreatePopupMenu());
    if (!menu.get()) return;
    AppendMenuW(menu.get(), MF_STRING, kToggleInput,
                inputEnabled_ ? L"AltTabCを一時停止" : L"AltTabCを再開");
    AppendMenuW(menu.get(), MF_STRING | (nativeTitleRenameEnabled_ ? MF_CHECKED : MF_UNCHECKED),
                kToggleNativeTitleRename, L"名前変更を他のアプリにも反映");
    AppendMenuW(menu.get(), MF_STRING, kRestart, L"再起動");
    if (!CurrentProcessIsElevated())
        AppendMenuW(menu.get(), MF_STRING, kRestartElevated, L"管理者として再起動");
    if (startupTaskAvailable_) {
        UINT flags = MF_STRING | (startupTaskEnabled_ ? MF_CHECKED : MF_UNCHECKED);
        if (!startupTaskCommandEnabled_) flags |= MF_GRAYED;
        AppendMenuW(menu.get(), flags, kToggleStartupTask,
                    L"サインイン時に管理者として起動");
    }
    AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu.get(), MF_STRING, kExit, L"終了");
    POINT point{};
    if (!GetCursorPos(&point)) return;

    TrayMenuOwnerSession ownerSession(controller_);
    if (!ownerSession.Ready()) return;

    TPMPARAMS positioning{};
    const UINT command = TrackPopupMenuEx(menu.get(),
                                           TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_WORKAREA,
                                           point.x, point.y, controller_,
                                           BuildExclusionAtPoint(point, positioning));
    PostMessageW(controller_, WM_NULL, 0, 0);
    notify_(NIM_SETFOCUS, &data_);
    if (command == kToggleInput) PostMessageW(controller_, WM_APP_TOGGLE_INPUT, 0, 0);
    else if (command == kToggleNativeTitleRename)
        PostMessageW(controller_, WM_APP_TOGGLE_NATIVE_TITLE_RENAME, 0, 0);
    else if (command == kRestart) PostMessageW(controller_, WM_APP_RESTART, 0, 0);
    else if (command == kRestartElevated)
        PostMessageW(controller_, WM_APP_RESTART_ELEVATED, 0, 0);
    else if (command == kToggleStartupTask)
        PostMessageW(controller_, WM_APP_TOGGLE_STARTUP_TASK, 0, 0);
    else if (command == kExit) PostMessageW(controller_, WM_CLOSE, 0, 0);
}
}
