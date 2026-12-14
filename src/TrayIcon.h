#pragma once
#include "CoreTypes.h"
#include <shellapi.h>

namespace alttabc
{
class TrayIcon
{
public:
    explicit TrayIcon(decltype(&Shell_NotifyIconW) notify = &Shell_NotifyIconW)
        : notify_(notify) {}
    void Initialize(HWND controller);
    void RetryIfDue(ULONGLONG now);
    void Shutdown();
    void ReRegister();
    void SetInputEnabled(bool enabled);
    void SetNativeTitleRenameEnabled(bool enabled) noexcept;
    void SetStartupTaskState(bool available, bool checked, bool enabled) noexcept;
    bool HandleCallback(LPARAM eventCode);
private:
    void UpdateAppearance();
    void RegisterIcon(ULONGLONG now);
    void ShowMenu();
    decltype(&Shell_NotifyIconW) notify_;
    ULONGLONG retryAt_{};
    UINT retryDelayMs_{};
    HWND controller_{};
    NOTIFYICONDATAW data_{};
    HICON activeIcon_{};
    HICON pausedIcon_{};
    bool inputEnabled_{ true };
    bool nativeTitleRenameEnabled_{};
    bool startupTaskEnabled_{};
    bool startupTaskAvailable_{};
    bool startupTaskCommandEnabled_{ true };
    bool menuShowing_{};
};
}
