#pragma once
#include "CoreTypes.h"
#include <shellapi.h>

namespace alttabc
{
class TrayIcon
{
public:
    bool Initialize(HWND controller);
    void Shutdown();
    void ReRegister();
    void SetInputEnabled(bool enabled);
    void SetNativeTitleRenameEnabled(bool enabled) noexcept;
    void SetStartupTaskState(bool available, bool checked, bool enabled) noexcept;
    bool HandleCallback(LPARAM eventCode);
private:
    bool Add();
    void ShowMenu();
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
