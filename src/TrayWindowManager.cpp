#include "TrayWindowManager.h"
#include "UniqueHandles.h"
#include "WindowCatalog.h"

#include <algorithm>
#include <vector>

namespace alttabc
{
namespace
{
constexpr UINT kRestoreCommand = 1;
constexpr ULONGLONG kVisibilityRequestTimeoutMs = 2000;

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
}

bool TrayWindowManager::Initialize(HWND controller)
{
    controller_ = controller;
    return controller_ && IsWindow(controller_);
}

void TrayWindowManager::Shutdown(TrayShutdownMode mode)
{
    if (!controller_) return;

    std::vector<HWND> windows;
    windows.reserve(entries_.size());
    for (const auto& [hwnd, entry] : entries_) {
        (void)entry;
        windows.push_back(hwnd);
    }

    for (const HWND hwnd : windows) {
        const auto found = entries_.find(hwnd);
        if (found == entries_.end()) continue;
        const bool preserve = mode == TrayShutdownMode::PreserveStoredWindows &&
                              found->second.state != TrayVisibilityState::Restoring;
        if (!preserve && IsCurrent(found->second.token)) ShowWindowAsync(hwnd, SW_SHOW);
        Forget(hwnd, true);
    }

    KillTimer(controller_, TIMER_TRAY_WINDOWS);
    controller_ = nullptr;
}

std::vector<RecoveryTrayWindow> TrayWindowManager::CaptureRecoveryState() const
{
    std::vector<RecoveryTrayWindow> result;
    result.reserve(entries_.size());
    for (const auto& [hwnd, entry] : entries_) {
        (void)hwnd;
        if (entry.state == TrayVisibilityState::Restoring || !IsCurrent(entry.token)) continue;
        result.push_back({ PersistWindowIdentity(entry.token), entry.title });
    }
    return result;
}

std::size_t TrayWindowManager::RestoreRecoveryState(
    std::span<const RecoveryTrayWindow> windows)
{
    if (!controller_) return 0;
    std::size_t restored{};
    for (const auto& saved : windows) {
        const auto token = catalog_.Reidentify(saved.identity);
        if (!token || entries_.contains(token->hwnd)) continue;
        if (IsWindowVisible(token->hwnd)) {
            if (Store(*token, saved.title)) ++restored;
            continue;
        }

        const UINT id = NextId();
        HICON icon = id ? LoadWindowIcon(token->hwnd) : nullptr;
        if (!id || !icon) {
            ShowWindowAsync(token->hwnd, SW_SHOW);
            continue;
        }
        Entry entry;
        entry.token = *token;
        entry.id = id;
        entry.title = saved.title;
        entry.icon = icon;
        entry.state = TrayVisibilityState::Stored;
        entry.requestedAt = GetTickCount64();
        const auto [found, inserted] = entries_.emplace(token->hwnd, std::move(entry));
        if (!inserted) {
            DestroyIcon(icon);
            continue;
        }
        ids_.emplace(id, token->hwnd);
        if (!AddIcon(found->second)) {
            ShowWindowAsync(token->hwnd, SW_SHOW);
            Forget(token->hwnd, false);
            continue;
        }
        ++restored;
    }
    UpdateTimer();
    return restored;
}

HICON TrayWindowManager::LoadWindowIcon(HWND hwnd)
{
    DWORD_PTR result{};
    HICON borrowed{};
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, 100, &result) && result)
        borrowed = reinterpret_cast<HICON>(result);
    if (!borrowed && SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL, 0, SMTO_ABORTIFHUNG, 100, &result) && result)
        borrowed = reinterpret_cast<HICON>(result);
    if (!borrowed && SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 100, &result) && result)
        borrowed = reinterpret_cast<HICON>(result);
    if (!borrowed) borrowed = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
    if (!borrowed) borrowed = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
    if (!borrowed) borrowed = LoadIconW(nullptr, IDI_APPLICATION);
    return borrowed ? CopyIcon(borrowed) : nullptr;
}

bool TrayWindowManager::IsCurrent(const WindowToken& token) const
{
    return catalog_.ValidateIdentity(token);
}

UINT TrayWindowManager::NextId()
{
    for (UINT attempts = 0; attempts < 0xFFFFu; ++attempts) {
        const UINT candidate = nextId_;
        nextId_ = nextId_ >= 0xFFFFu ? 1u : nextId_ + 1u;
        if (!ids_.contains(candidate)) return candidate;
    }
    return 0;
}

bool TrayWindowManager::AddIcon(Entry& entry)
{
    if (!controller_ || !entry.id || !entry.icon) return false;

    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = controller_;
    data.uID = entry.id;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    data.uCallbackMessage = WM_APP_TRAY_WINDOW;
    data.hIcon = entry.icon;
    const std::wstring tip = entry.title.empty() ? L"AltTabC 収納ウィンドウ" : entry.title;
    wcsncpy_s(data.szTip, tip.c_str(), _TRUNCATE);

    entry.iconRegistered = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    entry.version4 = false;
    if (!entry.iconRegistered) return false;

    data.uVersion = NOTIFYICON_VERSION_4;
    entry.version4 = Shell_NotifyIconW(NIM_SETVERSION, &data) != FALSE;
    return true;
}

void TrayWindowManager::RemoveIcon(Entry& entry)
{
    if (!entry.iconRegistered || !controller_) return;
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = controller_;
    data.uID = entry.id;
    Shell_NotifyIconW(NIM_DELETE, &data);
    entry.iconRegistered = false;
    entry.version4 = false;
}

bool TrayWindowManager::Store(const WindowToken& token, const std::wstring& title)
{
    if (!controller_ || !IsCurrent(token) || entries_.contains(token.hwnd)) return false;

    const UINT id = NextId();
    if (!id) return false;
    HICON icon = LoadWindowIcon(token.hwnd);
    if (!icon) return false;

    Entry entry;
    entry.token = token;
    entry.id = id;
    entry.title = title;
    entry.icon = icon;
    entry.requestedAt = GetTickCount64();

    const auto [found, inserted] = entries_.emplace(token.hwnd, std::move(entry));
    if (!inserted) {
        DestroyIcon(icon);
        return false;
    }
    ids_.emplace(id, token.hwnd);

    if (!AddIcon(found->second)) {
        Forget(token.hwnd, false);
        return false;
    }
    if (!ShowWindowAsync(token.hwnd, SW_HIDE)) {
        Forget(token.hwnd, true);
        return false;
    }

    UpdateTimer();
    return true;
}

bool TrayWindowManager::Restore(HWND hwnd, bool activate)
{
    const auto found = entries_.find(hwnd);
    if (found == entries_.end()) return false;
    if (!IsCurrent(found->second.token)) {
        Forget(hwnd, true);
        return true;
    }

    found->second.state = TrayVisibilityState::Restoring;
    found->second.activateAfterRestore = activate;
    found->second.requestedAt = GetTickCount64();
    ShowWindowAsync(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
    UpdateTimer();
    return true;
}

void TrayWindowManager::Forget(HWND hwnd, bool removeIcon)
{
    const auto found = entries_.find(hwnd);
    if (found == entries_.end()) return;

    if (removeIcon) RemoveIcon(found->second);
    ids_.erase(found->second.id);
    if (found->second.icon) DestroyIcon(found->second.icon);
    entries_.erase(found);
    UpdateTimer();
}

void TrayWindowManager::RequestShowAndForget(HWND hwnd, bool removeIcon)
{
    const auto found = entries_.find(hwnd);
    if (found == entries_.end()) return;
    if (IsCurrent(found->second.token)) ShowWindowAsync(hwnd, SW_SHOW);
    Forget(hwnd, removeIcon);
}

void TrayWindowManager::RequestRecoveryShow(HWND hwnd)
{
    const auto found = entries_.find(hwnd);
    if (found == entries_.end()) return;
    if (!IsCurrent(found->second.token)) {
        Forget(hwnd, false);
        return;
    }
    const bool preserveActivation = found->second.state == TrayVisibilityState::Restoring &&
                                    found->second.activateAfterRestore;
    found->second.state = TrayVisibilityState::Restoring;
    found->second.activateAfterRestore = preserveActivation;
    found->second.requestedAt = GetTickCount64();
    ShowWindowAsync(hwnd, SW_SHOW);
    UpdateTimer();
}

bool TrayWindowManager::ShowMenu(HWND hwnd, POINT screenPoint)
{
    const auto found = entries_.find(hwnd);
    if (found == entries_.end()) return false;
    if (!IsCurrent(found->second.token)) {
        Forget(hwnd, true);
        return true;
    }

    UniqueMenu menu(CreatePopupMenu());
    if (!menu.get()) return false;
    AppendMenuW(menu.get(), MF_STRING | MF_DISABLED, 0, found->second.title.c_str());
    AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu.get(), MF_STRING, kRestoreCommand, L"復元(&R)");

    TrayMenuOwnerSession ownerSession(controller_);
    if (!ownerSession.Ready()) return false;

    const UINT command = TrackPopupMenuEx(menu.get(),
                                           TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_WORKAREA,
                                           screenPoint.x, screenPoint.y, controller_, nullptr);
    PostMessageW(controller_, WM_NULL, 0, 0);

    const auto current = entries_.find(hwnd);
    if (current != entries_.end() && current->second.iconRegistered) {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = controller_;
        data.uID = current->second.id;
        Shell_NotifyIconW(NIM_SETFOCUS, &data);
    }

    return command == kRestoreCommand && Restore(hwnd, true);
}

TrayUpdate TrayWindowManager::HandleCallback(WPARAM wParam, LPARAM lParam)
{
    TrayUpdate update;
    UINT id{};
    UINT event{};
    bool version4{};

    const UINT version4Id = HIWORD(lParam);
    if (version4Id) {
        const auto idFound = ids_.find(version4Id);
        if (idFound != ids_.end()) {
            const auto entryFound = entries_.find(idFound->second);
            if (entryFound != entries_.end() && entryFound->second.version4) {
                id = version4Id;
                event = LOWORD(lParam);
                version4 = true;
            }
        }
    }

    if (!id) {
        const UINT legacyId = static_cast<UINT>(wParam);
        if (!ids_.contains(legacyId)) return update;
        id = legacyId;
        event = LOWORD(lParam);
    }

    const auto idFound = ids_.find(id);
    if (idFound == ids_.end()) return update;
    const HWND hwnd = idFound->second;
    const auto found = entries_.find(hwnd);
    if (found == entries_.end()) return update;

    if (!IsCurrent(found->second.token)) {
        Forget(hwnd, true);
        update.changed = true;
        return update;
    }
    const bool visible = IsWindowVisible(hwnd) != FALSE;
    if (found->second.state == TrayVisibilityState::Hiding) {
        if (visible) return update;
        found->second.state = TrayVisibilityState::Stored;
        update.changed = true;
    } else if (found->second.state == TrayVisibilityState::Restoring) {
        if (!visible) return update;
        if (found->second.activateAfterRestore) update.activation = found->second.token;
        Forget(hwnd, true);
        update.changed = true;
        return update;
    } else if (visible) {
        Forget(hwnd, true);
        update.changed = true;
        return update;
    }

    if (version4) {
        if (event == NIN_SELECT || event == NIN_KEYSELECT) {
            update.changed = Restore(hwnd, true);
            return update;
        }
        if (event == WM_CONTEXTMENU) {
            POINT point{ static_cast<short>(LOWORD(wParam)), static_cast<short>(HIWORD(wParam)) };
            update.changed = ShowMenu(hwnd, point);
            return update;
        }
        return update;
    }

    if (event == WM_LBUTTONUP || event == WM_LBUTTONDBLCLK) {
        update.changed = Restore(hwnd, true);
        return update;
    }
    if (event == WM_RBUTTONUP) {
        POINT point{};
        if (!GetCursorPos(&point)) return update;
        update.changed = ShowMenu(hwnd, point);
        return update;
    }
    return update;
}

TrayUpdate TrayWindowManager::ReRegister()
{
    TrayUpdate update;
    std::vector<HWND> windows;
    windows.reserve(entries_.size());
    for (const auto& [hwnd, entry] : entries_) {
        (void)entry;
        windows.push_back(hwnd);
    }

    for (const HWND hwnd : windows) {
        const auto found = entries_.find(hwnd);
        if (found == entries_.end()) continue;
        found->second.iconRegistered = false;
        found->second.version4 = false;

        if (!IsCurrent(found->second.token)) {
            Forget(hwnd, false);
            update.changed = true;
            continue;
        }
        const bool visible = IsWindowVisible(hwnd) != FALSE;
        if (found->second.state == TrayVisibilityState::Hiding && !visible)
            found->second.state = TrayVisibilityState::Stored;
        else if (found->second.state == TrayVisibilityState::Restoring && visible) {
            if (found->second.activateAfterRestore && !update.activation)
                update.activation = found->second.token;
            Forget(hwnd, false);
            update.changed = true;
            continue;
        } else if (found->second.state == TrayVisibilityState::Stored && visible) {
            Forget(hwnd, false);
            update.changed = true;
            continue;
        }

        if (!AddIcon(found->second)) {
            RequestRecoveryShow(hwnd);
            update.changed = true;
        }
    }
    UpdateTimer();
    return update;
}

TrayUpdate TrayWindowManager::Monitor()
{
    TrayUpdate update;
    std::vector<HWND> windows;
    windows.reserve(entries_.size());
    for (const auto& [hwnd, entry] : entries_) {
        (void)entry;
        windows.push_back(hwnd);
    }

    for (const HWND hwnd : windows) {
        const auto found = entries_.find(hwnd);
        if (found == entries_.end()) continue;
        if (!IsCurrent(found->second.token)) {
            Forget(hwnd, true);
            update.changed = true;
            continue;
        }
        const ULONGLONG now = GetTickCount64();
        const bool visible = IsWindowVisible(hwnd) != FALSE;
        const bool timedOut = now - found->second.requestedAt >= kVisibilityRequestTimeoutMs;
        switch (EvaluateTrayVisibility(found->second.state, visible, timedOut)) {
        case TrayVisibilityTransition::MarkStored:
            found->second.state = TrayVisibilityState::Stored;
            update.changed = true;
            break;
        case TrayVisibilityTransition::CompleteRestore:
            if (found->second.activateAfterRestore && !update.activation)
                update.activation = found->second.token;
            Forget(hwnd, true);
            update.changed = true;
            break;
        case TrayVisibilityTransition::CancelHide:
            RequestShowAndForget(hwnd, true);
            update.changed = true;
            break;
        case TrayVisibilityTransition::RestoreTimedOut:
            found->second.state = TrayVisibilityState::Stored;
            found->second.activateAfterRestore = false;
            break;
        case TrayVisibilityTransition::RemoveExternallyShown:
            Forget(hwnd, true);
            update.changed = true;
            break;
        case TrayVisibilityTransition::Wait:
            if (found->second.state == TrayVisibilityState::Stored &&
                !found->second.iconRegistered && !AddIcon(found->second)) {
                RequestRecoveryShow(hwnd);
                update.changed = true;
            }
            break;
        }
    }
    UpdateTimer();
    return update;
}

void TrayWindowManager::UpdateTimer()
{
    if (!controller_) return;
    if (entries_.empty()) KillTimer(controller_, TIMER_TRAY_WINDOWS);
    else {
        const bool requestPending = std::any_of(entries_.begin(), entries_.end(),
            [](const auto& pair) { return pair.second.state != TrayVisibilityState::Stored; });
        SetTimer(controller_, TIMER_TRAY_WINDOWS, requestPending ? 50 : 2000, nullptr);
    }
}
}
