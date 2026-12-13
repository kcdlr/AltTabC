#include "MetadataLoaderTests.h"
#include "../src/MetadataLedger.h"
#include "../src/MetadataLoader.h"
#include "../src/OverlayView.h"
#include <atomic>
#include <memory>
#include <stdexcept>
#include <utility>

namespace alttabc
{
struct OverlayMetadataTestAccess
{
    static HICON Icon(const OverlayView& overlay, HWND hwnd)
    {
        const auto found = overlay.icons_.find(hwnd);
        return found != overlay.icons_.end() ? found->second.icon.get() : nullptr;
    }
};
}

namespace
{
void Check(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

using OwnedMetadata = std::unique_ptr<alttabc::MetadataResult>;

class NotificationWindow
{
public:
    NotificationWindow()
        : hwnd_(CreateWindowExW(0, L"STATIC", L"AltTabC metadata test", 0,
                  0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr))
    {
        Check(hwnd_ != nullptr, "metadata notification window could not be created");
    }
    ~NotificationWindow()
    {
        MSG message{};
        while (PeekMessageW(&message, hwnd_, alttabc::WM_APP_METADATA,
                            alttabc::WM_APP_METADATA, PM_REMOVE)) {
            OwnedMetadata pending(reinterpret_cast<alttabc::MetadataResult*>(message.lParam));
        }
        DestroyWindow(hwnd_);
    }
    HWND Get() const { return hwnd_; }

private:
    HWND hwnd_{};
};

OwnedMetadata WaitForMetadata(HWND destination)
{
    const ULONGLONG deadline = GetTickCount64() + 2000;
    do {
        MSG message{};
        if (PeekMessageW(&message, destination, alttabc::WM_APP_METADATA,
                         alttabc::WM_APP_METADATA, PM_REMOVE))
            return OwnedMetadata(reinterpret_cast<alttabc::MetadataResult*>(message.lParam));
        Sleep(1);
    } while (GetTickCount64() < deadline);
    return nullptr;
}

bool IsValidIcon(HICON icon)
{
    ICONINFO info{};
    const bool valid = GetIconInfo(icon, &info) != FALSE;
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
    return valid;
}

HANDLE enteredEvent{};
HANDLE releaseEvent{};
std::atomic<unsigned> iconLoads{};

HICON LoadFirstIconThenNone(HWND)
{
    if (iconLoads.fetch_add(1, std::memory_order_acq_rel) != 0) return nullptr;
    SetEvent(enteredEvent);
    WaitForSingleObject(releaseEvent, 5000);
    return CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
}

struct ReleaseOnExit
{
    ~ReleaseOnExit() { SetEvent(releaseEvent); }
};
}

void RunMetadataLoaderTests()
{
    using namespace alttabc;
    UniqueHandle entered(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    UniqueHandle release(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Check(entered && release, "metadata test synchronization could not be created");
    enteredEvent = entered.get();
    releaseEvent = release.get();
    iconLoads.store(0, std::memory_order_release);
    NotificationWindow notifications;
    MetadataLoader loader(notifications.Get(), LoadFirstIconThenNone);
    ReleaseOnExit unblock;
    MetadataLedger ledger;
    OverlayView overlay;
    const WindowToken token{ reinterpret_cast<HWND>(1), 1,
                             GetCurrentProcessId(), GetCurrentThreadId(), std::nullopt };
    const WindowToken barrier{ reinterpret_cast<HWND>(2), 1,
                               GetCurrentProcessId(), GetCurrentThreadId(), std::nullopt };

    Check(loader.Start() && ledger.Begin(token), "metadata worker did not start");
    loader.Request(token);
    Check(WaitForSingleObject(entered.get(), 2000) == WAIT_OBJECT_0,
          "first metadata lookup did not become in flight");
    ledger.Retain({});
    loader.Retain({});
    Check(ledger.Begin(token), "returning window did not request refreshed metadata");
    loader.Request(token);
    loader.Request(token);
    loader.Request(barrier);
    SetEvent(release.get());

    auto old = WaitForMetadata(notifications.Get());
    auto refreshed = WaitForMetadata(notifications.Get());
    auto afterRefresh = WaitForMetadata(notifications.Get());
    Check(old && old->token == token && old->icon &&
          refreshed && refreshed->token == token && !refreshed->icon &&
          afterRefresh && afterRefresh->token == barrier && iconLoads.load() == 3,
          "in-flight metadata and coalesced refresh did not arrive in FIFO order");
    Check(ledger.Accept(old->token) && ledger.Accept(refreshed->token),
          "accepting old metadata prevented its subsequent refresh");
    const HICON previousIcon = old->icon.get();
    overlay.ApplyMetadata(old->token, std::move(old->icon));
    Check(OverlayMetadataTestAccess::Icon(overlay, token.hwnd) == previousIcon,
          "first metadata icon was not transferred into the overlay");
    overlay.ApplyMetadata(refreshed->token, std::move(refreshed->icon));
    Check(!OverlayMetadataTestAccess::Icon(overlay, token.hwnd) && !IsValidIcon(previousIcon),
          "iconless refreshed metadata did not clear and destroy the previous icon");
    Check(!ledger.Begin(token), "iconless refresh triggered another metadata request");
    loader.Stop();
}
