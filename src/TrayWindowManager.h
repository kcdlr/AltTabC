#pragma once
#include "CoreTypes.h"
#include "RecoveryState.h"
#include "TrayVisibilityPolicy.h"
#include <shellapi.h>
#include <span>
#include <string>
#include <unordered_map>

namespace alttabc
{
class WindowCatalog;
struct TrayWindowManagerTestAccess;

struct TrayUpdate
{
    bool changed{};
    std::optional<WindowToken> activation;
};

enum class TrayShutdownMode
{
    RestoreWindows,
    PreserveStoredWindows,
};

class TrayWindowManager
{
public:
    explicit TrayWindowManager(WindowCatalog& catalog) : catalog_(catalog) {}
    bool Initialize(HWND controller);
    void Shutdown(TrayShutdownMode mode = TrayShutdownMode::RestoreWindows);
    bool Store(const WindowToken& token, const std::wstring& title);
    [[nodiscard]] std::vector<RecoveryTrayWindow> CaptureRecoveryState() const;
    std::size_t RestoreRecoveryState(std::span<const RecoveryTrayWindow> windows);
    [[nodiscard]] TrayUpdate HandleCallback(WPARAM wParam, LPARAM lParam);
    [[nodiscard]] TrayUpdate ReRegister();
    [[nodiscard]] TrayUpdate Monitor();

private:
    friend struct TrayWindowManagerTestAccess;
    struct Entry
    {
        WindowToken token;
        UINT id{};
        std::wstring title;
        HICON icon{};
        bool iconRegistered{};
        bool version4{};
        TrayVisibilityState state{ TrayVisibilityState::Hiding };
        bool activateAfterRestore{};
        ULONGLONG requestedAt{};
    };

    static HICON LoadWindowIcon(HWND hwnd);
    bool IsCurrent(const WindowToken& token) const;
    UINT NextId();
    bool AddIcon(Entry& entry);
    void RemoveIcon(Entry& entry);
    bool Restore(HWND hwnd, bool activate);
    void Forget(HWND hwnd, bool removeIcon);
    bool ShowMenu(HWND hwnd, POINT screenPoint);
    void RequestShowAndForget(HWND hwnd, bool removeIcon);
    void RequestRecoveryShow(HWND hwnd);
    void UpdateTimer();

    HWND controller_{};
    UINT nextId_{ 1 };
    std::unordered_map<HWND, Entry> entries_;
    std::unordered_map<UINT, HWND> ids_;
    WindowCatalog& catalog_;
};
}
