#include "AppControllerIntegrationTests.h"
#include "../src/AppController.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <stdexcept>
#include <utility>
#include <vector>

namespace
{
std::atomic<bool> blockActivation{};
std::atomic<unsigned> activationCalls{};
std::atomic<HWND> observedActivationWindow{};
std::atomic<bool> observedActivationIconic{};
HANDLE activationEntered{};
HANDLE activationRelease{};

alttabc::TargetPresentation ObserveControllerActivation(const alttabc::WindowToken&)
{
    return { observedActivationWindow.load(std::memory_order_acquire),
             observedActivationIconic.load(std::memory_order_acquire) };
}

alttabc::ForegroundRequestResult ExecuteControllerActivation(
    const alttabc::WindowToken& token)
{
    activationCalls.fetch_add(1, std::memory_order_acq_rel);
    SetEvent(activationEntered);
    if (blockActivation.load(std::memory_order_acquire))
        WaitForSingleObject(activationRelease, 5000);

    alttabc::ForegroundRequestResult result;
    result.status = alttabc::ForegroundActivationStatus::Success;
    result.observation = { token.hwnd, false };
    return result;
}

HWND PendingObservationSentinel() noexcept
{
    return reinterpret_cast<HWND>(static_cast<INT_PTR>(-1));
}

alttabc::ForegroundRequestResult ExecutePendingControllerActivation(
    const alttabc::WindowToken&)
{
    activationCalls.fetch_add(1, std::memory_order_acq_rel);
    SetEvent(activationEntered);
    if (blockActivation.load(std::memory_order_acquire))
        WaitForSingleObject(activationRelease, 5000);

    alttabc::ForegroundRequestResult result;
    result.status = alttabc::ForegroundActivationStatus::Pending;
    result.observation = { PendingObservationSentinel(), false };
    return result;
}

alttabc::ForegroundRequestResult ExecuteFailureThenPendingActivation(
    const alttabc::WindowToken& token)
{
    const unsigned call = activationCalls.fetch_add(1, std::memory_order_acq_rel) + 1;
    alttabc::ForegroundRequestResult result;
    if (call == 1) {
        result.status = alttabc::ForegroundActivationStatus::ExecutionFailed;
    } else if (call == 2) {
        SetEvent(activationEntered);
        WaitForSingleObject(activationRelease, 5000);
        result.status = alttabc::ForegroundActivationStatus::Pending;
        result.observation = { PendingObservationSentinel(), false };
    } else {
        result.status = alttabc::ForegroundActivationStatus::Success;
        result.observation = { token.hwnd, false };
    }
    return result;
}

void Check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

bool WaitForCalls(unsigned expected, DWORD timeoutMs = 2000)
{
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    do {
        if (activationCalls.load(std::memory_order_acquire) >= expected) return true;
        Sleep(1);
    } while (GetTickCount64() < deadline);
    return false;
}

void PositionForZOrderTest(HWND hwnd, HWND insertAfter)
{
    if (!SetWindowPos(hwnd, insertAfter, 0, 0, 0, 0,
                      SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER))
        throw std::runtime_error("failed to arrange controller Z-order test windows");
}

std::vector<HWND> FilteredZOrder(const std::vector<HWND>& expected)
{
    struct Context
    {
        const std::vector<HWND>* expected;
        std::vector<HWND>* result;
    };
    std::vector<HWND> result;
    Context context{ &expected, &result };
    EnumWindows([](HWND hwnd, LPARAM raw) -> BOOL {
        auto& context = *reinterpret_cast<Context*>(raw);
        if (std::find(context.expected->begin(), context.expected->end(), hwnd) !=
            context.expected->end())
            context.result->push_back(hwnd);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&context));
    return result;
}

bool IsTopMost(HWND hwnd)
{
    return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}
}

namespace alttabc
{
struct InputHookTestAccess
{
    static LRESULT Key(InputHook& hook, WPARAM message, DWORD virtualKey, DWORD flags = 0)
    {
        KBDLLHOOKSTRUCT key{};
        key.vkCode = virtualKey;
        key.flags = flags;
        key.time = static_cast<DWORD>(GetTickCount64());
        return hook.OnKeyboard(message, key);
    }

    static bool ArrowHeld(const InputHook& hook, DWORD virtualKey)
    {
        return hook.suppressedArrows_.Contains(virtualKey);
    }

    static bool ArrowFiltersUnownedInput()
    {
        const HWND controller = CreateWindowExW(
            WS_EX_TOOLWINDOW, L"STATIC", L"AltTabC arrow hook test controller",
            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(controller != nullptr, "arrow hook test controller could not be created");
        std::atomic<bool> inputReady{ true }, inputEnabled{ true }, overlayActive{ true };
        std::atomic<bool> menuActive{}, modalDialogActive{}, pointerActive{};
        std::atomic<std::size_t> candidateCount{ 2 };
        std::atomic<ULONGLONG> heartbeat{ GetTickCount64() };
        ActivationWorker worker;
        InputHook hook(controller, nullptr, inputReady, inputEnabled, overlayActive,
                       menuActive, modalDialogActive,
                       pointerActive, candidateCount, worker.Admission(), heartbeat);
        const auto arrowPosted = [&] {
            MSG posted{};
            return PeekMessageW(&posted, controller, WM_APP_ARROW_LEFT,
                                WM_APP_ARROW_DOWN, PM_REMOVE) != FALSE;
        };

        Check(Key(hook, WM_KEYDOWN, VK_RIGHT) == 1 && arrowPosted() &&
              Key(hook, WM_KEYUP, VK_RIGHT) == 1,
              "visible Sticky overlay did not own a complete arrow pair");
        pointerActive.store(true, std::memory_order_release);
        Check(Key(hook, WM_KEYDOWN, VK_RIGHT) == 1,
              "an arrow pressed during a pointer gesture was not owned");
        MSG pointerArrow{};
        Check(PeekMessageW(&pointerArrow, controller, WM_APP_ARROW_LEFT,
                           WM_APP_ARROW_DOWN, PM_REMOVE) &&
              UnpackArrowMessageContext(pointerArrow.lParam).pointerActive &&
              Key(hook, WM_KEYUP, VK_RIGHT) == 1,
              "an arrow lost its pointer state at key-down");
        pointerActive.store(false, std::memory_order_release);
        menuActive.store(true, std::memory_order_release);
        Key(hook, WM_KEYDOWN, VK_UP);
        MSG menuArrow{};
        Check(!arrowPosted() && ArrowHeld(hook, VK_UP) &&
              PeekMessageW(&menuArrow, controller, WM_APP_MENU_KEY, WM_APP_MENU_KEY, PM_REMOVE) &&
              menuArrow.wParam == VK_UP && Key(hook, WM_KEYUP, VK_UP) == 1,
              "tile menu arrow was not forwarded to native menu navigation");
        Check(Key(hook, WM_KEYDOWN, 'V') == 1 &&
              PeekMessageW(&menuArrow, controller, WM_APP_MENU_KEY, WM_APP_MENU_KEY, PM_REMOVE) &&
              menuArrow.wParam == 'V' && Key(hook, WM_KEYUP, 'V') == 1,
              "volume submenu access key was not forwarded as a complete native menu key pair");
        Check(Key(hook, WM_KEYDOWN, VK_ESCAPE) == 1 &&
              PeekMessageW(&menuArrow, controller, WM_APP_MENU_KEY, WM_APP_MENU_KEY, PM_REMOVE) &&
              menuArrow.wParam == VK_ESCAPE,
              "Escape was not delegated to native submenu navigation");
        menuActive.store(false, std::memory_order_release);
        Check(Key(hook, WM_KEYUP, VK_ESCAPE) == 1,
              "Escape-up leaked after the native menu closed");
        modalDialogActive.store(true, std::memory_order_release);
        Key(hook, WM_KEYDOWN, VK_DOWN);
        Check(!arrowPosted() && !ArrowHeld(hook, VK_DOWN),
              "arrow was captured from a modal dialog");
        modalDialogActive.store(false, std::memory_order_release);

        Key(hook, WM_KEYDOWN, VK_LCONTROL);
        Key(hook, WM_KEYDOWN, VK_LEFT);
        Check(!arrowPosted() && !ArrowHeld(hook, VK_LEFT),
              "Ctrl-modified arrow was captured");
        Key(hook, WM_KEYUP, VK_LCONTROL);
        Key(hook, WM_KEYDOWN, VK_LWIN);
        Key(hook, WM_KEYDOWN, VK_LEFT);
        Check(!arrowPosted() && !ArrowHeld(hook, VK_LEFT),
              "Win-modified arrow was captured");
        Key(hook, WM_KEYUP, VK_LWIN);
        Key(hook, WM_KEYDOWN, VK_LCONTROL);
        Key(hook, WM_SYSKEYDOWN, VK_RMENU);
        Key(hook, WM_SYSKEYDOWN, VK_LEFT);
        Check(!arrowPosted() && !ArrowHeld(hook, VK_LEFT),
              "AltGr arrow was captured");
        Key(hook, WM_SYSKEYUP, VK_RMENU);
        Key(hook, WM_KEYUP, VK_LCONTROL);
        Key(hook, WM_KEYDOWN, VK_RIGHT, LLKHF_INJECTED);
        Check(!arrowPosted() && !ArrowHeld(hook, VK_RIGHT),
              "injected arrow was captured");

        inputEnabled.store(false, std::memory_order_release);
        Key(hook, WM_KEYDOWN, VK_LEFT);
        Check(!arrowPosted() && !ArrowHeld(hook, VK_LEFT),
              "paused input captured an arrow");
        inputEnabled.store(true, std::memory_order_release);
        overlayActive.store(false, std::memory_order_release);
        Key(hook, WM_KEYDOWN, VK_LEFT);
        Check(!arrowPosted() && !ArrowHeld(hook, VK_LEFT),
              "hidden overlay captured an arrow without an owned chord");

        overlayActive.store(true, std::memory_order_release);
        DestroyWindow(controller);
        Check(Key(hook, WM_KEYDOWN, VK_DOWN) == 1 && ArrowHeld(hook, VK_DOWN) &&
              Key(hook, WM_KEYUP, VK_DOWN) == 1,
              "failed arrow posting exposed half of a consumed key pair");
        return true;
    }

    static bool OutsideClickConsumesCompleteMousePair()
    {
        const HWND controller = CreateWindowExW(
            WS_EX_TOOLWINDOW, L"STATIC", L"AltTabC input hook test controller",
            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        const HWND overlay = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"AltTabC input hook test overlay",
            WS_POPUP, -32000, -32000, 1, 1, nullptr, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        if (!controller || !overlay)
            throw std::runtime_error("failed to create input hook test windows");

        std::atomic<bool> inputReady{ true };
        std::atomic<bool> inputEnabled{ true };
        std::atomic<bool> overlayActive{ true };
        std::atomic<bool> menuActive{};
        std::atomic<bool> modalDialogActive{};
        std::atomic<bool> pointerActive{};
        std::atomic<std::size_t> candidateCount{ 2 };
        std::atomic<ULONGLONG> heartbeat{ GetTickCount64() };
        ActivationWorker worker;
        bool result{};
        {
            InputHook hook(controller, overlay, inputReady, inputEnabled,
                           overlayActive, menuActive, modalDialogActive, pointerActive,
                           candidateCount, worker.Admission(), heartbeat);
            hook.mouseHookDesired_.store(true, std::memory_order_release);

            MSLLHOOKSTRUCT mouse{};
            mouse.pt = { 0, 0 };
            const LRESULT down = hook.OnMouse(WM_LBUTTONDOWN, mouse);
            MSG posted{};
            const bool notification = PeekMessageW(
                &posted, controller, WM_APP_OVERLAY_POINTER, WM_APP_OVERLAY_POINTER, PM_REMOVE);

            overlayActive.store(false, std::memory_order_release);
            hook.mouseHookDesired_.store(false, std::memory_order_release);
            const LRESULT up = hook.OnMouse(WM_LBUTTONUP, mouse);
            result = down == 1 && up == 1 && notification &&
                     hook.suppressedMouseButtons_.Empty();
        }
        DestroyWindow(overlay);
        DestroyWindow(controller);
        return result;
    }

    static bool MouseMonitoringUsesInstalledState()
    {
        std::atomic<bool> inputReady{}, inputEnabled{ true }, overlayActive{};
        std::atomic<bool> menuActive{}, modalDialogActive{}, pointerActive{};
        std::atomic<std::size_t> candidateCount{};
        std::atomic<ULONGLONG> heartbeat{};
        ActivationWorker worker;
        UniqueHandle updateEvent(CreateEventW(nullptr, FALSE, TRUE, nullptr));
        UniqueHandle workerExit(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        Check(updateEvent && workerExit, "mouse monitoring wait handles could not be created");
        InputHook hook(nullptr, nullptr, inputReady, inputEnabled, overlayActive,
                       menuActive, modalDialogActive, pointerActive, candidateCount,
                       worker.Admission(), heartbeat);
        hook.mouseCommandEvent_ = std::move(updateEvent);
        // A waitable event models worker exit without installing a global hook.
        hook.thread_ = std::move(workerExit);
        hook.mouseHookDesired_.store(true, std::memory_order_seq_cst);
        const bool oldSignalRejected = !hook.WaitForMouseMonitoring(1);

        hook.mouseHookInstalled_.store(true, std::memory_order_seq_cst);
        const bool installedWithoutSignalAccepted = hook.WaitForMouseMonitoring(0);
        hook.mouseHookDesired_.store(false, std::memory_order_seq_cst);
        const bool removalChosen = !hook.BeginMouseHookUpdate();
        // Pause removal after its decision, then request enable from the Controller.
        hook.mouseHookDesired_.store(true, std::memory_order_seq_cst);
        const bool pendingRemovalRejected = !hook.WaitForMouseMonitoring(0);
        hook.mouseHookInstalled_.store(false, std::memory_order_seq_cst);
        const bool removedHookRejected = !hook.WaitForMouseMonitoring(0);
        const bool installationChosen = hook.BeginMouseHookUpdate();
        hook.mouseHookInstalled_.store(true, std::memory_order_seq_cst);
        const bool completedInstallationAccepted = hook.WaitForMouseMonitoring(0);

        hook.mouseHookDesired_.store(false, std::memory_order_seq_cst);
        const bool stoppedHookRejected = !hook.WaitForMouseMonitoring(0);

        hook.mouseHookDesired_.store(true, std::memory_order_seq_cst);
        hook.mouseHookInstalled_.store(false, std::memory_order_seq_cst);
        SetEvent(hook.thread_.get());
        const bool exitedWorkerRejected = !hook.WaitForMouseMonitoring(50);
        ResetEvent(hook.thread_.get());
        SetEvent(hook.mouseCommandEvent_.get());
        hook.threadId_ = GetCurrentThreadId();
        MSG update{};
        PeekMessageW(&update, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
        const bool timeoutStoppedMonitoring = !hook.StartMouseMonitoring() &&
            !hook.mouseHookDesired_.load(std::memory_order_seq_cst);
        // Drain the synthetic requests before applying the delayed worker update.
        while (PeekMessageW(&update, nullptr, WM_APP_UPDATE_MOUSE_HOOK,
                            WM_APP_UPDATE_MOUSE_HOOK, PM_REMOVE)) {
        }
        hook.ApplyMouseHookRequest();
        const bool delayedUpdateStayedStopped = !hook.MouseMonitoringActive();
        hook.thread_.reset();
        return oldSignalRejected && installedWithoutSignalAccepted &&
               removalChosen && pendingRemovalRejected && removedHookRejected &&
               installationChosen && completedInstallationAccepted &&
               stoppedHookRejected && exitedWorkerRejected && timeoutStoppedMonitoring &&
               delayedUpdateStayedStopped;
    }
};

struct TrayWindowManagerTestAccess
{
    static bool TrayCallbacksKeepDistinctTargets()
    {
        const auto createTarget = [](const wchar_t* title) {
            return CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOACTIVATE, L"STATIC", title,
                WS_POPUP | WS_VISIBLE, -32000, -32000, 1, 1,
                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        };
        const HWND first = createTarget(L"AltTabC tray callback first");
        const HWND second = createTarget(L"AltTabC tray callback second");
        const HWND replacement = createTarget(L"AltTabC tray callback replacement");
        if (!first || !second || !replacement)
            throw std::runtime_error("tray callback targets unavailable");
        WindowCatalog catalog;
        catalog.Synchronize();
        const WindowToken firstToken = catalog.Find(first)->token;
        const WindowToken secondToken = catalog.Find(second)->token;
        const WindowToken replacementToken = catalog.Find(replacement)->token;
        TrayWindowManager manager(catalog);
        // Model already-restored entries without registering Shell icons or
        // changing foreground. A callback returns the corresponding intent.
        const auto addRestored = [&](const WindowToken& token) {
            const UINT id = manager.NextId();
            auto& entry = manager.entries_[token.hwnd];
            entry.token = token;
            entry.id = id;
            entry.state = TrayVisibilityState::Restoring;
            entry.activateAfterRestore = true;
            manager.ids_[id] = token.hwnd;
            return id;
        };
        const UINT firstId = addRestored(firstToken);
        const UINT secondId = addRestored(secondToken);
        const auto restoredFirst = manager.HandleCallback(firstId, WM_LBUTTONUP);
        const UINT replacementId = addRestored(replacementToken);
        const auto delayed = manager.HandleCallback(firstId, WM_LBUTTONUP);
        const bool delayedIgnored = !delayed.changed && !delayed.activation &&
            manager.entries_.size() == 2;
        const auto restoredSecond = manager.HandleCallback(secondId, WM_LBUTTONUP);
        const auto restoredReplacement = manager.HandleCallback(replacementId, WM_LBUTTONUP);
        const bool distinct = firstId != secondId && replacementId != firstId &&
            replacementId != secondId && restoredFirst.activation == firstToken &&
            restoredSecond.activation == secondToken &&
            restoredReplacement.activation == replacementToken && manager.entries_.empty();
        // Negative control: resetting allocation to the first free ID rebinds
        // the delayed callback to a different window, despite valid live tokens.
        manager.nextId_ = firstId;
        const UINT reusedId = addRestored(replacementToken);
        const auto wronglyRestored = manager.HandleCallback(firstId, WM_LBUTTONUP);
        const bool immediateReuseMisroutes = reusedId == firstId &&
            wronglyRestored.activation == replacementToken;
        DestroyWindow(replacement);
        DestroyWindow(second);
        DestroyWindow(first);
        return distinct && delayedIgnored && immediateReuseMisroutes;
    }

    static bool RecoveryRestoreAdoptsOrSafelyShowsWindow()
    {
        const HWND controller = CreateWindowExW(
            WS_EX_TOOLWINDOW, L"STATIC", L"AltTabC restore controller",
            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        const HWND target = CreateWindowExW(
            WS_EX_APPWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"AltTabC restore target",
            WS_POPUP | WS_VISIBLE, -32000, -32000, 1, 1,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!controller || !target)
            throw std::runtime_error("failed to create recovery restore windows");

        WindowCatalog sourceCatalog;
        sourceCatalog.Synchronize();
        const WindowItem* source = sourceCatalog.Find(target);
        if (!source) throw std::runtime_error("restore target was not cataloged");
        const RecoveryTrayWindow saved{ PersistWindowIdentity(source->token), L"Restored" };
        ShowWindow(target, SW_HIDE);

        WindowCatalog restoredCatalog;
        restoredCatalog.Synchronize();
        TrayWindowManager manager(restoredCatalog);
        manager.Initialize(controller);
        const std::array windows{ saved };
        const std::size_t restored = manager.RestoreRecoveryState(windows);
        const bool adopted = restored == 1 && manager.entries_.contains(target) &&
                             !IsWindowVisible(target);
        const bool safelyShown = restored == 0 && IsWindowVisible(target);
        manager.Shutdown();
        DestroyWindow(target);
        DestroyWindow(controller);
        return adopted || safelyShown;
    }

    static bool RecoveryHandoffLeavesStoredWindowHidden()
    {
        const HWND controller = CreateWindowExW(
            WS_EX_TOOLWINDOW, L"STATIC", L"AltTabC handoff controller",
            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        const HWND target = CreateWindowExW(
            WS_EX_APPWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"AltTabC handoff target",
            WS_POPUP | WS_VISIBLE, -32000, -32000, 1, 1,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!controller || !target)
            throw std::runtime_error("failed to create recovery handoff windows");

        WindowCatalog catalog;
        catalog.Synchronize();
        const WindowItem* item = catalog.Find(target);
        if (!item) throw std::runtime_error("handoff target was not cataloged");
        ShowWindow(target, SW_HIDE);

        TrayWindowManager manager(catalog);
        manager.Initialize(controller);
        auto& entry = manager.entries_[target];
        entry.token = item->token;
        entry.title = L"Stored handoff";
        entry.state = TrayVisibilityState::Stored;
        const auto recovery = manager.CaptureRecoveryState();
        manager.Shutdown(TrayShutdownMode::PreserveStoredWindows);
        const bool preserved = recovery.size() == 1 &&
            recovery[0].title == L"Stored handoff" &&
            !IsWindowVisible(target);
        ShowWindow(target, SW_SHOW);
        DestroyWindow(target);
        DestroyWindow(controller);
        return preserved;
    }

    static bool RestoreResultIsDeliveredOnce()
    {
        const HWND controller = CreateWindowExW(
            WS_EX_TOOLWINDOW, L"STATIC", L"AltTabC tray result controller",
            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        const HWND target = CreateWindowExW(
            WS_EX_APPWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"AltTabC tray result target",
            WS_POPUP | WS_VISIBLE, -32000, -32000, 1, 1,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!controller || !target)
            throw std::runtime_error("failed to create tray result windows");

        WindowCatalog catalog;
        catalog.Synchronize();
        const WindowItem* item = catalog.Find(target);
        if (!item) throw std::runtime_error("tray result target was not cataloged");
        const WindowToken token = item->token;

        TrayWindowManager manager(catalog);
        manager.Initialize(controller);
        auto& entry = manager.entries_[target];
        entry.token = token;
        entry.state = TrayVisibilityState::Restoring;
        entry.activateAfterRestore = true;

        const TrayUpdate first = manager.Monitor();
        const TrayUpdate second = manager.Monitor();
        const bool deliveredOnce = first.changed && first.activation == token &&
                                   !second.activation && !manager.entries_.contains(target);
        manager.Shutdown();
        DestroyWindow(target);
        DestroyWindow(controller);
        return deliveredOnce;
    }

    static bool RecoveryShowRetainsTrackingUntilVisible()
    {
        const HWND controller = CreateWindowExW(
            WS_EX_TOOLWINDOW, L"STATIC", L"AltTabC recovery controller",
            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        const HWND target = CreateWindowExW(
            WS_EX_APPWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"AltTabC recovery target",
            WS_POPUP | WS_VISIBLE, -32000, -32000, 1, 1,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!controller || !target)
            throw std::runtime_error("failed to create recovery tracking windows");

        WindowCatalog catalog;
        catalog.Synchronize();
        const WindowItem* item = catalog.Find(target);
        if (!item) throw std::runtime_error("recovery target was not cataloged");
        ShowWindow(target, SW_HIDE);

        TrayWindowManager manager(catalog);
        manager.Initialize(controller);
        auto& entry = manager.entries_[target];
        entry.token = item->token;
        entry.state = TrayVisibilityState::Stored;
        manager.RequestRecoveryShow(target);
        const bool retained = manager.entries_.contains(target) &&
            manager.entries_[target].state == TrayVisibilityState::Restoring &&
            !manager.entries_[target].activateAfterRestore;
        manager.Shutdown();
        DestroyWindow(target);
        DestroyWindow(controller);
        return retained;
    }
};

struct AppControllerTestAccess
{
    static HWND CreateTestWindow(const wchar_t* title)
    {
        return CreateWindowExW(
            WS_EX_APPWINDOW | WS_EX_NOACTIVATE, L"STATIC", title,
            WS_POPUP | WS_VISIBLE, -32000, -32000, 1, 1,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    }

    static HWND CreateControllerWindow()
    {
        return CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"AltTabC test controller",
                               WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    }

    static WindowToken CatalogToken(AppController& app, HWND target)
    {
        app.catalog_.Synchronize();
        const WindowItem* item = app.catalog_.Find(target);
        if (!item) throw std::runtime_error("test target was not cataloged");
        return item->token;
    }

    static bool DispatchCompletion(AppController& app, DWORD timeoutMs = 2000)
    {
        auto completion = TakeQueuedCompletion(app, timeoutMs);
        if (!completion) return false;
        app.HandleMessage(app.controller_, WM_APP_ACTIVATION_COMPLETE, 0,
                          reinterpret_cast<LPARAM>(completion.release()));
        return true;
    }

    static std::unique_ptr<ActivationCompletion> TakeQueuedCompletion(
        const AppController& app, DWORD timeoutMs = 2000)
    {
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        do {
            MSG message{};
            if (PeekMessageW(&message, app.controller_, WM_APP_ACTIVATION_COMPLETE,
                             WM_APP_ACTIVATION_COMPLETE, PM_REMOVE)) {
                return ActivationWorker::TakeCompletion(message.lParam);
            }
            Sleep(1);
        } while (GetTickCount64() < deadline);
        return nullptr;
    }

    static bool CompletionIsQueued(const AppController& app, DWORD timeoutMs = 2000)
    {
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        do {
            MSG message{};
            if (PeekMessageW(&message, app.controller_, WM_APP_ACTIVATION_COMPLETE,
                             WM_APP_ACTIVATION_COMPLETE, PM_NOREMOVE)) return true;
            Sleep(1);
        } while (GetTickCount64() < deadline);
        return false;
    }

    static bool DispatchTimer(AppController& app, UINT_PTR timer, DWORD timeoutMs = 2000)
    {
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        do {
            MSG message{};
            if (PeekMessageW(&message, app.controller_, WM_TIMER, WM_TIMER, PM_REMOVE)) {
                if (message.wParam != timer)
                    throw std::runtime_error("unexpected controller timer in integration test");
                app.HandleMessage(app.controller_, message.message,
                                  message.wParam, message.lParam);
                return true;
            }
            Sleep(1);
        } while (GetTickCount64() < deadline);
        return false;
    }

    static void DestroyTestApp(AppController& app, std::initializer_list<HWND> windows)
    {
        app.Shutdown();
        for (const HWND window : windows)
            if (window) DestroyWindow(window);
    }

    static bool ActiveArrowTraversesHookAndController()
    {
        AppController app(nullptr);
        app.controller_ = CreateControllerWindow();
        Check(app.controller_ != nullptr, "arrow test controller could not be created");
        Check(app.activationWorker_.Start(app.controller_, WM_APP_ACTIVATION_COMPLETE),
              "arrow test activation admission could not start");
        app.inputReady_.store(true, std::memory_order_release);
        app.heartbeat_.store(GetTickCount64(), std::memory_order_release);
        app.candidateCount_.store(3, std::memory_order_release);

        auto item = [](std::uintptr_t value) {
            return WindowItem{ { reinterpret_cast<HWND>(value), 1,
                                 static_cast<DWORD>(value), static_cast<DWORD>(value),
                                 std::nullopt }, L"test", false };
        };
        app.displayModel_.Replace({ item(1), item(2), item(3) });
        app.displayModel_.BeginCycle(0, true);

        InputHook hook(app.controller_, nullptr, app.inputReady_, app.userInputEnabled_,
                       app.overlayActive_, app.menuActive_, app.modalDialogActive_,
                       app.pointerActiveForHook_, app.candidateCount_,
                       app.activationWorker_.Admission(), app.heartbeat_);
        InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_LMENU);
        const bool tabConsumed = InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_TAB) == 1;
        InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_RIGHT);
        MSG tabMessage{}, prematureArrow{};
        const bool tabPosted = PeekMessageW(&tabMessage, app.controller_, WM_APP_INPUT,
                                            WM_APP_ARROW_DOWN, PM_REMOVE) != FALSE;
        Check(tabConsumed && tabPosted && tabMessage.message == WM_APP_INPUT &&
              !PeekMessageW(&prematureArrow, app.controller_, WM_APP_ARROW_LEFT,
                            WM_APP_ARROW_DOWN, PM_REMOVE) &&
              !InputHookTestAccess::ArrowHeld(hook, VK_RIGHT),
              "an arrow was captured before the overlay became active");
        InputHookTestAccess::Key(hook, WM_SYSKEYUP, VK_RIGHT);

        app.session_.Cycle(3);
        app.overlayActive_.store(true, std::memory_order_release);
        Check(InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_RIGHT) == 1,
              "an arrow was not consumed after the overlay became active");
        MSG arrowMessage{};
        Check(PeekMessageW(&arrowMessage, app.controller_, WM_APP_ARROW_LEFT,
                           WM_APP_ARROW_DOWN, PM_REMOVE) &&
              arrowMessage.message == WM_APP_ARROW_RIGHT &&
              arrowMessage.lParam == 0,
              "an arrow was not posted after the overlay became active");
        app.HandleMessage(app.controller_, arrowMessage.message,
                          arrowMessage.wParam, arrowMessage.lParam);
        Check(app.displayModel_.SelectedIndex() == 2 && !app.pendingActivation_.Token(),
              "arrow message did not change only the controller selection");
        Check(InputHookTestAccess::Key(hook, WM_SYSKEYUP, VK_TAB) == 1,
              "the original Tab-up was no longer suppressed");

        Check(InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_RIGHT) == 1,
              "repeated arrow-down was not consumed");
        MSG repeated{};
        Check(PeekMessageW(&repeated, app.controller_, WM_APP_ARROW_LEFT,
                           WM_APP_ARROW_DOWN, PM_REMOVE) != FALSE,
              "repeated arrow-down did not post navigation");
        app.HandleMessage(app.controller_, repeated.message, repeated.wParam, repeated.lParam);
        Check(app.displayModel_.SelectedIndex() == 0,
              "repeated arrow-down did not wrap selection");

        Check(InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_LEFT) == 1 &&
              InputHookTestAccess::ArrowHeld(hook, VK_RIGHT) &&
              InputHookTestAccess::ArrowHeld(hook, VK_LEFT),
              "simultaneously held arrows lost independent suppression");
        MSG left{};
        Check(PeekMessageW(&left, app.controller_, WM_APP_ARROW_LEFT,
                           WM_APP_ARROW_DOWN, PM_REMOVE) != FALSE,
              "left arrow was not posted");
        app.HandleMessage(app.controller_, left.message, left.wParam, left.lParam);
        Check(app.displayModel_.SelectedIndex() == 2,
              "left arrow did not wrap to the previous item");

        app.overlayActive_.store(false, std::memory_order_release);
        Check(InputHookTestAccess::Key(hook, WM_SYSKEYUP, VK_RIGHT) == 1 &&
              InputHookTestAccess::Key(hook, WM_SYSKEYUP, VK_LEFT) == 1 &&
              !InputHookTestAccess::ArrowHeld(hook, VK_RIGHT) &&
              !InputHookTestAccess::ArrowHeld(hook, VK_LEFT),
              "arrow key-up leaked after overlay closure");
        InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_RIGHT);
        MSG afterClose{};
        Check(!PeekMessageW(&afterClose, app.controller_, WM_APP_ARROW_LEFT,
                            WM_APP_ARROW_DOWN, PM_REMOVE) &&
              !InputHookTestAccess::ArrowHeld(hook, VK_RIGHT),
              "a new arrow press was captured after overlay closure");
        InputHookTestAccess::Key(hook, WM_SYSKEYUP, VK_RIGHT);

        Check(InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_TAB) == 1,
              "an owned Tab was not posted in the same chord");
        InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_UP);
        MSG reopenedTab{}, prematureReopenArrow{};
        Check(PeekMessageW(&reopenedTab, app.controller_, WM_APP_INPUT,
                           WM_APP_INPUT, PM_REMOVE) &&
              !PeekMessageW(&prematureReopenArrow, app.controller_, WM_APP_ARROW_LEFT,
                            WM_APP_ARROW_DOWN, PM_REMOVE) &&
              !InputHookTestAccess::ArrowHeld(hook, VK_UP),
              "same-chord reopening captured an arrow before the overlay became active");
        InputHookTestAccess::Key(hook, WM_SYSKEYUP, VK_UP);
        app.overlayActive_.store(true, std::memory_order_release);
        Check(InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_UP) == 1,
              "same-chord reopening did not capture an arrow while active");
        MSG reopenedArrow{};
        Check(PeekMessageW(&reopenedArrow, app.controller_, WM_APP_ARROW_LEFT,
                           WM_APP_ARROW_DOWN, PM_REMOVE) &&
              reopenedArrow.message == WM_APP_ARROW_UP &&
              InputHookTestAccess::Key(hook, WM_SYSKEYUP, VK_UP) == 1,
              "same-chord reopening lost the visible arrow input");
        Check(InputHookTestAccess::Key(hook, WM_SYSKEYUP, VK_TAB) == 1,
              "the reopening Tab-up was no longer suppressed");

        app.overlayActive_.store(false, std::memory_order_release);
        InputHookTestAccess::Key(hook, WM_SYSKEYUP, VK_LMENU);
        app.modalDialogActive_.store(true, std::memory_order_release);
        InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_LMENU);
        Check(InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_TAB) == 1,
              "an owned Tab was not posted during the rename dialog");
        InputHookTestAccess::Key(hook, WM_SYSKEYUP, VK_TAB);
        app.modalDialogActive_.store(false, std::memory_order_release);
        InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_LEFT);
        MSG renameArrow{};
        Check(!PeekMessageW(&renameArrow, app.controller_, WM_APP_ARROW_LEFT,
                            WM_APP_ARROW_DOWN, PM_REMOVE) &&
              !InputHookTestAccess::ArrowHeld(hook, VK_LEFT),
              "a Tab ignored by the rename dialog captured an arrow without an overlay");
        InputHookTestAccess::Key(hook, WM_SYSKEYUP, VK_LMENU);

        app.candidateCount_.store(1, std::memory_order_release);
        app.overlayActive_.store(true, std::memory_order_release);
        InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_LMENU);
        InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_TAB);
        InputHookTestAccess::Key(hook, WM_SYSKEYDOWN, VK_UP);
        MSG nativeArrow{};
        Check(!PeekMessageW(&nativeArrow, app.controller_, WM_APP_ARROW_LEFT,
                            WM_APP_ARROW_DOWN, PM_REMOVE) &&
              !InputHookTestAccess::ArrowHeld(hook, VK_UP),
              "an arrow was captured from a Windows-owned Alt+Tab chord");
        DestroyTestApp(app, {});
        return true;
    }

    static bool ArrowControllerRejectsOtherInteractions()
    {
        AppController app(nullptr);
        app.inputReady_.store(true, std::memory_order_release);
        app.overlayActive_.store(true, std::memory_order_release);
        app.session_.Cycle(3);
        auto item = [](std::uintptr_t value) {
            return WindowItem{ { reinterpret_cast<HWND>(value), 1,
                                 static_cast<DWORD>(value), static_cast<DWORD>(value),
                                 std::nullopt }, L"test", false };
        };
        app.displayModel_.Replace({ item(1), item(2), item(3) });
        app.displayModel_.BeginCycle(0, true);
        const auto send = [&](DWORD virtualKey, bool pointerAtKeyDown = false) {
            app.HandleMessage(nullptr, ArrowNavigationMessage(virtualKey), 0,
                              PackArrowMessageContext(pointerAtKeyDown));
        };

        app.overlayActive_.store(false, std::memory_order_release);
        send(VK_RIGHT);
        app.overlayActive_.store(true, std::memory_order_release);
        Check(app.displayModel_.SelectedIndex() == 1,
              "arrow changed selection while the overlay was hidden");
        app.userInputEnabled_.store(false, std::memory_order_release);
        send(VK_RIGHT);
        app.userInputEnabled_.store(true, std::memory_order_release);
        Check(app.displayModel_.SelectedIndex() == 1,
              "arrow changed selection while input was paused");
        app.interaction_.BeginPointer();
        send(VK_RIGHT);
        app.interaction_.EndPointer();
        Check(app.displayModel_.SelectedIndex() == 1,
              "arrow changed the frozen pointer selection");
        send(VK_RIGHT, true);
        Check(app.displayModel_.SelectedIndex() == 1,
              "an arrow pressed during a drag moved the selection after mouse-up");
        app.menuActive_.store(true, std::memory_order_release);
        send(VK_RIGHT);
        app.menuActive_.store(false, std::memory_order_release);
        Check(app.displayModel_.SelectedIndex() == 1,
              "arrow changed selection inside the tile menu");
        app.modalDialogActive_.store(true, std::memory_order_release);
        send(VK_RIGHT);
        app.modalDialogActive_.store(false, std::memory_order_release);
        Check(app.displayModel_.SelectedIndex() == 1,
              "arrow changed selection inside the rename dialog");
        app.session_.EnterMenu();
        send(VK_RIGHT);
        Check(app.displayModel_.SelectedIndex() == 1,
              "arrow changed selection while the session was in menu mode");
        app.session_.MenuFinished(false);
        send(VK_RIGHT);
        Check(app.displayModel_.SelectedIndex() == 2,
              "arrow did not use current Sticky mode after the menu finished");
        app.session_.Close();
        send(VK_LEFT);
        Check(app.displayModel_.SelectedIndex() == 2,
              "arrow changed selection after the session closed");
        return true;
    }

    static bool QueuedCharJumpDoesNotBecomeMenuCommand()
    {
        AppController app(nullptr);
        app.controller_ = CreateControllerWindow();
        Check(app.controller_ != nullptr, "character input controller could not be created");
        app.inputReady_.store(true, std::memory_order_release);
        app.overlayActive_.store(true, std::memory_order_release);
        app.heartbeat_.store(GetTickCount64(), std::memory_order_release);
        app.session_.Cycle(2);
        app.displayModel_.Replace({
            WindowItem{ { reinterpret_cast<HWND>(1), 1, 1, 1, std::nullopt }, L"Alpha", false },
            WindowItem{ { reinterpret_cast<HWND>(2), 1, 2, 2, std::nullopt }, L"Charlie", false }
        });
        app.displayModel_.SelectIndex(0);
        InputHook hook(app.controller_, nullptr, app.inputReady_, app.userInputEnabled_,
                       app.overlayActive_, app.menuActive_, app.modalDialogActive_,
                       app.pointerActiveForHook_, app.candidateCount_,
                       app.activationWorker_.Admission(), app.heartbeat_);
        Check(InputHookTestAccess::Key(hook, WM_KEYDOWN, 'C') == 1,
              "C was not captured as an overlay character input");
        MSG character{};
        Check(PeekMessageW(&character, app.controller_, WM_APP_CHAR_JUMP,
                           WM_APP_CHAR_JUMP, PM_REMOVE) &&
               character.lParam == 'C',
              "C was not posted as a character jump before the menu opened");

        // Right-click opens the menu before the controller receives the queued C.
        app.session_.EnterMenu();
        app.menuActive_.store(true, std::memory_order_release);
        app.interaction_.SetMenuActive(true);
        app.HandleMessage(app.controller_, character.message, character.wParam, character.lParam);
        const bool retainedAsCharacter = !app.pendingMenuAction_ &&
            app.menuActive_.load(std::memory_order_acquire) &&
            app.session_.Mode() == SwitcherMode::ContextMenu &&
            app.displayModel_.SelectedIndex() == 0;
        app.menuActive_.store(false, std::memory_order_release);
        app.interaction_.SetMenuActive(false);
        app.session_.MenuFinished(false);
        app.HandleCharJump('C');
        const bool currentStickySelectionUpdated = app.displayModel_.SelectedIndex() == 1 &&
            !app.pendingMenuAction_ && app.session_.Mode() == SwitcherMode::Sticky;
        DestroyTestApp(app, {});
        return retainedAsCharacter && currentStickySelectionUpdated;
    }

    static bool StartupForegroundHistorySurvivesSwitchAway()
    {
        for (const bool openCycleBeforeSwitch : { false, true }) {
            AppController app(nullptr);
            const HWND clicked = CreateTestWindow(L"AltTabC existing clicked window");
            const HWND older = CreateTestWindow(L"AltTabC older window");
            const HWND launched = CreateTestWindow(L"AltTabC newly launched window");
            ShowWindow(launched, SW_HIDE);
            const WindowToken clickedToken = CatalogToken(app, clicked);
            app.Synchronize(clicked);
            app.ObserveForeground(clickedToken, { GetTickCount64() });

            // FOREGROUND can precede visibility/eligibility at process startup.
            app.Synchronize(launched);
            Check(!app.catalog_.Find(launched), "hidden startup window was unexpectedly eligible");
            ShowWindow(launched, SW_SHOWNOACTIVATE);
            app.Synchronize(launched);
            const WindowToken launchedToken = app.catalog_.Find(launched)->token;
            if (openCycleBeforeSwitch)
                app.ObserveForeground(launchedToken, { GetTickCount64() });

            // Click a different window before the first Alt+Tab. Sampling only
            // that current foreground cannot recover the new window's history.
            app.Synchronize(clicked);
            app.ObserveForeground(clickedToken, { GetTickCount64() });
            app.RebuildDisplayModel();
            const auto& order = app.order_.Items();
            const bool correct = order.size() >= 3 && order[0] == clickedToken &&
                order[1] == launchedToken && app.displayModel_.IndexOf(launchedToken) == 1;
            DestroyTestApp(app, { launched, older, clicked });
            if (!correct) return false;
        }
        return true;
    }

    static bool ReappearingForegroundCanPromote()
    {
        for (const bool deferUpdates : { false, true }) {
            AppController app(nullptr);
            const HWND target = CreateTestWindow(L"AltTabC reappearing foreground");
            const HWND other = CreateTestWindow(L"AltTabC order survivor");
            const WindowToken token = CatalogToken(app, target);
            const WindowToken otherToken = CatalogToken(app, other);
            app.Synchronize(target);
            app.ObserveForeground(token, { GetTickCount64() });
            Check(app.order_.Items().front() == token, "initial foreground did not promote");

            ShowWindow(target, SW_HIDE);
            app.Synchronize(target);
            const bool removed = std::find(app.order_.Items().begin(), app.order_.Items().end(),
                                           token) == app.order_.Items().end();
            ShowWindow(target, SW_SHOWNOACTIVATE);
            if (deferUpdates) {
                app.interaction_.BeginPointer();
                app.pendingForegrounds_.push_back({ target, token, { GetTickCount64() } });
                app.Synchronize(target);
                Check(app.interaction_.SynchronizationPending(), "pointer did not defer synchronization");
                app.interaction_.EndPointer();
            }
            app.Synchronize(target);
            if (deferUpdates)
                Check(app.pendingForegrounds_.empty() && app.order_.Items().front() == token,
                      "deferred foreground did not promote when synchronization resumed");
            // The cycle-open sample sees an already re-added token as tracked.
            app.ObserveForeground(token, { GetTickCount64() }, true);
            const bool promoted = app.order_.Items().front() == token;
            const bool sameIdentity = app.catalog_.Find(target)->token == token;

            // A surviving foreground must still preserve the user's manual order.
            app.order_.MoveRelativeTo(token, otherToken);
            const auto manualOrder = app.order_.Items();
            app.Synchronize(target);
            app.ObserveForeground(token, { GetTickCount64() }, true);
            const bool manualOrderPreserved = app.order_.Items() == manualOrder;
            DestroyTestApp(app, { target, other });
            if (!removed || !promoted || !sameIdentity || !manualOrderPreserved) return false;
        }
        return true;
    }

    static bool ForegroundEventUsesCurrentWindow()
    {
        AppController app(nullptr, ExecuteControllerActivation, ObserveControllerActivation);
        const HWND source = CreateTestWindow(L"AltTabC event source");
        const HWND target = CreateTestWindow(L"AltTabC event target");
        const WindowToken token = CatalogToken(app, target);
        const ULONGLONG started = GetTickCount64();
        app.pendingActivation_.Begin(token, { started }, 1000);
        observedActivationWindow.store(source, std::memory_order_release);
        observedActivationIconic.store(false, std::memory_order_release);

        auto falseEvent = std::make_unique<AppController::PostedWindowEvent>();
        falseEvent->event = EVENT_SYSTEM_FOREGROUND;
        falseEvent->eventWindow = target;
        falseEvent->eventTick = static_cast<DWORD>(started + 1);
        app.HandleMessage(nullptr, WM_APP_WINDOW_EVENT, 0,
                          reinterpret_cast<LPARAM>(falseEvent.release()));
        const bool historicalPayloadRejected = app.pendingActivation_.Token() == token;
        app.ObserveActivationTarget(token, { GetTickCount64() });
        const bool unrelatedCurrentWindowRejected = app.pendingActivation_.Token() == token;

        observedActivationWindow.store(target, std::memory_order_release);
        observedActivationIconic.store(true, std::memory_order_release);
        app.ObserveActivationTarget(token, { GetTickCount64() });
        const bool minimizedCurrentWindowRejected = app.pendingActivation_.Token() == token;
        observedActivationIconic.store(false, std::memory_order_release);
        app.ObserveActivationTarget(token, { GetTickCount64() });
        const bool currentForegroundAccepted = !app.pendingActivation_.Token();
        DestroyTestApp(app, { source, target });
        return historicalPayloadRejected && unrelatedCurrentWindowRejected &&
               minimizedCurrentWindowRejected && currentForegroundAccepted;
    }

    static std::unique_ptr<ActivationCompletion> Completion(
        const WindowToken& token, ULONGLONG startedAt, ULONGLONG completedAt,
        ForegroundActivationStatus status = ForegroundActivationStatus::Success)
    {
        auto completion = std::make_unique<ActivationCompletion>();
        completion->token = token;
        completion->status = status;
        completion->observation = { token.hwnd, false };
        completion->startedAt = startedAt;
        completion->completedAt = completedAt;
        return completion;
    }

    static bool CompletionUsesCurrentPresentationAndDeadline()
    {
        AppController app(nullptr, ExecuteControllerActivation, ObserveControllerActivation);
        app.controller_ = CreateControllerWindow();
        const HWND target = CreateTestWindow(L"AltTabC completion target");
        const WindowToken token = CatalogToken(app, target);
        const ULONGLONG started = GetTickCount64();
        observedActivationWindow.store(nullptr, std::memory_order_release);
        observedActivationIconic.store(false, std::memory_order_release);
        app.pendingActivation_.Begin(token, { started }, kActivationDeadlineMs);

        auto historicalSuccess = Completion(token, started - 10, started - 1);
        app.HandleMessage(app.controller_, WM_APP_ACTIVATION_COMPLETE, 0,
                          reinterpret_cast<LPARAM>(historicalSuccess.release()));
        const bool historicalSuccessIgnored = app.pendingActivation_.Token() == token;

        observedActivationWindow.store(target, std::memory_order_release);
        auto historicalFailure = Completion(token, started - 10, started - 1,
                                             ForegroundActivationStatus::ExecutionFailed);
        app.HandleMessage(app.controller_, WM_APP_ACTIVATION_COMPLETE, 0,
                          reinterpret_cast<LPARAM>(historicalFailure.release()));
        const bool currentPresentationAccepted = !app.pendingActivation_.Token();

        app.pendingActivation_.Begin(token, { started - kActivationDeadlineMs },
                                     kActivationDeadlineMs);
        auto late = Completion(token, started - kActivationDeadlineMs, started - 1);
        app.HandleMessage(app.controller_, WM_APP_ACTIVATION_COMPLETE, 0,
                          reinterpret_cast<LPARAM>(late.release()));
        const bool deadlineRejected = !app.pendingActivation_.Token();
        DestroyTestApp(app, { target });
        return historicalSuccessIgnored && currentPresentationAccepted && deadlineRejected;
    }

    static bool OldFailureDoesNotStopNewSameWindowAttempt()
    {
        activationCalls.store(0, std::memory_order_release);
        observedActivationWindow.store(PendingObservationSentinel(), std::memory_order_release);
        observedActivationIconic.store(false, std::memory_order_release);
        ResetEvent(activationEntered);
        ResetEvent(activationRelease);
        AppController app(nullptr, ExecuteFailureThenPendingActivation,
                          ObserveControllerActivation);
        app.controller_ = CreateControllerWindow();
        const HWND target = CreateTestWindow(L"AltTabC repeated activation target");
        const WindowToken token = CatalogToken(app, target);
        const bool workerStarted = app.activationWorker_.Start(
            app.controller_, WM_APP_ACTIVATION_COMPLETE);
        const auto first = workerStarted ? app.RequestActivation(token, false) : std::nullopt;
        auto oldFailure = first && first->Accepted() ? TakeQueuedCompletion(app) : nullptr;
        const bool oldFailureReady = oldFailure &&
            oldFailure->status == ForegroundActivationStatus::ExecutionFailed;

        app.CancelActivation(L"new-input");
        const auto second = oldFailureReady ? app.RequestActivation(token, false) : std::nullopt;
        const bool newAttemptEntered = second && second->Accepted() &&
            WaitForSingleObject(activationEntered, 2000) == WAIT_OBJECT_0;
        const ULONGLONG currentStarted = app.pendingActivation_.StartedAt();
        const ULONGLONG currentDeadline = app.pendingActivation_.Deadline();
        if (oldFailure) {
            app.HandleMessage(app.controller_, WM_APP_ACTIVATION_COMPLETE, 0,
                              reinterpret_cast<LPARAM>(oldFailure.release()));
        }
        const auto admission = app.activationWorker_.Admission().Load();
        const bool currentWaitPreserved = newAttemptEntered &&
            app.pendingActivation_.Token() == token &&
            app.pendingActivation_.StartedAt() == currentStarted &&
            app.pendingActivation_.Deadline() == currentDeadline &&
            admission.state == ActivationAdmissionState::Busy;
        const bool watchdogPreserved =
            KillTimer(app.controller_, TIMER_ACTIVATION_WORKER_RECOVERY) != FALSE;
        if (watchdogPreserved) app.ArmActivationWorkerWatchdog();

        SetEvent(activationRelease);
        auto newCompletion = TakeQueuedCompletion(app);
        const bool retryStillAllowed = newCompletion && newCompletion->retryResult &&
            activationCalls.load(std::memory_order_acquire) == 3;
        if (newCompletion) {
            app.HandleMessage(app.controller_, WM_APP_ACTIVATION_COMPLETE, 0,
                              reinterpret_cast<LPARAM>(newCompletion.release()));
        }
        const bool resultDidNotClaimForeground = app.pendingActivation_.Token() == token;
        observedActivationWindow.store(target, std::memory_order_release);
        app.ObserveActivationTarget(token, { GetTickCount64() });
        const bool currentObservationCompleted = !app.pendingActivation_.Token();
        DestroyTestApp(app, { target });
        return oldFailureReady && currentWaitPreserved && watchdogPreserved &&
               retryStillAllowed && resultDidNotClaimForeground && currentObservationCompleted;
    }

    static bool RecoveryStateRestoresOrderAndAliases()
    {
        const HWND first = CreateTestWindow(L"AltTabC recovery state first");
        const HWND second = CreateTestWindow(L"AltTabC recovery state second");
        AppController source(nullptr);
        source.controller_ = CreateControllerWindow();
        const WindowToken firstToken = CatalogToken(source, first);
        const WindowToken secondToken = CatalogToken(source, second);
        source.order_.Restore({ secondToken, firstToken }, { firstToken, secondToken });
        source.aliases_.insert_or_assign(
            first, AppController::AliasEntry{
                firstToken, L"Recovered alias",
                NativeTitleState{ L"Original title", L"Applied title" } });
        source.userInputEnabled_.store(false, std::memory_order_release);
        source.lastAutomaticRecoveryAt_ = 12000;
        const RecoveryState state = source.CaptureRecoveryState(
            RecoveryReason::ActivationWorkerTimeout, 12345);
        const RecoveryState elevatedState = source.CaptureRecoveryState(
            RecoveryReason::UserRequestedElevation, 12400);
        source.Shutdown();

        AppController restored(nullptr);
        restored.controller_ = CreateControllerWindow();
        restored.trayWindows_.Initialize(restored.controller_);
        restored.catalog_.Synchronize();
        restored.ApplyRecoveryState(elevatedState);
        const auto& order = restored.order_.Items();
        const auto alias = restored.aliases_.find(first);
        const bool recovered = state.inputEnabled == false &&
            state.reason == RecoveryReason::ActivationWorkerTimeout &&
            state.lastAutomaticRecoveryAt == std::optional<ULONGLONG>(12345) &&
            elevatedState.reason == RecoveryReason::UserRequestedElevation &&
            elevatedState.lastAutomaticRecoveryAt == std::optional<ULONGLONG>(12000) &&
            order.size() >= 2 &&
            order[0].hwnd == second && order[1].hwnd == first &&
            alias != restored.aliases_.end() && alias->second.name == L"Recovered alias" &&
            alias->second.nativeTitle &&
            alias->second.nativeTitle->originalTitle == L"Original title" &&
            alias->second.nativeTitle->appliedTitle == L"Applied title";
        restored.Shutdown();
        DestroyWindow(first);
        DestroyWindow(second);
        return recovered;
    }

    static bool HeartbeatOnlyRecordsLiveness()
    {
        activationCalls.store(0, std::memory_order_release);
        blockActivation.store(false, std::memory_order_release);
        ResetEvent(activationEntered);
        ResetEvent(activationRelease);

        AppController app(nullptr, ExecuteControllerActivation, ObserveControllerActivation);
        app.controller_ = CreateControllerWindow();
        const HWND target = CreateTestWindow(L"AltTabC heartbeat target");
        const WindowToken token = CatalogToken(app, target);
        observedActivationWindow.store(nullptr, std::memory_order_release);
        observedActivationIconic.store(false, std::memory_order_release);
        const bool workerStarted = app.activationWorker_.Start(
            app.controller_, WM_APP_ACTIVATION_COMPLETE);
        const auto submission = workerStarted
            ? app.RequestActivation(token, false) : std::nullopt;
        const bool queued = submission && submission->Accepted() && CompletionIsQueued(app);
        app.heartbeat_.store(0, std::memory_order_release);

        app.HandleMessage(app.controller_, WM_TIMER, TIMER_HEARTBEAT, 0);
        const bool untouched = queued && app.heartbeat_.load(std::memory_order_acquire) != 0 &&
                               app.pendingActivation_.Token() == token &&
                               CompletionIsQueued(app, 0);
        observedActivationWindow.store(target, std::memory_order_release);
        const bool eventuallyHandled = DispatchCompletion(app) &&
                                       !app.pendingActivation_.Token();
        DestroyTestApp(app, { target });
        return untouched && eventuallyHandled;
    }

    static bool OverlayPointerHonorsCurrentInteraction()
    {
        AppController app(nullptr);
        app.session_.Cycle(2);
        app.overlayActive_.store(true, std::memory_order_release);
        app.menuActive_.store(true, std::memory_order_release);

        app.HandleMessage(nullptr, WM_APP_OVERLAY_POINTER, 0, 0);
        const bool menuProtected = app.overlayActive_.load(std::memory_order_acquire) &&
                                   app.session_.Mode() == SwitcherMode::Cycling;

        app.menuActive_.store(false, std::memory_order_release);
        app.pointerActiveForHook_.store(true, std::memory_order_release);
        app.HandleMessage(nullptr, WM_APP_OVERLAY_POINTER, 0, 0);
        const bool pointerProtected = app.overlayActive_.load(std::memory_order_acquire) &&
                                      app.session_.Mode() == SwitcherMode::Cycling;

        app.pointerActiveForHook_.store(false, std::memory_order_release);
        app.HandleMessage(nullptr, WM_APP_OVERLAY_POINTER, 0, 0);
        app.HandleInput({ HookAction::AltStateChanged, 0, false, 0 });
        const bool canceledOnce = !app.overlayActive_.load(std::memory_order_acquire) &&
                                  app.session_.Mode() == SwitcherMode::Closed;
        DestroyTestApp(app, {});
        return menuProtected && pointerProtected && canceledOnce;
    }

    static bool CloseButtonPreservesSelectionAndRejectsInvalidIdentity()
    {
        activationCalls.store(0, std::memory_order_release);
        AppController app(nullptr, ExecuteControllerActivation, ObserveControllerActivation);
        const HWND selected = CreateTestWindow(L"AltTabC close selected");
        const HWND source = CreateTestWindow(L"AltTabC close source");
        const WindowToken selectedToken = CatalogToken(app, selected);
        const WindowToken sourceToken = CatalogToken(app, source);
        app.displayModel_.Replace({ *app.catalog_.Find(selected), *app.catalog_.Find(source) });
        app.displayModel_.SelectIndex(0);
        app.session_.Cycle(2);
        const HWND foreground = GetForegroundWindow();
        const auto takeClose = [](HWND target) {
            MSG close{};
            return PeekMessageW(&close, target, WM_CLOSE, WM_CLOSE, PM_REMOVE) != FALSE;
        };
        const auto complete = [&](std::optional<WindowToken> down,
                                  std::optional<WindowToken> up) {
            app.OnOverlayPointerBegin();
            app.OnOverlayPointerCompleted({ PointerCompletionKind::Close, down, up });
        };

        complete(sourceToken, sourceToken);
        const bool closedOnlySource = takeClose(source) && !takeClose(source) &&
            !takeClose(selected) && app.displayModel_.SelectedToken() == selectedToken &&
            app.displayModel_.Count() == 2 && app.session_.Mode() == SwitcherMode::Cycling &&
            activationCalls.load(std::memory_order_acquire) == 0 &&
            GetForegroundWindow() == foreground;

        complete(sourceToken, selectedToken);
        complete(sourceToken, std::nullopt);
        Check(sourceToken.processCreationTime.has_value(),
              "close-button test process fingerprint was unavailable");
        WindowToken conflictingUp = sourceToken;
        conflictingUp.processCreationTime->dwLowDateTime ^= 1;
        complete(sourceToken, conflictingUp);
        WindowToken stale = sourceToken;
        ++stale.incarnation;
        complete(stale, stale);
        const bool invalidIgnored = !takeClose(source) && !takeClose(selected) &&
            app.displayModel_.SelectedToken() == selectedToken &&
            activationCalls.load(std::memory_order_acquire) == 0;
        DestroyTestApp(app, { selected, source });
        return closedOnlySource && invalidIgnored;
    }

    static bool CloseButtonAltReleaseCommitsSelectionOnce()
    {
        for (const auto [kind, altDeliveredBeforeCompletion] : {
                 std::pair{ PointerCompletionKind::Close, true },
                 std::pair{ PointerCompletionKind::Close, false },
                 std::pair{ PointerCompletionKind::Cancel, true },
                 std::pair{ PointerCompletionKind::Cancel, false } }) {
            activationCalls.store(0, std::memory_order_release);
            blockActivation.store(false, std::memory_order_release);
            ResetEvent(activationEntered);
            ResetEvent(activationRelease);
            AppController app(nullptr, ExecuteControllerActivation, ObserveControllerActivation);
            app.controller_ = CreateControllerWindow();
            const HWND selected = CreateTestWindow(L"AltTabC close Alt selected");
            const HWND source = CreateTestWindow(L"AltTabC close Alt source");
            const WindowToken selectedToken = CatalogToken(app, selected);
            const WindowToken sourceToken = CatalogToken(app, source);
            app.displayModel_.Replace({ *app.catalog_.Find(selected), *app.catalog_.Find(source) });
            app.displayModel_.SelectIndex(0);
            app.session_.Cycle(2);
            app.inputReady_.store(true, std::memory_order_release);
            observedActivationWindow.store(selected, std::memory_order_release);
            observedActivationIconic.store(false, std::memory_order_release);
            Check(app.activationWorker_.Start(app.controller_, WM_APP_ACTIVATION_COMPLETE),
                  "close-button activation worker could not start");

            app.OnOverlayPointerBegin();
            const HookEvent altUp{ HookAction::AltStateChanged, 0, true, 0 };
            if (altDeliveredBeforeCompletion) app.HandleInput(altUp);
            const bool waitingForRelease = activationCalls.load(std::memory_order_acquire) == 0 &&
                app.displayModel_.SelectedToken() == selectedToken &&
                app.session_.Mode() == SwitcherMode::Cycling;
            app.OnOverlayPointerCompleted({ kind, sourceToken, sourceToken });
            const bool lateAltStillPending = altDeliveredBeforeCompletion ||
                (activationCalls.load(std::memory_order_acquire) == 0 &&
                 app.displayModel_.SelectedToken() == selectedToken);
            if (!altDeliveredBeforeCompletion) app.HandleInput(altUp);
            MSG close{};
            const bool sourceClosePosted = PeekMessageW(&close, source, WM_CLOSE, WM_CLOSE, PM_REMOVE) != FALSE;
            const bool closePosted = sourceClosePosted == (kind == PointerCompletionKind::Close) &&
                !PeekMessageW(&close, selected, WM_CLOSE, WM_CLOSE, PM_REMOVE);
            auto completion = TakeQueuedCompletion(app);
            const bool committedSelectedOnce = completion && completion->token == selectedToken &&
                activationCalls.load(std::memory_order_acquire) == 1 &&
                app.session_.Mode() == SwitcherMode::Closed;
            if (completion)
                app.HandleMessage(app.controller_, WM_APP_ACTIVATION_COMPLETE, 0,
                                  reinterpret_cast<LPARAM>(completion.release()));
            DestroyTestApp(app, { selected, source });
            if (!waitingForRelease || !lateAltStillPending || !closePosted || !committedSelectedOnce)
                return false;
        }
        return true;
    }

    static bool ClosingSelectedWindowBeforeAltReleaseUsesOnlyLiveTargets()
    {
        for (const bool altOccurredDuringPointer : { false, true }) {
            activationCalls.store(0, std::memory_order_release);
            blockActivation.store(false, std::memory_order_release);
            ResetEvent(activationEntered);
            ResetEvent(activationRelease);
            AppController app(nullptr, ExecuteControllerActivation, ObserveControllerActivation);
            app.controller_ = CreateControllerWindow();
            const HWND selected = CreateTestWindow(L"AltTabC selected close target");
            const HWND survivor = CreateTestWindow(L"AltTabC selected close survivor");
            const WindowToken selectedToken = CatalogToken(app, selected);
            const WindowToken survivorToken = CatalogToken(app, survivor);
            app.order_.Restore({ selectedToken, survivorToken }, app.catalog_.Tokens());
            app.displayModel_.Replace({ *app.catalog_.Find(selected), *app.catalog_.Find(survivor) });
            app.displayModel_.SelectIndex(0);
            app.session_.Cycle(2);
            app.inputReady_.store(true, std::memory_order_release);
            observedActivationWindow.store(survivor, std::memory_order_release);
            observedActivationIconic.store(false, std::memory_order_release);
            Check(app.gdiPlus_.Start() && app.overlay_.Initialize(GetModuleHandleW(nullptr), app) &&
                      app.overlay_.Show(app.displayModel_.Snapshot(), selected),
                  "selected close overlay could not be initialized");
            // Keep the normal visible-overlay reconciliation path active without
            // displaying the test panel over the user's working applications.
            ShowWindow(app.overlay_.Hwnd(), SW_HIDE);
            Check(app.activationWorker_.Start(app.controller_, WM_APP_ACTIVATION_COMPLETE),
                  "selected close activation worker could not start");

            app.OnOverlayPointerBegin();
            app.OnOverlayPointerCompleted({ PointerCompletionKind::Close, selectedToken, selectedToken });
            MSG close{};
            Check(PeekMessageW(&close, selected, WM_CLOSE, WM_CLOSE, PM_REMOVE) != FALSE,
                  "selected close target did not receive WM_CLOSE");
            Check(IsWindow(selected) && app.displayModel_.SelectedToken() == selectedToken &&
                      activationCalls.load(std::memory_order_acquire) == 0,
                  "selected close request synchronously destroyed or activated its target");
            DispatchMessageW(&close);
            Check(!IsWindow(selected), "test target did not process its normal WM_CLOSE");

            auto destroyed = std::make_unique<AppController::PostedWindowEvent>();
            destroyed->event = EVENT_OBJECT_DESTROY;
            destroyed->eventWindow = selected;
            destroyed->eventTick = static_cast<DWORD>(GetTickCount64());
            app.HandleMessage(app.controller_, WM_APP_WINDOW_EVENT, 0,
                              reinterpret_cast<LPARAM>(destroyed.release()));
            Check(app.displayModel_.SelectedToken() == survivorToken,
                  "closed selected target was not replaced by the surviving selection");
            app.HandleInput({ HookAction::AltStateChanged, 0, altOccurredDuringPointer, 0 });
            bool safeCommit{};
            if (altOccurredDuringPointer) {
                // A delayed release from the gesture refers to the original,
                // now-destroyed selection and must cancel rather than retarget.
                safeCommit = activationCalls.load(std::memory_order_acquire) == 0;
            } else {
                auto completion = TakeQueuedCompletion(app);
                safeCommit = completion && completion->token == survivorToken &&
                    activationCalls.load(std::memory_order_acquire) == 1;
                if (completion)
                    app.HandleMessage(app.controller_, WM_APP_ACTIVATION_COMPLETE, 0,
                                      reinterpret_cast<LPARAM>(completion.release()));
            }
            const bool closedSession = app.session_.Mode() == SwitcherMode::Closed;
            DestroyTestApp(app, { survivor });
            if (!safeCommit || !closedSession) return false;
        }
        return true;
    }

    static bool DeadlineExpiresExactlyCurrentRequest()
    {
        activationCalls.store(0, std::memory_order_release);
        blockActivation.store(true, std::memory_order_release);
        ResetEvent(activationEntered);
        ResetEvent(activationRelease);

        AppController app(nullptr, ExecutePendingControllerActivation, ObserveControllerActivation);
        app.controller_ = CreateControllerWindow();
        const HWND target = CreateTestWindow(L"AltTabC deadline target");
        const WindowToken token = CatalogToken(app, target);
        observedActivationWindow.store(PendingObservationSentinel(), std::memory_order_release);
        observedActivationIconic.store(false, std::memory_order_release);
        const bool workerStarted = app.activationWorker_.Start(
            app.controller_, WM_APP_ACTIVATION_COMPLETE);
        const auto submission = workerStarted
            ? app.RequestActivation(token, false) : std::nullopt;
        const bool entered = submission && submission->Accepted() &&
            WaitForSingleObject(activationEntered, 2000) == WAIT_OBJECT_0;
        const bool recoveryArmed = entered &&
            KillTimer(app.controller_, TIMER_ACTIVATION_WORKER_RECOVERY) != FALSE;
        if (recoveryArmed) app.ArmActivationWorkerWatchdog();
        const bool timerDispatched = entered &&
            DispatchTimer(app, TIMER_ACTIVATION_DEADLINE, 1500);
        const bool expired = timerDispatched && !app.pendingActivation_.Token() &&
            app.activationWorker_.Admission().Load().state == ActivationAdmissionState::Busy;
        const bool recoveryStillArmed =
            KillTimer(app.controller_, TIMER_ACTIVATION_WORKER_RECOVERY) != FALSE;
        if (recoveryStillArmed) app.ArmActivationWorkerWatchdog();

        MSG duplicate{};
        Sleep(30);
        const bool timerStopped = !PeekMessageW(&duplicate, app.controller_, WM_TIMER,
                                                 WM_TIMER, PM_NOREMOVE);
        SetEvent(activationRelease);
        auto completion = TakeQueuedCompletion(app);
        const bool stopSuppressedObservation = completion &&
            completion->observation.foreground == PendingObservationSentinel() &&
            !completion->retryResult && activationCalls.load() == 1;
        if (completion) {
            app.HandleMessage(app.controller_, WM_APP_ACTIVATION_COMPLETE, 0,
                              reinterpret_cast<LPARAM>(completion.release()));
        }
        const bool completionDiscarded = stopSuppressedObservation &&
            !app.pendingActivation_.Token() &&
            !KillTimer(app.controller_, TIMER_ACTIVATION_WORKER_RECOVERY);
        DestroyTestApp(app, { target });
        return recoveryArmed && expired && recoveryStillArmed && timerStopped && completionDiscarded;
    }

    static bool DeferredCommitInvalidationRulesAreEnforced()
    {
        AppController app(nullptr);
        app.controller_ = CreateControllerWindow();
        const HWND first = CreateTestWindow(L"AltTabC deferred rule first");
        const HWND second = CreateTestWindow(L"AltTabC deferred rule second");
        const WindowToken firstToken = CatalogToken(app, first);
        const WindowToken secondToken = CatalogToken(app, second);
        const ULONGLONG now = GetTickCount64();
        const bool workerStarted = app.activationWorker_.Start(
            app.controller_, WM_APP_ACTIVATION_COMPLETE);

        app.deferredActivation_ = AppController::DeferredActivation{
            firstToken, now - kActivationDeadlineMs };
        app.ResumeDeferredActivation();
        const bool deadlineDiscarded = !app.deferredActivation_;

        app.deferredActivation_ = AppController::DeferredActivation{
            firstToken, now };
        app.inputReady_.store(true, std::memory_order_release);
        app.HandleInput({ HookAction::CycleForward, 1, false, 0 });
        const bool newCycleDiscarded = !app.deferredActivation_;

        app.deferredActivation_ = AppController::DeferredActivation{
            secondToken, now };
        DestroyWindow(second);
        app.catalog_.Invalidate(second);
        app.ResumeDeferredActivation();
        const bool destroyedTargetRejected = !app.deferredActivation_ &&
                                             !app.pendingActivation_.Token();
        DestroyTestApp(app, { first });
        return workerStarted && deadlineDiscarded && newCycleDiscarded &&
               destroyedTargetRejected;
    }

    static bool DeferredCommitUsesCurrentAdmissionAndDeadline()
    {
        activationCalls.store(0, std::memory_order_release);
        blockActivation.store(false, std::memory_order_release);
        ResetEvent(activationEntered);
        ResetEvent(activationRelease);

        AppController app(nullptr, ExecuteControllerActivation, ObserveControllerActivation);
        app.controller_ = CreateControllerWindow();
        const HWND target = CreateTestWindow(L"AltTabC delayed completion target");
        const WindowToken token = CatalogToken(app, target);
        observedActivationWindow.store(nullptr, std::memory_order_release);
        observedActivationIconic.store(false, std::memory_order_release);
        const bool workerStarted = app.activationWorker_.Start(
            app.controller_, WM_APP_ACTIVATION_COMPLETE);

        const ULONGLONG processedAt = GetTickCount64();
        const ULONGLONG blockerStartedAt =
            processedAt - kActivationDeadlineMs - 10;
        app.RememberDeferredActivation(token,
            { ActivationSubmitStatus::Busy, blockerStartedAt });
        app.ResumeDeferredActivation();
        const bool expiredAtReceipt = !app.deferredActivation_ && !app.pendingActivation_.Token();

        app.RememberDeferredActivation(token,
            { ActivationSubmitStatus::Busy, GetTickCount64() });
        app.ResumeDeferredActivation();
        const bool currentIdleSubmitted = workerStarted && !app.deferredActivation_ &&
            app.pendingActivation_.Token() == token && WaitForCalls(1);
        observedActivationWindow.store(target, std::memory_order_release);
        const bool completed = currentIdleSubmitted &&
            DispatchCompletion(app) && !app.pendingActivation_.Token();
        DestroyTestApp(app, { target });
        return expiredAtReceipt && completed;
    }

    static bool CommitTraversesWorkerMessagePath()
    {
        activationCalls.store(0, std::memory_order_release);
        blockActivation.store(false, std::memory_order_release);
        ResetEvent(activationEntered);
        ResetEvent(activationRelease);

        AppController app(nullptr, ExecuteControllerActivation, ObserveControllerActivation);
        app.controller_ = CreateControllerWindow();
        const HWND target = CreateTestWindow(L"AltTabC commit target");
        const WindowToken token = CatalogToken(app, target);
        observedActivationWindow.store(nullptr, std::memory_order_release);
        observedActivationIconic.store(false, std::memory_order_release);
        app.session_.Cycle(2);
        const bool started = app.activationWorker_.Start(
            app.controller_, WM_APP_ACTIVATION_COMPLETE);
        const bool committed = started && app.Commit(token);
        observedActivationWindow.store(target, std::memory_order_release);
        const bool dispatched = committed && DispatchCompletion(app);
        const bool completed = dispatched && !app.pendingActivation_.Token() &&
            activationCalls.load(std::memory_order_acquire) == 1 &&
            app.activationWorker_.Admission().Load().state == ActivationAdmissionState::Idle;
        DestroyTestApp(app, { target });
        return completed;
    }

    static bool BusyCommitDefersOnceAndResumes()
    {
        activationCalls.store(0, std::memory_order_release);
        blockActivation.store(true, std::memory_order_release);
        ResetEvent(activationEntered);
        ResetEvent(activationRelease);

        AppController app(nullptr, ExecuteControllerActivation, ObserveControllerActivation);
        app.controller_ = CreateControllerWindow();
        const HWND first = CreateTestWindow(L"AltTabC busy blocker");
        const HWND second = CreateTestWindow(L"AltTabC deferred target");
        const WindowToken firstToken = CatalogToken(app, first);
        const WindowToken secondToken = CatalogToken(app, second);
        observedActivationWindow.store(nullptr, std::memory_order_release);
        observedActivationIconic.store(false, std::memory_order_release);
        const bool workerStarted = app.activationWorker_.Start(
            app.controller_, WM_APP_ACTIVATION_COMPLETE);
        app.session_.Cycle(2);
        const auto firstSubmission = workerStarted
            ? app.RequestActivation(firstToken, false) : std::nullopt;
        const bool firstSubmitted = firstSubmission && firstSubmission->Accepted();
        const bool entered = firstSubmitted &&
            WaitForSingleObject(activationEntered, 2000) == WAIT_OBJECT_0;

        app.CancelActivation(L"new-cycle");
        app.session_.Close();
        app.session_.Cycle(2);
        const bool commitAccepted = entered && app.Commit(secondToken);
        SetEvent(activationRelease);
        const bool blockerCompleted = commitAccepted && DispatchCompletion(app);
        observedActivationWindow.store(second, std::memory_order_release);
        const bool resumed = blockerCompleted && DispatchCompletion(app) &&
            !app.pendingActivation_.Token() && WaitForCalls(2) &&
            activationCalls.load(std::memory_order_acquire) == 2;
        DestroyTestApp(app, { first, second });
        return resumed;
    }

    static bool BusyTrayActivationIsNotRetained()
    {
        activationCalls.store(0, std::memory_order_release);
        blockActivation.store(true, std::memory_order_release);
        ResetEvent(activationEntered);
        ResetEvent(activationRelease);

        AppController app(nullptr, ExecuteControllerActivation, ObserveControllerActivation);
        app.controller_ = CreateControllerWindow();
        const HWND first = CreateTestWindow(L"AltTabC tray blocker");
        const HWND second = CreateTestWindow(L"AltTabC tray target");
        const WindowToken firstToken = CatalogToken(app, first);
        const WindowToken secondToken = CatalogToken(app, second);
        observedActivationWindow.store(nullptr, std::memory_order_release);
        observedActivationIconic.store(false, std::memory_order_release);
        app.activationWorker_.Start(app.controller_, WM_APP_ACTIVATION_COMPLETE);
        app.RequestActivation(firstToken, false);
        const bool entered = WaitForSingleObject(activationEntered, 2000) == WAIT_OBJECT_0;
        app.CancelActivation(L"foreground-observed");
        app.HandleTrayUpdate({ false, secondToken });
        SetEvent(activationRelease);
        const bool blockerCompleted = entered && DispatchCompletion(app);
        Sleep(20);
        const bool discarded = blockerCompleted &&
            activationCalls.load(std::memory_order_acquire) == 1 &&
            !app.pendingActivation_.Token();
        DestroyTestApp(app, { first, second });
        return discarded;
    }

    static bool DragReorderProjectsOnlyNormalZOrder()
    {
        AppController app(nullptr);
        const HWND topMost = CreateTestWindow(L"AltTabC controller Z-order topmost");
        const HWND a = CreateTestWindow(L"AltTabC controller Z-order A");
        const HWND b = CreateTestWindow(L"AltTabC controller Z-order B");
        const HWND c = CreateTestWindow(L"AltTabC controller Z-order C");
        PositionForZOrderTest(topMost, HWND_TOPMOST);
        PositionForZOrderTest(c, HWND_TOP);
        PositionForZOrderTest(b, HWND_TOP);
        PositionForZOrderTest(a, HWND_TOP);

        const WindowToken topMostToken = CatalogToken(app, topMost);
        const WindowToken aToken = CatalogToken(app, a);
        const WindowToken bToken = CatalogToken(app, b);
        const WindowToken cToken = CatalogToken(app, c);
        app.order_.Synchronize({ topMostToken, aToken, bToken, cToken });
        app.RebuildDisplayModel();

        const bool normalMoved = app.ReorderPointerTargets(
            cToken, topMostToken);
        const bool normalOrderMatches =
            app.order_.Items() == std::vector<WindowToken>({
                cToken, topMostToken, aToken, bToken
            }) &&
            FilteredZOrder({ topMost, a, b, c }) ==
                std::vector<HWND>({ topMost, c, a, b }) &&
            IsTopMost(topMost) && !IsTopMost(a) && !IsTopMost(b) && !IsTopMost(c);

        const bool topMostMoved = app.ReorderPointerTargets(
            topMostToken, bToken);
        const bool topMostWasOnlyLogicallyMoved =
            app.order_.Items() == std::vector<WindowToken>({
                cToken, aToken, bToken, topMostToken
            }) &&
            FilteredZOrder({ topMost, a, b, c }) ==
                std::vector<HWND>({ topMost, c, a, b }) && IsTopMost(topMost);

        DestroyTestApp(app, { topMost, a, b, c });
        return normalMoved && normalOrderMatches && topMostMoved &&
               topMostWasOnlyLogicallyMoved;
    }

    static bool DeferProjectsOnlyNormalZOrder()
    {
        AppController app(nullptr);
        const HWND topMost = CreateTestWindow(L"AltTabC defer Z-order topmost");
        const HWND a = CreateTestWindow(L"AltTabC defer Z-order A");
        const HWND b = CreateTestWindow(L"AltTabC defer Z-order B");
        const HWND c = CreateTestWindow(L"AltTabC defer Z-order C");
        PositionForZOrderTest(topMost, HWND_TOPMOST);
        PositionForZOrderTest(c, HWND_TOP);
        PositionForZOrderTest(b, HWND_TOP);
        PositionForZOrderTest(a, HWND_TOP);

        const WindowToken topMostToken = CatalogToken(app, topMost);
        const WindowToken aToken = CatalogToken(app, a);
        const WindowToken bToken = CatalogToken(app, b);
        const WindowToken cToken = CatalogToken(app, c);
        app.order_.Synchronize({ topMostToken, aToken, bToken, cToken });
        app.ProcessMenuAction(WindowAction::Defer, aToken);

        const bool matched = app.order_.Items() == std::vector<WindowToken>({
                topMostToken, bToken, cToken, aToken
            }) &&
            FilteredZOrder({ topMost, a, b, c }) ==
                std::vector<HWND>({ topMost, b, c, a }) &&
            IsTopMost(topMost) && !IsTopMost(a) && !IsTopMost(b) && !IsTopMost(c);
        DestroyTestApp(app, { topMost, a, b, c });
        return matched;
    }

    static bool RenameScopeAffectsOnlySubsequentRenames()
    {
        AppController app(nullptr);
        const HWND target = CreateTestWindow(L"AltTabC rename original");
        const WindowToken token = CatalogToken(app, target);

        app.nativeTitleRenameEnabled_ = false;
        app.ApplyWindowName(token, L"Local alias", std::nullopt);
        wchar_t localTitle[64]{};
        GetWindowTextW(target, localTitle, 64);
        const auto localAlias = app.aliases_.find(target);
        const bool localOnly = localAlias != app.aliases_.end() &&
            localAlias->second.name == L"Local alias" && !localAlias->second.nativeTitle &&
            std::wstring_view(localTitle) == L"AltTabC rename original";

        app.nativeTitleRenameEnabled_ = true;
        wchar_t unchangedTitle[64]{};
        GetWindowTextW(target, unchangedTitle, 64);
        const bool toggleDidNotRewrite = std::wstring_view(unchangedTitle) ==
                                         L"AltTabC rename original";

        app.ApplyWindowName(token, L"Shared alias", localAlias->second.nativeTitle);
        wchar_t sharedTitle[64]{};
        GetWindowTextW(target, sharedTitle, 64);
        const auto sharedAlias = app.aliases_.find(target);
        const bool nativeApplied = std::wstring_view(sharedTitle) == L"Shared alias" &&
            sharedAlias != app.aliases_.end() && sharedAlias->second.nativeTitle &&
            sharedAlias->second.nativeTitle->originalTitle == L"AltTabC rename original";

        app.nativeTitleRenameEnabled_ = false;
        app.ApplyWindowName(token, L"Local again", sharedAlias->second.nativeTitle);
        wchar_t restoredTitle[64]{};
        GetWindowTextW(target, restoredTitle, 64);
        const auto restoredAlias = app.aliases_.find(target);
        const bool restoredToLocal = std::wstring_view(restoredTitle) ==
                                         L"AltTabC rename original" &&
            restoredAlias != app.aliases_.end() &&
            restoredAlias->second.name == L"Local again" &&
            !restoredAlias->second.nativeTitle;

        DestroyTestApp(app, { target });
        return localOnly && toggleDidNotRewrite && nativeApplied && restoredToLocal;
    }

    static bool ResetRestoresNativeTitle()
    {
        AppController app(nullptr);
        const HWND target = CreateTestWindow(L"AltTabC reset original");
        const WindowToken token = CatalogToken(app, target);
        app.nativeTitleRenameEnabled_ = true;
        app.ApplyWindowName(token, L"Shared reset alias", std::nullopt);
        app.ResetWindowName(token);

        wchar_t title[64]{};
        GetWindowTextW(target, title, 64);
        const bool restored = std::wstring_view(title) == L"AltTabC reset original" &&
                              !app.aliases_.contains(target);
        DestroyTestApp(app, { target });
        return restored;
    }

    static bool ResetPreservesAnIndependentlyChangedTitle()
    {
        AppController app(nullptr);
        const HWND target = CreateTestWindow(L"AltTabC conflict original");
        const WindowToken token = CatalogToken(app, target);
        app.nativeTitleRenameEnabled_ = true;
        app.ApplyWindowName(token, L"AltTabC applied title", std::nullopt);
        SetWindowTextW(target, L"Application changed title");
        app.ResetWindowName(token);

        wchar_t title[64]{};
        GetWindowTextW(target, title, 64);
        const bool preserved = std::wstring_view(title) == L"Application changed title" &&
                               app.aliases_.contains(target);
        DestroyTestApp(app, { target });
        return preserved;
    }
};
}

void RunAppControllerIntegrationTests()
{
    activationEntered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    activationRelease = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Check(activationEntered && activationRelease,
          "controller integration synchronization could not be created");

    Check(alttabc::AppControllerTestAccess::StartupForegroundHistorySurvivesSwitchAway(),
          "startup foreground history was lost when switching away before the first Alt+Tab");
    Check(alttabc::AppControllerTestAccess::ReappearingForegroundCanPromote(),
          "re-added foreground remained at the tail or duplicate observation undid manual order");
    Check(alttabc::AppControllerTestAccess::ForegroundEventUsesCurrentWindow(),
          "foreground handling followed historical payload instead of current presentation");
    Check(alttabc::AppControllerTestAccess::CompletionUsesCurrentPresentationAndDeadline(),
          "completion handling ignored current presentation or the current deadline");
    Check(alttabc::AppControllerTestAccess::OldFailureDoesNotStopNewSameWindowAttempt(),
          "an old failure stopped the newer wait, retry, or watchdog for the same window");
    Check(alttabc::AppControllerTestAccess::RecoveryStateRestoresOrderAndAliases(),
          "recovery state did not restore order, alias, or native title ownership");
    Check(alttabc::AppControllerTestAccess::HeartbeatOnlyRecordsLiveness(),
          "heartbeat performed activation work beyond recording liveness");
    Check(alttabc::AppControllerTestAccess::OverlayPointerHonorsCurrentInteraction(),
          "outside-click cancellation bypassed the current menu or pointer interaction");
    Check(alttabc::AppControllerTestAccess::CloseButtonPreservesSelectionAndRejectsInvalidIdentity(),
          "close button activated its source, changed selection, or accepted an invalid identity");
    Check(alttabc::AppControllerTestAccess::CloseButtonAltReleaseCommitsSelectionOnce(),
          "Alt release during a completed or cancelled close gesture did not commit selection exactly once");
    Check(alttabc::AppControllerTestAccess::ClosingSelectedWindowBeforeAltReleaseUsesOnlyLiveTargets(),
          "closing the selected window before Alt release activated a dead or unintended target");
    Check(alttabc::AppControllerTestAccess::ActiveArrowTraversesHookAndController(),
          "owned arrow did not traverse the input hook and controller safely");
    Check(alttabc::AppControllerTestAccess::ArrowControllerRejectsOtherInteractions(),
          "arrow navigation crossed a controller interaction boundary");
    Check(alttabc::AppControllerTestAccess::QueuedCharJumpDoesNotBecomeMenuCommand(),
          "queued character input became a menu command or ignored current Sticky state");
    Check(alttabc::InputHookTestAccess::OutsideClickConsumesCompleteMousePair(),
          "outside-click dismissal did not consume a complete mouse pair");
    Check(alttabc::InputHookTestAccess::ArrowFiltersUnownedInput(),
          "arrow hook captured input owned by another context");
    Check(alttabc::InputHookTestAccess::MouseMonitoringUsesInstalledState(),
          "mouse hook readiness followed an old acknowledgement instead of installed state");
    Check(alttabc::AppControllerTestAccess::DragReorderProjectsOnlyNormalZOrder(),
          "drag reorder did not project only the Normal-window Z order");
    Check(alttabc::AppControllerTestAccess::DeferProjectsOnlyNormalZOrder(),
          "defer did not project only the Normal-window Z order");
    Check(alttabc::AppControllerTestAccess::RenameScopeAffectsOnlySubsequentRenames(),
          "the tray rename scope rewrote an existing alias or failed a later rename");
    Check(alttabc::AppControllerTestAccess::ResetRestoresNativeTitle(),
          "reset did not restore a native title changed by AltTabC");
    Check(alttabc::AppControllerTestAccess::ResetPreservesAnIndependentlyChangedTitle(),
          "reset overwrote an independent native title change or discarded its alias");
    Check(alttabc::AppControllerTestAccess::DeadlineExpiresExactlyCurrentRequest(),
          "one-shot activation deadline did not expire exactly the current request");
    Check(alttabc::AppControllerTestAccess::DeferredCommitInvalidationRulesAreEnforced(),
          "deferred commit survived its deadline, a new cycle, or stale identity");
    Check(alttabc::AppControllerTestAccess::DeferredCommitUsesCurrentAdmissionAndDeadline(),
          "deferred commit ignored current worker availability or its deadline");
    Check(alttabc::AppControllerTestAccess::CommitTraversesWorkerMessagePath(),
          "commit did not traverse Controller, Worker, owned message, and completion");
    Check(alttabc::AppControllerTestAccess::BusyCommitDefersOnceAndResumes(),
          "Busy overlay commit did not resume exactly once after its blocker");
    Check(alttabc::AppControllerTestAccess::BusyTrayActivationIsNotRetained(),
          "Busy tray activation was retained and retried");
    Check(alttabc::TrayWindowManagerTestAccess::TrayCallbacksKeepDistinctTargets(),
          "tray callback ID selected another icon or reused a removed icon immediately");
    Check(alttabc::TrayWindowManagerTestAccess::RestoreResultIsDeliveredOnce(),
          "tray restore activation was not returned exactly once");
    Check(alttabc::TrayWindowManagerTestAccess::RecoveryShowRetainsTrackingUntilVisible(),
          "tray recovery discarded tracking before visibility observation");
    Check(alttabc::TrayWindowManagerTestAccess::RecoveryHandoffLeavesStoredWindowHidden(),
          "recovery handoff exposed a stored window or lost its semantic state");
    Check(alttabc::TrayWindowManagerTestAccess::RecoveryRestoreAdoptsOrSafelyShowsWindow(),
          "recovery restore neither adopted nor safely exposed its stored window");

    CloseHandle(activationRelease);
    CloseHandle(activationEntered);
    activationRelease = nullptr;
    activationEntered = nullptr;
}
