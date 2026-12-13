#include "WindowCatalog.h"
#include "ProcessIdentity.h"
#include "RecoveryState.h"
#include "../third_party/powertoys/AltWindowCycleLogic.h"

#include <dwmapi.h>
#include <algorithm>

namespace alttabc
{
WindowCatalog::WindowCatalog() = default;

bool WindowCatalog::IsEligible(HWND hwnd)
{
    AltWindowCycleLogic::WindowEligibility e;
    e.isVisible = IsWindowVisible(hwnd) != FALSE;
    if (!e.isVisible) return false;
    int cloaked{};
    e.isCloaked = SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0;
    if (e.isCloaked) return false;
    HWND walk = GetAncestor(hwnd, GA_ROOTOWNER);
    e.isRootOwner = walk == hwnd;
    for (;;) {
        const HWND popup = GetLastActivePopup(walk);
        if (popup == walk) break;
        if (IsWindowVisible(popup)) { walk = popup; break; }
        walk = popup;
    }
    e.isAltTabRepresentative = walk == hwnd;
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    e.isToolWindow = (ex & WS_EX_TOOLWINDOW) != 0;
    e.isAppWindow = (ex & WS_EX_APPWINDOW) != 0;
    return AltWindowCycleLogic::IsAltTabEligible(e);
}

std::wstring WindowCatalog::ReadTitle(HWND hwnd)
{
    const int length = GetWindowTextLengthW(hwnd);
    if (length <= 0) return L"(無題)";
    std::wstring title(static_cast<std::size_t>(length) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, title.data(), length + 1);
    title.resize(copied > 0 ? static_cast<std::size_t>(copied) : 0);
    return title.empty() ? L"(無題)" : title;
}

WindowToken WindowCatalog::MakeToken(HWND hwnd)
{
    DWORD pid{};
    const DWORD tid = GetWindowThreadProcessId(hwnd, &pid);
    const auto creationTime = QueryProcessCreationTime(pid);
    return identities_.Observe(hwnd, pid, tid, creationTime);
}

void WindowCatalog::Synchronize()
{
    std::vector<WindowItem> next;
    struct Context { WindowCatalog* self; std::vector<WindowItem>* output; } context{ this, &next };
    EnumWindows([](HWND hwnd, LPARAM raw) -> BOOL {
        auto& context = *reinterpret_cast<Context*>(raw);
        if (!context.self->IsEligible(hwnd)) return TRUE;
        WindowItem item;
        item.token = context.self->MakeToken(hwnd);
        item.title = context.self->ReadTitle(hwnd);
        item.topMost = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        context.output->push_back(std::move(item));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&context));

    std::vector<HWND> alive;
    alive.reserve(next.size());
    for (const auto& item : next) alive.push_back(item.token.hwnd);
    identities_.PruneDestroyed(alive);
    items_ = std::move(next);
}

void WindowCatalog::Invalidate(HWND hwnd)
{
    identities_.Invalidate(hwnd);
}

std::vector<WindowToken> WindowCatalog::Tokens() const
{
    std::vector<WindowToken> result;
    result.reserve(items_.size());
    for (const auto& item : items_) result.push_back(item.token);
    return result;
}

const WindowItem* WindowCatalog::Resolve(const WindowToken& token) const
{
    if (!ValidateIdentity(token) || !IsEligible(token.hwnd)) return nullptr;
    const auto* item = Find(token.hwnd);
    return item && item->token == token && FingerprintsCompatible(item->token, token) ? item : nullptr;
}

bool WindowCatalog::ValidateIdentity(const WindowToken& token) const
{
    if (!IsWindow(token.hwnd)) return false;
    DWORD pid{};
    const DWORD tid = GetWindowThreadProcessId(token.hwnd, &pid);
    if (pid != token.processId || tid != token.threadId) return false;
    return identities_.Validate(token, pid, tid, QueryProcessCreationTime(pid));
}

std::optional<WindowToken> WindowCatalog::Reidentify(
    const PersistentWindowIdentity& identity)
{
    if (!PersistentIdentityMatchesLiveWindow(identity)) return std::nullopt;
    WindowToken token = MakeToken(reinterpret_cast<HWND>(identity.hwnd));
    return MatchesPersistentIdentity(identity, token)
               ? std::optional(std::move(token)) : std::nullopt;
}

const WindowItem* WindowCatalog::Find(HWND hwnd) const
{
    const auto found = std::find_if(items_.begin(), items_.end(), [&](const WindowItem& item) { return item.token.hwnd == hwnd; });
    return found == items_.end() ? nullptr : &*found;
}

const WindowItem* WindowCatalog::FindForeground(HWND hwnd) const
{
    if (const auto* direct = Find(hwnd)) return direct;
    const HWND rootOwner = GetAncestor(hwnd, GA_ROOTOWNER);
    return rootOwner && rootOwner != hwnd ? Find(rootOwner) : nullptr;
}

bool WindowCatalog::ApplyProcessCreationTime(const WindowToken& token, FILETIME creationTime)
{
    if (!IsWindow(token.hwnd)) return false;
    DWORD pid{};
    const DWORD tid = GetWindowThreadProcessId(token.hwnd, &pid);
    if (pid != token.processId || tid != token.threadId) return false;
    if (const auto liveCreationTime = QueryProcessCreationTime(pid);
        liveCreationTime && CompareFileTime(&*liveCreationTime, &creationTime) != 0)
        return false;
    if (!identities_.AddCreationTime(token, creationTime)) return false;
    for (auto& item : items_) {
        if (item.token == token) { item.token.processCreationTime = creationTime; return true; }
    }
    return true;
}

}
