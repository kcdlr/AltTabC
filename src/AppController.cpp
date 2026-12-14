#include "AppController.h"
#include "ArrowNavigationPolicy.h"
#include "Diagnostics.h"
#include "InstallState.h"
#include "RestartProcess.h"
#include "StartupTask.h"
#include "TitleRenameSettings.h"
#include "VolumeDialog.h"
#include <algorithm>
#include <format>
#include <utility>

namespace alttabc
{
AppController* AppController::eventTarget_ = nullptr;
namespace
{
constexpr wchar_t kControllerClass[] = L"AltTabC.Controller";

constexpr std::wstring_view CommandResultName(CommandResult result) noexcept
{
    switch (result) {
    case CommandResult::Success: return L"posted";
    case CommandResult::Pending: return L"pending";
    case CommandResult::InvalidTarget: return L"invalid-target";
    case CommandResult::Failed: return L"post-failed";
    }
    return L"unknown";
}

constexpr std::wstring_view ZOrderSyncStatusName(ZOrderSyncStatus status) noexcept
{
    switch (status) {
    case ZOrderSyncStatus::QueuedUnverified: return L"queued-unverified";
    case ZOrderSyncStatus::NoOp: return L"no-op";
    case ZOrderSyncStatus::InvalidTarget: return L"invalid-target";
    case ZOrderSyncStatus::Failed: return L"failed";
    }
    return L"unknown";
}

constexpr std::wstring_view TitleCommandStatusName(TitleCommandStatus status) noexcept
{
    switch (status) {
    case TitleCommandStatus::Success: return L"success";
    case TitleCommandStatus::InvalidTarget: return L"invalid-target";
    case TitleCommandStatus::TimedOut: return L"timed-out";
    case TitleCommandStatus::Failed: return L"failed";
    }
    return L"unknown";
}

constexpr std::wstring_view LifecycleEventName(DWORD event) noexcept
{
    switch (event) {
    case EVENT_OBJECT_CREATE: return L"create";
    case EVENT_OBJECT_DESTROY: return L"destroy";
    case EVENT_OBJECT_SHOW: return L"show";
    case EVENT_OBJECT_HIDE: return L"hide";
    case EVENT_OBJECT_CLOAKED: return L"cloaked";
    case EVENT_OBJECT_UNCLOAKED: return L"uncloaked";
    default: return {};
    }
}

std::wstring DiagnosticTitle(std::wstring_view title)
{
    constexpr std::size_t kMaximumLength = 80;
    std::wstring result;
    result.reserve((std::min)(title.size(), kMaximumLength));
    for (const wchar_t character : title.substr(0, kMaximumLength)) {
        switch (character) {
        case L'\r':
        case L'\n':
        case L'\t': result.push_back(L' '); break;
        case L'"': result.append(L"\\\""); break;
        case L'\\': result.append(L"\\\\"); break;
        default: result.push_back(character); break;
        }
    }
    if (title.size() > kMaximumLength) result.append(L"...");
    return result;
}

class AtomicFlagScope
{
public:
    explicit AtomicFlagScope(std::atomic<bool>& flag) : flag_(flag)
    {
        flag_.store(true, std::memory_order_release);
    }
    ~AtomicFlagScope() { flag_.store(false, std::memory_order_release); }
    AtomicFlagScope(const AtomicFlagScope&) = delete;
    AtomicFlagScope& operator=(const AtomicFlagScope&) = delete;

private:
    std::atomic<bool>& flag_;
};

}

AppController::AppController(HINSTANCE instance, ActivationWorker::ExecuteFunction activate,
                             ActivationWorker::ObserveFunction observe)
    : instance_(instance), commands_(catalog_), activationWorker_(activate, observe),
      observeActivation_(observe),
      trayWindows_(catalog_) {}
AppController::~AppController() { Shutdown(); }

bool AppController::Initialize(const std::optional<RecoveryState>& recoveryState)
{
    Diagnostics::Log(L"process", std::format(L"start pid={} thread={}",
        GetCurrentProcessId(), GetCurrentThreadId()));
    if (!gdiPlus_.Start()) return false;
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = ControllerProc;
    wc.hInstance = instance_;
    wc.lpszClassName = kControllerClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    controller_ = CreateWindowExW(WS_EX_TOOLWINDOW, kControllerClass, L"AltTabC Controller",
                                  WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance_, this);
    if (!controller_) return false;
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    if (recoveryState) {
        userInputEnabled_.store(recoveryState->inputEnabled, std::memory_order_release);
        lastAutomaticRecoveryAt_ = recoveryState->lastAutomaticRecoveryAt;
    }
    nativeTitleRenameEnabled_ = LoadNativeTitleRenameSetting();
    startupTaskAvailable_ = IsInstalledBuild();
    const StartupTaskState startupTaskState = startupTaskAvailable_
        ? QueryStartupTaskState() : StartupTaskState::Missing;
    startupTaskEnabled_ = startupTaskState == StartupTaskState::Valid;
    tray_.SetInputEnabled(userInputEnabled_.load(std::memory_order_acquire));
    tray_.SetNativeTitleRenameEnabled(nativeTitleRenameEnabled_);
    tray_.SetStartupTaskState(startupTaskAvailable_, startupTaskEnabled_,
                              startupTaskState != StartupTaskState::Error);
    tray_.Initialize(controller_);
    if (!trayWindows_.Initialize(controller_)) return false;
    if (!InstallWinEvents()) return false;
    if (!activationWorker_.Start(controller_, WM_APP_ACTIVATION_COMPLETE)) return false;
    Synchronize();
    if (const auto* active = catalog_.FindForeground(GetForegroundWindow())) {
        const ForegroundStamp stamp{ GetTickCount64() };
        ObserveForeground(active->token, stamp, false);
    }
    if (recoveryState) ApplyRecoveryState(*recoveryState);
    if (!overlay_.Initialize(instance_, *this)) return false;
    metadata_ = std::make_unique<MetadataLoader>(controller_);
    if (!metadata_->Start()) return false;
    if (!SetTimer(controller_, TIMER_HEARTBEAT, 100, nullptr)) return false;
    heartbeat_.store(GetTickCount64(), std::memory_order_release);
    input_ = std::make_unique<InputHook>(controller_, overlay_.Hwnd(), inputReady_,
                                         userInputEnabled_,
                                         overlayActive_, menuActive_,
                                         modalDialogActive_, pointerActiveForHook_,
                                         candidateCount_, activationWorker_.Admission(), heartbeat_);
    if (!input_->Start()) {
        MessageBoxW(nullptr, L"入力フックを開始できませんでした。標準のAlt+Tabは変更していません。",
                    L"AltTabC", MB_OK | MB_ICONERROR);
        return false;
    }
    return true;
}

int AppController::Run()
{
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

void AppController::Shutdown(AppShutdownMode mode)
{
    if (shuttingDown_) return;
    shuttingDown_ = true;
    pointerActiveForHook_.store(false, std::memory_order_release);
    CancelActivation(L"shutdown");
    DiscardDeferredActivation(L"shutdown");
    activationWorker_.BeginProcessExit();
    session_.Stop();
    inputReady_.store(false, std::memory_order_release);
    if (menuActive_.load(std::memory_order_acquire)) EndMenu();
    RemoveWinEvents();
    if (input_) { input_->Stop(); input_.reset(); }
    const bool activationStopped = activationWorker_.StopForProcessExit(200);
    Diagnostics::Log(L"activation-worker",
                     activationStopped ? L"stopped" : L"still-running-at-process-exit");
    if (metadata_) { metadata_->Stop(); metadata_.reset(); }
    MSG pending{};
    while (controller_ && PeekMessageW(&pending, controller_, WM_APP_METADATA, WM_APP_METADATA, PM_REMOVE)) {
        std::unique_ptr<MetadataResult> result(reinterpret_cast<MetadataResult*>(pending.lParam));
    }
    while (controller_ && PeekMessageW(&pending, controller_, WM_APP_WINDOW_EVENT,
                                       WM_APP_WINDOW_EVENT, PM_REMOVE))
        delete reinterpret_cast<PostedWindowEvent*>(pending.lParam);
    while (controller_ && PeekMessageW(&pending, controller_, WM_APP_ACTIVATION_COMPLETE,
                                       WM_APP_ACTIVATION_COMPLETE, PM_REMOVE)) {
        auto discarded = ActivationWorker::TakeCompletion(pending.lParam);
        (void)discarded;
    }
    if (controller_) KillTimer(controller_, TIMER_ACTIVATION_WORKER_RECOVERY);
    trayWindows_.Shutdown(mode == AppShutdownMode::RecoveryHandoff
                              ? TrayShutdownMode::PreserveStoredWindows
                              : TrayShutdownMode::RestoreWindows);
    overlay_.Shutdown();
    tray_.Shutdown();
    if (controller_) {
        KillTimer(controller_, TIMER_HEARTBEAT);
        DestroyWindow(controller_);
        controller_ = nullptr;
    }
    if (instance_) UnregisterClassW(kControllerClass, instance_);
    gdiPlus_.Stop();
    Diagnostics::Log(L"process", std::format(L"stop pid={} thread={}",
        GetCurrentProcessId(), GetCurrentThreadId()));
    Diagnostics::Shutdown();
}

bool AppController::InstallWinEvents()
{
    eventTarget_ = this;
    constexpr DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, WinEventProc, 0, 0, flags);
    objectHook_ = SetWinEventHook(kFirstObservedObjectEvent, kLastObservedObjectEvent,
                                  nullptr, WinEventProc, 0, 0, flags);
    return foregroundHook_ && objectHook_;
}

void AppController::RemoveWinEvents()
{
    if (foregroundHook_) { UnhookWinEvent(foregroundHook_); foregroundHook_ = nullptr; }
    if (objectHook_) { UnhookWinEvent(objectHook_); objectHook_ = nullptr; }
    if (eventTarget_ == this) eventTarget_ = nullptr;
}

void CALLBACK AppController::WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                           LONG objectId, LONG childId, DWORD, DWORD eventTick)
{
    auto* target = eventTarget_;
    if (!target || !target->controller_ || !hwnd) return;
    if (event != EVENT_SYSTEM_FOREGROUND && (objectId != OBJID_WINDOW || childId != CHILDID_SELF)) return;
    if (event != EVENT_SYSTEM_FOREGROUND && event != EVENT_OBJECT_LOCATIONCHANGE &&
        !IsCatalogRefreshEvent(event)) return;
    auto message = std::make_unique<PostedWindowEvent>();
    message->event = event;
    message->eventWindow = hwnd;
    message->eventTick = eventTick;
    if (PostMessageW(target->controller_, WM_APP_WINDOW_EVENT, 0,
                     reinterpret_cast<LPARAM>(message.get()))) message.release();
}

AppController::CatalogForeground AppController::RefreshCatalog(HWND foreground,
                                                               std::wstring_view cause)
{
    catalog_.Synchronize();
    CatalogForeground active;
    if (const auto* item = catalog_.FindForeground(foreground)) {
        active.token = item->token;
        active.wasTracked = std::ranges::find(order_.Items(), item->token) != order_.Items().end();
    }

    const auto candidates = catalog_.Tokens();
    const auto previousOrder = Diagnostics::Enabled()
        ? std::optional(order_.Items()) : std::nullopt;
    order_.Synchronize(candidates);
    eventState_.RetainForeground(order_.Items());
    if (previousOrder) LogListOrderChange(cause, *previousOrder);
    candidateCount_.store(order_.Items().size(), std::memory_order_release);

    metadataLedger_.Retain(candidates);
    overlay_.RetainMetadata(candidates);
    if (metadata_) metadata_->Retain(candidates);
    return active;
}

void AppController::Synchronize(HWND foreground)
{
    if (interaction_.DefersModelUpdates()) { interaction_.DeferSynchronization(); return; }
    const ForegroundStamp foregroundStamp{ GetTickCount64() };
    const auto selected = displayModel_.SelectedToken();
    const auto oldIndex = displayModel_.SelectedIndex();
    const auto active = RefreshCatalog(foreground, L"catalog-sync");
    for (const auto& observation : pendingForegrounds_) {
        const WindowItem* item = observation.token ? catalog_.Resolve(*observation.token)
                                                   : catalog_.FindForeground(observation.hwnd);
        if (item) ObserveForeground(item->token, observation.stamp);
    }
    pendingForegrounds_.clear();
    // FOREGROUND may arrive before SHOW/UNCLOAKED makes a startup window
    // eligible. Record it here while it is still foreground, rather than
    // waiting for a cycle-open sample after the user may have switched away.
    if (active.token && !active.wasTracked)
        ObserveForeground(*active.token, foregroundStamp, false);
    interaction_.AppliedSynchronization();
    if (overlay_.Visible()) RefreshOverlay(selected, oldIndex);
}

void AppController::PruneStaleAliases()
{
    for (auto alias = aliases_.begin(); alias != aliases_.end();) {
        if (!catalog_.ValidateIdentity(alias->second.token)) alias = aliases_.erase(alias);
        else ++alias;
    }
}

std::vector<WindowItem> AppController::BuildDisplayItems() const
{
    std::vector<WindowItem> items;
    items.reserve(order_.Items().size());
    for (const auto& token : order_.Items()) {
        if (const auto* item = catalog_.Resolve(token)) {
            WindowItem displayItem = *item;
            if (const auto alias = aliases_.find(token.hwnd); alias != aliases_.end())
                displayItem.title = alias->second.name;
            items.push_back(std::move(displayItem));
        }
    }
    return items;
}

void AppController::RebuildDisplayModel(std::optional<WindowToken> preferred,
                                        std::optional<std::size_t> fallbackIndex)
{
    PruneStaleAliases();
    auto items = BuildDisplayItems();
    displayModel_.Replace(std::move(items), std::move(preferred), fallbackIndex);
}

void AppController::RefreshOverlay(std::optional<WindowToken> preferred,
                                   std::optional<std::size_t> fallbackIndex)
{
    RebuildDisplayModel(std::move(preferred), fallbackIndex);
    const auto& snapshot = displayModel_.Snapshot();
    if (snapshot.items.empty()) {
        pointerActiveForHook_.store(false, std::memory_order_release);
        interaction_.EndPointer();
        HideOverlay();
        session_.Close();
        displayModel_.Clear();
        return;
    }
    overlay_.Update(snapshot);
    RequestVisibleMetadata();
}

void AppController::RequestVisibleMetadata()
{
    if (!metadata_) return;
    for (const auto& token : overlay_.VisibleTokens())
        if (metadataLedger_.Begin(token)) metadata_->Request(token);
}

void AppController::HandleInput(HookEvent event)
{
    const HookAction action = event.action;
    if (shuttingDown_ || !inputReady_.load(std::memory_order_acquire) ||
        !userInputEnabled_.load(std::memory_order_acquire)) return;
    Diagnostics::Log(L"input", std::format(L"action={} alt={} pointer={} sourceTick={}",
        static_cast<LPARAM>(event.action), event.altMask,
        event.pointerActive, event.timestamp));
    if (action == HookAction::CycleForward || action == HookAction::CycleBackward) {
        HandleCycle(action == HookAction::CycleForward);
        return;
    }
    switch (action) {
    case HookAction::AltStateChanged:
        if (event.altMask == 0 && session_.Mode() == SwitcherMode::Cycling) {
            const auto decision = eventState_.ResolveAltRelease(
                event.pointerActive, interaction_.PointerActive(), displayModel_.SelectedToken());
            if (decision.disposition == PointerAltDisposition::Commit) {
                if (decision.target && catalog_.Resolve(*decision.target)) Commit(*decision.target);
                else Execute(SessionAction::Cancel);
                break;
            }
            if (decision.disposition == PointerAltDisposition::Cancel) {
                Execute(SessionAction::Cancel);
                break;
            }
            if (decision.disposition == PointerAltDisposition::Defer) {
                Execute(session_.AltStateChanged(false, true));
                break;
            }
        }
        Execute(session_.AltStateChanged(event.altMask != 0, event.pointerActive));
        break;
    case HookAction::Escape:
        Execute(session_.Escape());
        break;
    case HookAction::Enter: Execute(session_.Enter()); break;
    default: break;
    }
}

void AppController::PrepareCycle(HWND foreground)
{
    CancelActivation(L"new-cycle");
    DiscardDeferredActivation(L"new-cycle");
    eventState_.ClearDeferredCommit();
    eventState_.ClearPointerCompletion();
    sessionAnchor_ = foreground;

    const auto active = RefreshCatalog(foreground, L"cycle-open-sync");
    const auto foregroundIndex = [&] {
        const auto& items = order_.Items();
        if (!active.token) return items.size();
        const auto found = std::ranges::find(items, *active.token);
        return static_cast<std::size_t>(found - items.begin());
    };
    const bool logging = Diagnostics::Enabled();
    const auto before = logging ? foregroundIndex() : 0;
    if (active.token)
        ObserveForeground(*active.token, { GetTickCount64() }, active.wasTracked);
    if (logging) {
        const HWND mapped = active.token ? active.token->hwnd : nullptr;
        Diagnostics::Log(L"cycle-open", std::format(
            L"foreground={:#x} mapped={:#x} tracked={} indexBefore={} indexAfter={} count={}",
            reinterpret_cast<std::uintptr_t>(foreground),
            reinterpret_cast<std::uintptr_t>(mapped), active.wasTracked,
            before, foregroundIndex(), order_.Items().size()));
    }
    RebuildDisplayModel();
}

void AppController::HandleCycle(bool forward)
{
    const HWND foreground = GetForegroundWindow();
    if (!overlay_.Visible()) PrepareCycle(foreground);
    std::size_t foregroundIndex{};
    if (const auto* active = catalog_.FindForeground(foreground)) {
        if (const auto found = displayModel_.IndexOf(active->token)) foregroundIndex = *found;
    }
    const SessionAction cycleAction = session_.Cycle(displayModel_.Count());
    if (cycleAction == SessionAction::Show) displayModel_.BeginCycle(foregroundIndex, forward);
    else if (cycleAction == SessionAction::Refresh) displayModel_.Advance(forward);
    if (const auto selected = displayModel_.SelectedToken()) {
        Diagnostics::Log(L"cycle-view", std::format(
            L"direction={} selectedHwnd={:#x} incarnation={} index={} count={}",
            forward ? L"forward" : L"backward",
            reinterpret_cast<std::uintptr_t>(selected->hwnd), selected->incarnation,
            displayModel_.SelectedIndex(), displayModel_.Count()));
    }
    Execute(cycleAction);
}

void AppController::HandleCharJump(DWORD vkCode)
{
    if (shuttingDown_ || !inputReady_.load(std::memory_order_acquire) ||
        !userInputEnabled_.load(std::memory_order_acquire) ||
        !overlayActive_.load(std::memory_order_acquire) ||
        menuActive_.load(std::memory_order_acquire) ||
        modalDialogActive_.load(std::memory_order_acquire) ||
        interaction_.DefersModelUpdates()) return;
    const auto mode = session_.Mode();
    if (mode != SwitcherMode::Cycling && mode != SwitcherMode::Sticky) return;

    const wchar_t ch = static_cast<wchar_t>(vkCode);
    const std::size_t searchFrom =
        (ch == charJumpLastChar_) ? charJumpLastIndex_ : displayModel_.SelectedIndex();
    const auto match = displayModel_.FindByTitleChar(ch, searchFrom);
    if (!match) return;

    charJumpLastChar_ = ch;
    charJumpLastIndex_ = *match;
    displayModel_.SelectIndex(*match);
    overlay_.SetSelected(*match);
    RequestVisibleMetadata();
    Diagnostics::Log(L"char-jump", std::format(L"char={} index={} count={}",
        ch, *match, displayModel_.Count()));
}

void AppController::HandleArrowNavigation(DWORD virtualKey, ArrowMessageContext context)
{
    if (shuttingDown_ || !inputReady_.load(std::memory_order_acquire) ||
        !userInputEnabled_.load(std::memory_order_acquire) ||
        !overlayActive_.load(std::memory_order_acquire) ||
        context.pointerActive ||
        menuActive_.load(std::memory_order_acquire) ||
        modalDialogActive_.load(std::memory_order_acquire) ||
        interaction_.DefersModelUpdates()) return;
    const auto mode = session_.Mode();
    if (mode != SwitcherMode::Cycling && mode != SwitcherMode::Sticky) return;

    const std::size_t selected = displayModel_.SelectedIndex();
    const std::size_t next = NextGridArrowIndex(
        virtualKey, selected, displayModel_.Count(), overlay_.Columns());
    if (next == selected) return;
    displayModel_.SelectIndex(next);
    overlay_.SetSelected(next);
    RequestVisibleMetadata();
    Diagnostics::Log(L"arrow-view", std::format(L"key={} index={} count={}",
        virtualKey, next, displayModel_.Count()));
}

void AppController::Execute(SessionAction action)
{
    switch (action) {
    case SessionAction::Show: {
        const auto& snapshot = displayModel_.Snapshot();
        if (snapshot.items.empty()) { session_.Close(); return; }
        (void)ArmMouseMonitoring(L"overlay-show");
        overlayActive_.store(true, std::memory_order_release);
        if (overlay_.Show(snapshot, sessionAnchor_)) {
            RequestVisibleMetadata();
        } else {
            HideOverlay();
        }
        break;
    }
    case SessionAction::Refresh:
        overlay_.SetSelected(displayModel_.SelectedIndex());
        RequestVisibleMetadata();
        break;
    case SessionAction::Commit:
        eventState_.ClearDeferredCommit();
        eventState_.ClearPointerCompletion();
        pointerActiveForHook_.store(false, std::memory_order_release);
        if (const auto token = displayModel_.SelectedToken()) Commit(*token);
        else {
            HideOverlay();
            session_.Close();
            displayModel_.Clear();
        }
        break;
    case SessionAction::Cancel:
        CancelActivation(L"cancel");
        DiscardDeferredActivation(L"cancel");
        eventState_.ClearDeferredCommit();
        eventState_.ClearPointerCompletion();
        pointerActiveForHook_.store(false, std::memory_order_release);
        interaction_.EndPointer();
        HideOverlay(); session_.Close();
        displayModel_.Clear(); sessionAnchor_ = nullptr; break;
    default: break;
    }
}

bool AppController::Commit(const WindowToken& token)
{
    if (!catalog_.Resolve(token)) return false;
    Diagnostics::Log(L"commit", std::format(L"selectedHwnd={:#x}",
        reinterpret_cast<std::uintptr_t>(token.hwnd)));
    const auto submission = RequestActivation(token, true);
    if (submission && submission->status == ActivationSubmitStatus::Busy)
        RememberDeferredActivation(token, *submission);
    else if (submission && submission->status == ActivationSubmitStatus::Terminal)
        Diagnostics::Log(L"activation", L"discard-terminal-commit");
    CompleteCommitUi();
    return true;
}

void AppController::HideOverlay()
{
    // Release keyboard ownership before the visual hide. Once closing starts,
    // subsequent Escape/Enter input belongs to the foreground application.
    overlayActive_.store(false, std::memory_order_release);
    if (input_) input_->StopMouseMonitoring();
    overlay_.Hide();
    charJumpLastChar_ = 0;
    charJumpLastIndex_ = 0;
}

bool AppController::ArmMouseMonitoring(std::wstring_view origin)
{
    if (!input_) return false;
    if (input_->MouseMonitoringActive()) return true;
    const ULONGLONG startedAt = GetTickCount64();
    const bool armed = input_->StartMouseMonitoring();
    Diagnostics::Log(L"mouse-hook", std::format(
        L"origin={} status={} elapsedMs={}", origin, armed ? L"armed" : L"unavailable",
        GetTickCount64() - startedAt));
    return armed;
}

void AppController::CompleteCommitUi()
{
    eventState_.ClearDeferredCommit();
    eventState_.ClearPointerCompletion();
    pointerActiveForHook_.store(false, std::memory_order_release);
    interaction_.EndPointer();
    HideOverlay();
    session_.Close();
    displayModel_.Clear();
    sessionAnchor_ = nullptr;
}

void AppController::CancelActivation(std::wstring_view reason)
{
    if (!pendingActivation_.Token()) return;
    const auto target = *pendingActivation_.Token();
    if (!pendingActivation_.Cancel()) return;
    if (controller_) KillTimer(controller_, TIMER_ACTIVATION_DEADLINE);
    activationWorker_.StopFurtherAttempts();
    Diagnostics::Log(L"activation", std::format(L"cancel hwnd={:#x} reason={}",
        reinterpret_cast<std::uintptr_t>(target.hwnd), reason));
}

std::optional<ActivationSubmitResult> AppController::RequestActivation(
    const WindowToken& token, bool requireEligibility)
{
    if (pendingActivation_.Token()) return std::nullopt;
    if (!catalog_.ValidateIdentity(token) || (requireEligibility && !catalog_.Resolve(token))) {
        Diagnostics::Log(L"activation", L"invalid-target");
        return std::nullopt;
    }
    const ForegroundStamp started{ GetTickCount64() };
    pendingActivation_.Begin(token, started, kActivationDeadlineMs);
    if (!ArmActivationDeadlineTimer()) {
        pendingActivation_.Cancel();
        Diagnostics::Log(L"activation", L"deadline-timer-unavailable");
        return std::nullopt;
    }
    const auto submission = activationWorker_.TrySubmit({ token, started.occurredAt });
    if (!submission.Accepted()) {
        // This target never became worker work. Clear only its Controller wait.
        pendingActivation_.Cancel();
        if (controller_) KillTimer(controller_, TIMER_ACTIVATION_DEADLINE);
        Diagnostics::Log(L"activation", std::format(
            L"rejected hwnd={:#x} status={} blockerStarted={}",
            reinterpret_cast<std::uintptr_t>(token.hwnd), static_cast<int>(submission.status),
            submission.blockingStartedAt));
        return submission;
    }
    if (!ArmActivationWorkerWatchdog())
        Diagnostics::Log(L"activation-watchdog", std::format(
            L"timer-unavailable start={}", started.occurredAt));
    return submission;
}

void AppController::HandleActivationCompletion(LPARAM payload)
{
    auto completion = ActivationWorker::TakeCompletion(payload);
    if (!completion) return;
    const auto logAttempt = [&](std::wstring_view phase, const ForegroundRequestResult& result) {
        Diagnostics::Log(L"activation-attempt", std::format(
            L"hwnd={:#x} workerStart={} phase={} status={} observed={:#x} iconic={} restoreAttempted={} attachAttempted={} attached={} detached={} bring={} api={} restoreMs={} attachMs={} bringMs={} foregroundMs={} detachMs={} totalMs={}",
            reinterpret_cast<std::uintptr_t>(completion->token.hwnd), completion->startedAt,
            phase, static_cast<int>(result.status),
            reinterpret_cast<std::uintptr_t>(result.observation.foreground),
            result.observation.targetIconic, result.restoreAttempted,
            result.attachAttempted, result.attachedInput,
            result.detachedInput, result.broughtToTop, result.apiAccepted,
            result.restoreMs, result.attachMs, result.bringMs, result.foregroundMs,
            result.detachMs, result.totalMs));
    };
    logAttempt(L"initial", completion->initialResult);
    if (completion->retryResult) logAttempt(L"retry", *completion->retryResult);
    if (shuttingDown_) return;
    // The payload describes finished work. Decisions concern the current target
    // and live worker state, including when another request has already started.
    if (pendingActivation_.Token()) {
        const auto target = *pendingActivation_.Token();
        ObserveActivationTarget(target, { GetTickCount64() });
    }
    ArmActivationWorkerWatchdog();
    ResumeDeferredActivation();
}

bool AppController::ArmActivationDeadlineTimer()
{
    if (!controller_ || !pendingActivation_.Token()) return false;
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG remaining = pendingActivation_.Deadline() > now
        ? pendingActivation_.Deadline() - now
        : 1;
    const UINT interval = static_cast<UINT>((std::min<ULONGLONG>)(remaining, USER_TIMER_MAXIMUM));
    return SetTimer(controller_, TIMER_ACTIVATION_DEADLINE, interval, nullptr) != 0;
}

void AppController::ProcessActivationDeadline()
{
    if (controller_) KillTimer(controller_, TIMER_ACTIVATION_DEADLINE);
    if (!pendingActivation_.Token()) return;
    const WindowToken token = *pendingActivation_.Token();
    const ULONGLONG now = GetTickCount64();
    if (!catalog_.ValidateIdentity(token)) {
        CancelActivation(L"identity-invalid");
    } else {
        ObserveActivationTarget(token, { now });
        if (pendingActivation_.Token() && !ArmActivationDeadlineTimer())
            CancelActivation(L"deadline-timer-unavailable");
    }
}

void AppController::RememberDeferredActivation(const WindowToken& token,
                                               const ActivationSubmitResult& blocker)
{
    DiscardDeferredActivation(L"superseded");
    if (blocker.status != ActivationSubmitStatus::Busy) return;

    const ULONGLONG deadline = blocker.blockingStartedAt + kActivationDeadlineMs;

    deferredActivation_ = DeferredActivation{ token, blocker.blockingStartedAt };
    Diagnostics::Log(L"activation", std::format(
        L"deferred hwnd={:#x} deadline={}", reinterpret_cast<std::uintptr_t>(token.hwnd), deadline));
}

void AppController::DiscardDeferredActivation(std::wstring_view reason)
{
    if (!deferredActivation_) return;
    Diagnostics::Log(L"activation", std::format(
        L"discard-deferred hwnd={:#x} reason={}",
        reinterpret_cast<std::uintptr_t>(deferredActivation_->target.hwnd), reason));
    deferredActivation_.reset();
}

void AppController::ResumeDeferredActivation()
{
    if (!deferredActivation_) return;
    const DeferredActivation deferred = *deferredActivation_;
    const auto admission = activationWorker_.Admission().Load();
    if (GetTickCount64() >= deferred.Deadline() || shuttingDown_ ||
        session_.Mode() != SwitcherMode::Closed || !catalog_.Resolve(deferred.target) ||
        admission.state == ActivationAdmissionState::Terminal) {
        DiscardDeferredActivation(L"unavailable");
        return;
    }
    if (admission.state == ActivationAdmissionState::Busy || pendingActivation_.Token()) return;
    DiscardDeferredActivation(L"worker-idle");
    const auto submission = RequestActivation(deferred.target, true);
    Diagnostics::Log(L"activation", std::format(
        L"resume-deferred hwnd={:#x} accepted={}", reinterpret_cast<std::uintptr_t>(deferred.target.hwnd),
        submission && submission->Accepted()));
}

void AppController::HandleTrayUpdate(TrayUpdate update)
{
    if (update.changed) Synchronize();
    if (update.activation) RequestTrayActivation(*update.activation);
}

void AppController::RequestTrayActivation(const WindowToken& token)
{
    if (shuttingDown_ || pendingActivation_.Token() || deferredActivation_ ||
        session_.Mode() != SwitcherMode::Closed || overlay_.Visible() ||
        !catalog_.ValidateIdentity(token)) {
        Diagnostics::Log(L"activation", L"discard-tray-activation");
        return;
    }
    const auto submission = RequestActivation(token, false);
    Diagnostics::Log(L"activation", std::format(
        L"tray-activation accepted={}", submission && submission->Accepted()));
}

void AppController::ObserveForeground(const WindowToken& token, ForegroundStamp stamp,
                                      bool wasTracked)
{
    if (!catalog_.ValidateIdentity(token)) return;
    if (eventState_.ObserveForeground(token, stamp, wasTracked)) {
        const auto previousOrder = Diagnostics::Enabled()
            ? std::optional(order_.Items()) : std::nullopt;
        order_.RecordActivation(token);
        if (previousOrder) LogListOrderChange(L"foreground", *previousOrder, &token);
    }
    ObserveActivationTarget(token, { GetTickCount64() });
}

void AppController::ObserveActivationTarget(const WindowToken& token, ForegroundStamp stamp)
{
    if (!catalog_.ValidateIdentity(token)) return;
    if (!pendingActivation_.Token()) return;
    const ULONGLONG startedAt = pendingActivation_.StartedAt();
    const TargetPresentation presentation = observeActivation_(token);
    if (!presentation.Presents(token) && stamp.occurredAt < pendingActivation_.Deadline()) {
        Diagnostics::Log(L"activation", std::format(
            L"wait-target hwnd={:#x} observedHwnd={:#x} iconic={} observedAt={}",
            reinterpret_cast<std::uintptr_t>(token.hwnd),
            reinterpret_cast<std::uintptr_t>(presentation.foreground),
            presentation.targetIconic, stamp.occurredAt));
        return;
    }
    const auto observation = pendingActivation_.Observe(token, stamp);
    if (observation == ActivationObservation::Succeeded) {
        if (controller_) KillTimer(controller_, TIMER_ACTIVATION_DEADLINE);
        activationWorker_.StopFurtherAttempts();
        Diagnostics::Log(L"activation", std::format(
            L"success start={} observedHwnd={:#x} observedAt={}",
            startedAt, reinterpret_cast<std::uintptr_t>(token.hwnd),
            stamp.occurredAt));
    } else if (observation == ActivationObservation::Expired) {
        if (controller_) KillTimer(controller_, TIMER_ACTIVATION_DEADLINE);
        activationWorker_.StopFurtherAttempts();
        Diagnostics::Log(L"activation", std::format(L"late start={} observedAt={}",
            startedAt, stamp.occurredAt));
    }
}

bool AppController::CommitPointerTarget(const WindowToken& token)
{
    if (!catalog_.Resolve(token)) return false;
    return Commit(token);
}

bool AppController::ReorderPointerTargets(const WindowToken& source, const WindowToken& target)
{
    if (!displayModel_.IndexOf(source) || !displayModel_.IndexOf(target) ||
        !catalog_.Resolve(source) || !catalog_.Resolve(target)) return false;
    const auto selected = displayModel_.SelectedToken();
    const auto previousOrder = Diagnostics::Enabled()
        ? std::optional(order_.Items()) : std::nullopt;
    if (!order_.MoveRelativeTo(source, target)) return false;
    MatchRuntimeZOrder(source, L"drag");
    RefreshOverlay(selected);
    if (previousOrder) LogListOrderChange(L"drag", *previousOrder, &source, &target);
    return true;
}

void AppController::MatchRuntimeZOrder(const WindowToken& source, std::wstring_view origin)
{
    const ZOrderSyncResult result = commands_.MatchRuntimeZOrder(source, order_.Items());
    Diagnostics::Log(L"z-order", std::format(
        L"origin={} hwnd={:#x} incarnation={} result={} insertAfter={:#x} error={}",
        origin, reinterpret_cast<std::uintptr_t>(source.hwnd), source.incarnation,
        ZOrderSyncStatusName(result.status),
        reinterpret_cast<std::uintptr_t>(result.insertAfter), result.error));
}

void AppController::LogListOrderChange(std::wstring_view cause,
                                       const std::vector<WindowToken>& previous,
                                       const WindowToken* source,
                                       const WindowToken* target) const
{
    const auto& current = order_.Items();
    if (previous == current) return;
    std::wstring detail = std::format(L"cause={} count={}", cause, current.size());
    if (source)
        detail.append(std::format(L" source={:#x}/{}",
            reinterpret_cast<std::uintptr_t>(source->hwnd), source->incarnation));
    if (target)
        detail.append(std::format(L" target={:#x}/{}",
            reinterpret_cast<std::uintptr_t>(target->hwnd), target->incarnation));
    detail.append(L" before=[");
    for (std::size_t index = 0; index < previous.size(); ++index) {
        if (index) detail.push_back(L',');
        detail.append(std::format(L"{:#x}/{}",
            reinterpret_cast<std::uintptr_t>(previous[index].hwnd),
            previous[index].incarnation));
    }
    detail.append(L"] items=[");
    for (std::size_t index = 0; index < current.size(); ++index) {
        const auto& token = current[index];
        const auto* item = catalog_.Resolve(token);
        std::wstring_view title = item ? std::wstring_view(item->title) : L"(unresolved)";
        if (const auto alias = aliases_.find(token.hwnd);
            alias != aliases_.end() && alias->second.token == token)
            title = alias->second.name;
        if (index) detail.append(L", ");
        detail.append(std::format(L"{}:{:#x}/{}:{}:\"{}\"", index,
            reinterpret_cast<std::uintptr_t>(token.hwnd), token.incarnation,
            item && item->topMost ? L"T" : L"N", DiagnosticTitle(title)));
    }
    detail.push_back(L']');
    Diagnostics::Log(L"list-order", detail);
}

void AppController::ShowPointerContextMenu(const WindowToken& token, POINT screenPoint)
{
    const auto* item = catalog_.Resolve(token);
    if (!item) { Synchronize(); return; }
    if (!ArmMouseMonitoring(L"tile-menu")) {
        overlay_.ShowFeedback(token, L"メニューを開けません", 1500);
        return;
    }

    WindowItem menuItem = *item;
    bool hasAlias = false;
    if (auto alias = aliases_.find(token.hwnd); alias != aliases_.end()) {
        if (alias->second.token == token) {
            menuItem.title = alias->second.name;
            hasAlias = true;
        } else {
            aliases_.erase(alias);
        }
    }

    const auto audioState = WindowAudio(catalog_, token).ReadState();
    activeMenuHasAlias_ = hasAlias;
    activeMenuHasAudio_ = audioState.sessionCount != 0;
    pendingMenuAction_.reset();
    Diagnostics::Log(L"menu", std::format(L"opened hasAlias={} hwnd={:#x}",
        hasAlias, reinterpret_cast<std::uintptr_t>(token.hwnd)));
    menuActive_.store(true, std::memory_order_release);
    interaction_.SetMenuActive(true);
    session_.EnterMenu();
    eventState_.ClearDeferredCommit();
    if (GetCapture() == overlay_.Hwnd()) ReleaseCapture();
    WindowAction action = menu_.ShowTileMenu(overlay_.Hwnd(), screenPoint, menuItem, hasAlias, audioState);
    menuActive_.store(false, std::memory_order_release);
    interaction_.SetMenuActive(false);
    if (action == WindowAction::None && pendingMenuAction_) action = *pendingMenuAction_;
    pendingMenuAction_.reset();
    activeMenuHasAlias_ = false;
    activeMenuHasAudio_ = false;
    ProcessMenuAction(action, token);
    if (shuttingDown_) return;
    session_.MenuFinished(input_ && input_->AltMask() != 0);
    if (interaction_.SynchronizationPending()) Synchronize(); else RefreshOverlay(displayModel_.SelectedToken());
}

void AppController::RequestMenuCommand(MenuCommand command)
{
    if (!menuActive_.load(std::memory_order_acquire) || pendingMenuAction_)
        return;
    const WindowAction action = WindowActionFromMenuCommand(command);
    if (action == WindowAction::None || !IsMenuCommandEnabled(command, activeMenuHasAlias_, activeMenuHasAudio_))
        return;
    pendingMenuAction_ = action;
    Diagnostics::Log(L"menu", std::format(L"access-key command={}", static_cast<LPARAM>(command)));
    EndMenu();
}

void AppController::HandleMenuPointer(POINT screenPoint)
{
    if (!menuActive_.load(std::memory_order_acquire)) return;
    Diagnostics::Log(L"menu", std::format(L"outside-click x={} y={}", screenPoint.x, screenPoint.y));
    EndMenu();
}

void AppController::HandleOverlayPointer()
{
    if (!overlayActive_.load(std::memory_order_acquire) ||
        menuActive_.load(std::memory_order_acquire) ||
        modalDialogActive_.load(std::memory_order_acquire) ||
        pointerActiveForHook_.load(std::memory_order_acquire))
        return;
    Diagnostics::Log(L"overlay", L"outside-click");
    Execute(SessionAction::Cancel);
}

void AppController::ProcessMenuAction(WindowAction action, const WindowToken& token)
{
    const auto* item = catalog_.Resolve(token);
    if (!item) { interaction_.DeferSynchronization(); return; }
    if (const auto percent = VolumePercentFromAction(action)) {
        WindowAudio audio(catalog_, token);
        const auto result = audio.SetVolume(*percent);
        overlay_.ShowFeedback(token, FAILED(result.error)
            ? (result.changed ? L"一部の音量を変更できません" : L"音量を変更できません")
            : (result.changed ? std::format(L"音量 {}%", *percent) : L"音声セッションがありません"), 1500);
        return;
    }
    switch (action) {
    case WindowAction::VolumeSlider: {
        std::wstring title = item->title;
        if (const auto alias = aliases_.find(token.hwnd);
            alias != aliases_.end() && alias->second.token == token)
            title = alias->second.name;
        WindowAudio audio(catalog_, token);
        bool opened = false;
        {
            AtomicFlagScope dialogScope(modalDialogActive_);
            if (input_) input_->StopMouseMonitoring();
            opened = ShowVolumeDialog(overlay_.Hwnd(), title, audio);
            if (!shuttingDown_ && overlayActive_.load(std::memory_order_acquire) && overlay_.Visible())
                (void)ArmMouseMonitoring(L"volume-finished");
        }
        if (!opened) overlay_.ShowFeedback(token, L"音量調整を開けません", 1500);
        break;
    }
    case WindowAction::ToggleMute: {
        WindowAudio audio(catalog_, token);
        const auto result = audio.ToggleMute();
        const auto state = audio.ReadState();
        overlay_.ShowFeedback(token, FAILED(result.error)
            ? (result.changed ? L"一部のミュートを変更できません" : L"ミュートを変更できません")
            : (!result.changed ? L"音声セッションがありません"
                               : (state.allMuted ? L"ミュート" : L"ミュート解除")), 1500);
        break;
    }
    case WindowAction::Rename: {
        std::wstring currentName = item->title;
        std::optional<NativeTitleState> previousNativeTitle;
        if (const auto alias = aliases_.find(token.hwnd);
            alias != aliases_.end() && alias->second.token == token) {
            currentName = alias->second.name;
            previousNativeTitle = alias->second.nativeTitle;
        }
        std::optional<std::wstring> name;
        {
            AtomicFlagScope dialogScope(modalDialogActive_);
            if (input_) input_->StopMouseMonitoring();
            name = menu_.PromptForName(overlay_.Hwnd(), currentName);
            if (!shuttingDown_ && overlayActive_.load(std::memory_order_acquire) &&
                overlay_.Visible())
                (void)ArmMouseMonitoring(L"rename-finished");
        }
        if (name) ApplyWindowName(token, std::move(*name), std::move(previousNativeTitle));
        break;
    }
    case WindowAction::ResetName: ResetWindowName(token); break;
    case WindowAction::Defer: {
        const auto previousOrder = Diagnostics::Enabled()
            ? std::optional(order_.Items()) : std::nullopt;
        if (order_.Defer(token)) {
            MatchRuntimeZOrder(token, L"defer");
            if (previousOrder) LogListOrderChange(L"defer", *previousOrder, &token);
        }
        break;
    }
    case WindowAction::StoreToTray: {
        std::wstring displayTitle = item->title;
        if (const auto alias = aliases_.find(token.hwnd);
            alias != aliases_.end() && alias->second.token == token)
            displayTitle = alias->second.name;
        if (!trayWindows_.Store(token, displayTitle))
            overlay_.ShowFeedback(token, L"トレイにしまえません", 1500);
        else
            interaction_.DeferSynchronization();
        break;
    }
    case WindowAction::ToggleTopMost: {
        const CommandResult result = commands_.ToggleTopMost(token);
        if (result != CommandResult::Success && result != CommandResult::Pending)
            overlay_.ShowFeedback(token, L"変更できません", 1500);
        else
            interaction_.DeferSynchronization();
        break;
    }
    case WindowAction::Close: RequestClose(token, L"context-menu"); break;
    default: break;
    }
}

void AppController::ApplyWindowName(
    const WindowToken& token, std::wstring name,
    std::optional<NativeTitleState> previousNativeTitle)
{
    std::optional<NativeTitleState> retainedNativeTitle = previousNativeTitle;
    const TitleRenameScope scope = TitleRenameScopeFromSetting(nativeTitleRenameEnabled_);

    if (scope == TitleRenameScope::NativeWindow) {
        const auto currentNativeTitle = commands_.ReadTitle(token);
        const TitleCommandResult result = currentNativeTitle
            ? commands_.SetTitle(token, name)
            : TitleCommandResult{ TitleCommandStatus::Failed, ERROR_GEN_FAILURE };
        if (result.status == TitleCommandStatus::Success) {
            retainedNativeTitle = RecordNativeTitleChange(
                *currentNativeTitle, name, previousNativeTitle);
        } else {
            Diagnostics::Log(L"title-rename", std::format(
                L"native-write hwnd={:#x} result={} error={} fallback=overlay-only",
                reinterpret_cast<std::uintptr_t>(token.hwnd),
                TitleCommandStatusName(result.status), result.error));
            overlay_.ShowFeedback(token, L"他のアプリには反映できません（AltTabC内のみ変更）", 2200);
        }
    } else if (previousNativeTitle) {
        if (RestoreNativeTitle(token, *previousNativeTitle)) {
            retainedNativeTitle.reset();
        } else {
            overlay_.ShowFeedback(token, L"元のタイトルに戻せません（表示名は変更済み）", 2200);
        }
    }

    aliases_.insert_or_assign(
        token.hwnd, AliasEntry{ token, std::move(name), std::move(retainedNativeTitle) });
}

bool AppController::RestoreNativeTitle(const WindowToken& token, const NativeTitleState& state)
{
    const auto currentNativeTitle = commands_.ReadTitle(token);
    if (!currentNativeTitle) {
        Diagnostics::Log(L"title-rename", std::format(
            L"native-restore hwnd={:#x} result=read-failed",
            reinterpret_cast<std::uintptr_t>(token.hwnd)));
        return false;
    }

    const NativeTitleRestoreAction action = PlanNativeTitleRestore(state, *currentNativeTitle);
    if (action == NativeTitleRestoreAction::AlreadyRestored) return true;
    if (action != NativeTitleRestoreAction::RestoreOriginal) {
        Diagnostics::Log(L"title-rename", std::format(
            L"native-restore hwnd={:#x} result=conflict",
            reinterpret_cast<std::uintptr_t>(token.hwnd)));
        return false;
    }

    const TitleCommandResult result = commands_.SetTitle(token, state.originalTitle);
    Diagnostics::Log(L"title-rename", std::format(
        L"native-restore hwnd={:#x} result={} error={}",
        reinterpret_cast<std::uintptr_t>(token.hwnd),
        TitleCommandStatusName(result.status), result.error));
    return result.status == TitleCommandStatus::Success;
}

void AppController::ResetWindowName(const WindowToken& token)
{
    const auto alias = aliases_.find(token.hwnd);
    if (alias == aliases_.end() || alias->second.token != token) return;
    if (alias->second.nativeTitle && !RestoreNativeTitle(token, *alias->second.nativeTitle)) {
        overlay_.ShowFeedback(token, L"元のタイトルに戻せないため表示名を保持しました", 2200);
        return;
    }
    aliases_.erase(alias);
}

RecoveryState AppController::CaptureRecoveryState(RecoveryReason reason,
                                                  ULONGLONG recoveryAt) const
{
    RecoveryState state;
    state.reason = reason;
    state.sourceProcessId = GetCurrentProcessId();
    state.sourceIntegrityLevel = CurrentProcessIntegrityLevel().value_or(0);
    state.createdAt = recoveryAt;
    state.lastAutomaticRecoveryAt = reason == RecoveryReason::ActivationWorkerTimeout
        ? std::optional(recoveryAt) : lastAutomaticRecoveryAt_;
    state.inputEnabled = userInputEnabled_.load(std::memory_order_acquire);
    state.windowOrder.reserve(order_.Items().size());
    for (const auto& token : order_.Items()) {
        if (catalog_.Resolve(token))
            state.windowOrder.push_back(PersistWindowIdentity(token));
    }
    state.aliases.reserve(aliases_.size());
    for (const auto& [hwnd, alias] : aliases_) {
        (void)hwnd;
        if (!catalog_.ValidateIdentity(alias.token)) continue;
        state.aliases.push_back({ PersistWindowIdentity(alias.token), alias.name,
                                  alias.nativeTitle });
    }
    state.trayWindows = trayWindows_.CaptureRecoveryState();
    return state;
}

void AppController::ApplyRecoveryState(const RecoveryState& state)
{
    std::vector<WindowToken> preferredOrder;
    preferredOrder.reserve(state.windowOrder.size());
    for (const auto& identity : state.windowOrder) {
        const auto token = catalog_.Reidentify(identity);
        if (token && catalog_.Resolve(*token)) preferredOrder.push_back(*token);
    }
    order_.Restore(preferredOrder, catalog_.Tokens());

    std::size_t restoredAliases{};
    for (const auto& saved : state.aliases) {
        const auto token = catalog_.Reidentify(saved.identity);
        if (!token) continue;
        aliases_.insert_or_assign(
            token->hwnd, AliasEntry{ *token, saved.name, saved.nativeTitle });
        ++restoredAliases;
    }

    const std::size_t restoredTrayWindows =
        trayWindows_.RestoreRecoveryState(state.trayWindows);
    catalog_.Synchronize();
    order_.Synchronize(catalog_.Tokens());
    eventState_.RetainForeground(order_.Items());
    candidateCount_.store(order_.Items().size(), std::memory_order_release);
    const std::wstring_view recoveryLog = state.reason == RecoveryReason::UserRequestedElevation
        ? L"elevated-restart" : L"automatic-recovery";
    Diagnostics::Log(recoveryLog, std::format(
        L"restored order={}/{} aliases={}/{} tray={}/{} inputEnabled={}",
        preferredOrder.size(), state.windowOrder.size(), restoredAliases,
        state.aliases.size(), restoredTrayWindows, state.trayWindows.size(),
        state.inputEnabled));
}

bool AppController::ArmActivationWorkerWatchdog()
{
    if (!controller_) return false;
    const auto admission = activationWorker_.Admission().Load();
    if (admission.state != ActivationAdmissionState::Busy) {
        ClearActivationWorkerWatchdog();
        return true;
    }
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG deadline = admission.startedAt + kActivationWorkerRecoveryMs;
    const ULONGLONG remaining = deadline > now ? deadline - now : 1;
    const UINT interval = static_cast<UINT>(
        (std::min<ULONGLONG>)(remaining, USER_TIMER_MAXIMUM));
    if (SetTimer(controller_, TIMER_ACTIVATION_WORKER_RECOVERY, interval, nullptr))
        return true;
    return false;
}

void AppController::ClearActivationWorkerWatchdog()
{
    if (controller_) KillTimer(controller_, TIMER_ACTIVATION_WORKER_RECOVERY);
}

void AppController::ProcessActivationWorkerWatchdog()
{
    if (controller_) KillTimer(controller_, TIMER_ACTIVATION_WORKER_RECOVERY);
    const auto admission = activationWorker_.Admission().Load();
    const ULONGLONG now = GetTickCount64();
    switch (EvaluateActivationWatchdog(admission, now)) {
    case ActivationWatchdogAction::Clear:
        return;
    case ActivationWatchdogAction::Wait:
        if (!ArmActivationWorkerWatchdog())
            Diagnostics::Log(L"activation-watchdog", std::format(
                L"rearm-failed start={}", admission.startedAt));
        return;
    case ActivationWatchdogAction::Recover:
        Diagnostics::Log(L"activation-watchdog", std::format(
            L"stuck start={} detectedAt={} elapsedMs={}",
            admission.startedAt, now, now - admission.startedAt));
        BeginAutomaticRecovery(now);
        return;
    }
}

void AppController::BeginAutomaticRecovery(ULONGLONG detectedAt)
{
    if (!AutomaticRecoveryAllowed(lastAutomaticRecoveryAt_, detectedAt)) {
        Diagnostics::Log(L"automatic-recovery", std::format(
            L"suppressed last={} now={} cooldownMs={}",
            lastAutomaticRecoveryAt_.value_or(0), detectedAt,
            kAutomaticRecoveryCooldownMs));
        return;
    }

    RecoveryState state = CaptureRecoveryState(
        RecoveryReason::ActivationWorkerTimeout, detectedAt);
    const auto recoveryId = SaveRecoveryState(state);
    if (!recoveryId) {
        Diagnostics::Log(L"automatic-recovery", L"snapshot-save-failed");
        MessageBoxW(controller_,
                    L"復旧状態を保存できなかったため、自動再起動を中止しました。",
                    L"AltTabC", MB_OK | MB_ICONERROR);
        return;
    }

    Diagnostics::Log(L"automatic-recovery", std::format(
        L"snapshot-saved id={} order={} aliases={} tray={}", *recoveryId,
        state.windowOrder.size(), state.aliases.size(), state.trayWindows.size()));
    const RestartLaunchResult launch = LaunchRecoveryRestart(*recoveryId, false);
    if (!launch.Ready()) {
        DeleteRecoveryState(*recoveryId);
        Diagnostics::Log(L"automatic-recovery", L"child-not-ready");
        MessageBoxW(controller_,
                    L"復旧プロセスを準備できなかったため、AltTabCは実行を続けます。",
                    L"AltTabC", MB_OK | MB_ICONERROR);
        return;
    }

    Shutdown(AppShutdownMode::RecoveryHandoff);
    PostQuitMessage(0);
}

void AppController::BeginElevatedRestart()
{
    if (shuttingDown_ || CurrentProcessIsElevated()) return;
    const ULONGLONG requestedAt = GetTickCount64();
    RecoveryState state = CaptureRecoveryState(
        RecoveryReason::UserRequestedElevation, requestedAt);
    const auto recoveryId = SaveRecoveryState(state);
    if (!recoveryId) {
        Diagnostics::Log(L"elevated-restart", L"snapshot-save-failed");
        MessageBoxW(controller_,
                    L"引き継ぎ状態を保存できなかったため、管理者としての再起動を中止しました。",
                    L"AltTabC", MB_OK | MB_ICONERROR);
        return;
    }

    Diagnostics::Log(L"elevated-restart", std::format(
        L"snapshot-saved id={} order={} aliases={} tray={}", *recoveryId,
        state.windowOrder.size(), state.aliases.size(), state.trayWindows.size()));
    const RestartLaunchResult launch = LaunchRecoveryRestart(*recoveryId, true);
    if (!launch.Ready()) {
        DeleteRecoveryState(*recoveryId);
        Diagnostics::Log(L"elevated-restart", std::format(
            L"child-not-ready status={} error={} exitCode={}",
            static_cast<int>(launch.status), launch.error, launch.childExitCode));
        if (launch.status != RestartLaunchStatus::Cancelled) {
            MessageBoxW(controller_,
                        L"管理者プロセスを準備できなかったため、AltTabCは実行を続けます。",
                        L"AltTabC", MB_OK | MB_ICONERROR);
        }
        return;
    }

    Shutdown(AppShutdownMode::RecoveryHandoff);
    PostQuitMessage(0);
}

void AppController::ToggleStartupTask()
{
    if (shuttingDown_ || !startupTaskAvailable_ || startupTaskChangePending_) return;
    const bool enable = !startupTaskEnabled_;
    const StartupTaskLaunchResult result = LaunchStartupTaskMaintenanceAsync(
        enable, controller_, WM_APP_STARTUP_TASK_COMPLETE);
    if (result == StartupTaskLaunchResult::Cancelled) return;
    if (result == StartupTaskLaunchResult::Failed) {
        MessageBoxW(controller_,
                    enable
                        ? L"サインイン時の管理者起動を登録できませんでした。"
                        : L"サインイン時の管理者起動を解除できませんでした。",
                    L"AltTabC", MB_OK | MB_ICONERROR);
        return;
    }
    startupTaskChangePending_ = true;
    tray_.SetStartupTaskState(true, startupTaskEnabled_, false);
}

void AppController::CompleteStartupTaskChange(StartupTaskCompletion completion)
{
    startupTaskChangePending_ = false;
    const StartupTaskState state = QueryStartupTaskState();
    if (completion != StartupTaskCompletion::Succeeded ||
        state == StartupTaskState::Error || state == StartupTaskState::Invalid) {
        MessageBoxW(controller_,
                    L"タスク スケジューラの登録または検証に失敗しました。",
                    L"AltTabC", MB_OK | MB_ICONERROR);
    }
    startupTaskEnabled_ = state == StartupTaskState::Valid;
    tray_.SetStartupTaskState(true, startupTaskEnabled_,
                              state != StartupTaskState::Error);
}

void AppController::RequestClose(const WindowToken& token, std::wstring_view origin)
{
    const auto selected = displayModel_.SelectedToken();
    const auto* item = catalog_.Find(token.hwnd);
    Diagnostics::Log(L"close", std::format(
        L"request origin={} hwnd={:#x} incarnation={} pid={} tid={} selectedHwnd={:#x} visible={} iconic={} foreground={:#x} title=\"{}\"",
        origin, reinterpret_cast<std::uintptr_t>(token.hwnd), token.incarnation,
        token.processId, token.threadId,
        reinterpret_cast<std::uintptr_t>(selected ? selected->hwnd : nullptr),
        IsWindowVisible(token.hwnd) != FALSE, IsIconic(token.hwnd) != FALSE,
        reinterpret_cast<std::uintptr_t>(GetForegroundWindow()),
        item && item->token == token ? item->title : L"(unknown)"));

    SetLastError(ERROR_SUCCESS);
    const auto result = commands_.RequestClose(token);
    const DWORD error = result == CommandResult::Failed ? GetLastError() : ERROR_SUCCESS;
    Diagnostics::Log(L"close", std::format(
        L"dispatch origin={} hwnd={:#x} incarnation={} result={} error={}",
        origin, reinterpret_cast<std::uintptr_t>(token.hwnd), token.incarnation,
        CommandResultName(result), error));
    if (result == CommandResult::Success) overlay_.ShowFeedback(token, L"閉じています…", 1000);
    else if (result == CommandResult::Failed) overlay_.ShowFeedback(token, L"閉じられません", 1500);
    else interaction_.DeferSynchronization();
}

void AppController::OnOverlayClose(const WindowToken& token)
{
    RequestClose(token, L"middle-click");
}

void AppController::OnOverlayPointerBegin()
{
    eventState_.ClearPointerCompletion();
    pointerActiveForHook_.store(true, std::memory_order_release);
    interaction_.BeginPointer();
    session_.BeginPointer();
}

void AppController::OnOverlayPointerCompleted(const PointerCompletion& completion)
{
    pointerActiveForHook_.store(false, std::memory_order_release);
    bool actionCommits = false;
    switch (completion.kind) {
    case PointerCompletionKind::Click:
        if (completion.source) actionCommits = CommitPointerTarget(*completion.source);
        break;
    case PointerCompletionKind::Close:
        if (completion.source && completion.target &&
            *completion.source == *completion.target &&
            FingerprintsCompatible(*completion.source, *completion.target))
            RequestClose(*completion.source, L"close-button");
        break;
    case PointerCompletionKind::Reorder:
        if (completion.source && completion.target)
            ReorderPointerTargets(*completion.source, *completion.target);
        break;
    case PointerCompletionKind::ContextMenu:
        if (completion.source && catalog_.Resolve(*completion.source))
            ShowPointerContextMenu(*completion.source, completion.screenPoint);
        break;
    default: break;
    }
    interaction_.EndPointer();
    if (!actionCommits && completion.kind != PointerCompletionKind::ContextMenu)
        eventState_.RememberPointerCompletion(displayModel_.SelectedToken());
    const SessionAction action = session_.EndPointer(actionCommits);
    if (actionCommits) eventState_.ClearDeferredCommit();
    const auto deferredTarget = action == SessionAction::Commit
        ? eventState_.TakeDeferredCommit() : std::nullopt;
    if (interaction_.SynchronizationPending() || !pendingForegrounds_.empty()) Synchronize();
    if (action == SessionAction::Commit) {
        if (deferredTarget && catalog_.Resolve(*deferredTarget)) Commit(*deferredTarget);
        else Execute(SessionAction::Cancel);
    } else {
        Execute(action);
        if (overlay_.Visible())
            RefreshOverlay(displayModel_.SelectedToken(), displayModel_.SelectedIndex());
    }
}

void AppController::ToggleInputEnabled()
{
    if (shuttingDown_) return;
    const bool enabled = userInputEnabled_.load(std::memory_order_acquire);
    if (enabled) {
        CancelActivation(L"input-disabled");
        DiscardDeferredActivation(L"input-disabled");
        eventState_.ClearDeferredCommit();
        eventState_.ClearPointerCompletion();
        pointerActiveForHook_.store(false, std::memory_order_release);
        userInputEnabled_.store(false, std::memory_order_release);
        session_.Close();
        displayModel_.Clear();
        HideOverlay();
        interaction_.EndPointer();
        sessionAnchor_ = nullptr;
        tray_.SetInputEnabled(false);
        return;
    }

    heartbeat_.store(GetTickCount64(), std::memory_order_release);
    userInputEnabled_.store(true, std::memory_order_release);
    tray_.SetInputEnabled(true);
}

void AppController::ToggleNativeTitleRename()
{
    if (shuttingDown_) return;
    nativeTitleRenameEnabled_ = !nativeTitleRenameEnabled_;
    tray_.SetNativeTitleRenameEnabled(nativeTitleRenameEnabled_);
    const LSTATUS status = SaveNativeTitleRenameSetting(nativeTitleRenameEnabled_);
    Diagnostics::Log(L"settings", std::format(
        L"native-title-rename={} saveStatus={}", nativeTitleRenameEnabled_, status));
}

LRESULT CALLBACK AppController::ControllerProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    AppController* self = reinterpret_cast<AppController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<AppController*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        if (!self) return FALSE;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    if (message == WM_NCDESTROY) {
        const LRESULT result = DefWindowProcW(hwnd, message, wParam, lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return result;
    }
    return self ? self->HandleMessage(hwnd, message, wParam, lParam)
                : DefWindowProcW(hwnd, message, wParam, lParam);
}

void AppController::HandleWindowEvent(const PostedWindowEvent& posted)
{
    const DWORD event = posted.event;
    const HWND changed = posted.eventWindow;
    const ULONGLONG now = GetTickCount64();
    const ForegroundStamp eventStamp{ ExpandEventTick(posted.eventTick, now) };
    if (const auto eventName = LifecycleEventName(event); Diagnostics::Enabled() && !eventName.empty() && changed) {
        const auto* known = catalog_.Find(changed);
        Diagnostics::Log(L"window-lifecycle", std::format(
            L"event={} code={:#x} hwnd={:#x} known={} incarnation={} pid={} tid={} isWindow={} visible={} iconic={} foreground={:#x} eventAt={} processedAt={}",
            eventName, event, reinterpret_cast<std::uintptr_t>(changed), known != nullptr,
            known ? known->token.incarnation : 0,
            known ? known->token.processId : 0,
            known ? known->token.threadId : 0,
            IsWindow(changed) != FALSE, IsWindowVisible(changed) != FALSE,
            IsIconic(changed) != FALSE,
            reinterpret_cast<std::uintptr_t>(GetForegroundWindow()),
            eventStamp.occurredAt, now));
    }
    if (event == EVENT_OBJECT_DESTROY && changed) {
        catalog_.Invalidate(changed);
        metadataLedger_.Invalidate(changed);
        if (metadata_) metadata_->Invalidate(changed);
        if (pendingActivation_.Token() && pendingActivation_.Token()->hwnd == changed)
            CancelActivation(L"target-destroyed");
        if (deferredActivation_ && deferredActivation_->target.hwnd == changed)
            DiscardDeferredActivation(L"target-destroyed");
        eventState_.Invalidate(changed);
    }
    if (event == EVENT_SYSTEM_FOREGROUND) {
        const HWND observed = GetForegroundWindow();
        const ForegroundStamp observedStamp{ GetTickCount64() };
        Diagnostics::Log(L"foreground", std::format(
            L"eventHwnd={:#x} eventAt={} observedHwnd={:#x} observedAt={} processedAt={}",
            reinterpret_cast<std::uintptr_t>(changed),
            eventStamp.occurredAt, reinterpret_cast<std::uintptr_t>(observed),
            observedStamp.occurredAt, now));
        if (interaction_.DefersModelUpdates()) {
            const auto* current = catalog_.FindForeground(observed);
            if (current) ObserveActivationTarget(current->token, observedStamp);
            ForegroundObservation observation{ observed,
                current ? std::optional(current->token) : std::nullopt, observedStamp };
            if (pendingForegrounds_.empty() || pendingForegrounds_.back().hwnd != observed)
                pendingForegrounds_.push_back(std::move(observation));
            interaction_.DeferSynchronization();
        } else {
            Synchronize();
            if (const auto* item = catalog_.FindForeground(observed)) {
                ObserveForeground(item->token, observedStamp);
                if (overlay_.Visible())
                    RefreshOverlay(displayModel_.SelectedToken(), displayModel_.SelectedIndex());
            }
        }
    } else if (event == EVENT_OBJECT_LOCATIONCHANGE && changed) {
        if (!interaction_.DefersModelUpdates()) overlay_.RefreshThumbnail(changed);
    } else if (IsCatalogRefreshEvent(event)) {
        auto trayUpdate = trayWindows_.Monitor();
        Synchronize();
        if (trayUpdate.activation) RequestTrayActivation(*trayUpdate.activation);
    }
}

LRESULT AppController::HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == taskbarCreated_) {
        tray_.ReRegister();
        HandleTrayUpdate(trayWindows_.ReRegister());
        return 0;
    }
    switch (message) {
    case WM_APP_MENU_KEY:
        if (menuActive_.load(std::memory_order_acquire) && IsNativeTileMenuKey(static_cast<DWORD>(wParam)))
            // TrackPopupMenu's modal loop consumes the forwarded key. In particular,
            // Escape closes only the current submenu without ending the root menu.
            PostMessageW(overlay_.Hwnd(), WM_KEYDOWN, wParam, 1);
        return 0;
    case WM_APP_INPUT: HandleInput(UnpackHookEvent(lParam)); return 0;
    case WM_APP_ARROW_LEFT:
    case WM_APP_ARROW_RIGHT:
    case WM_APP_ARROW_UP:
    case WM_APP_ARROW_DOWN:
        HandleArrowNavigation(ArrowVirtualKeyFromMessage(message),
                              UnpackArrowMessageContext(lParam));
        return 0;
    case WM_APP_WINDOW_EVENT: {
        std::unique_ptr<PostedWindowEvent> posted(reinterpret_cast<PostedWindowEvent*>(lParam));
        if (posted) HandleWindowEvent(*posted);
        return 0;
    }
    case WM_APP_METADATA: {
        std::unique_ptr<MetadataResult> result(reinterpret_cast<MetadataResult*>(lParam));
        if (result) {
            const bool current = catalog_.ValidateIdentity(result->token);
            const bool accepted = current && metadataLedger_.Accept(result->token);
            const bool fingerprintAccepted = accepted && (!result->creationTime ||
                catalog_.ApplyProcessCreationTime(result->token, *result->creationTime));
            if (accepted && !fingerprintAccepted) {
                catalog_.Invalidate(result->token.hwnd);
                metadataLedger_.Invalidate(result->token.hwnd);
                if (metadata_) metadata_->Invalidate(result->token.hwnd);
                Synchronize();
            }
            Diagnostics::Log(L"metadata-result", std::format(L"hwnd={:#x} accepted={} icon={}",
                reinterpret_cast<std::uintptr_t>(result->token.hwnd), fingerprintAccepted,
                result->icon != nullptr));
            if (fingerprintAccepted)
                overlay_.ApplyMetadata(result->token, std::move(result->icon));
        }
        return 0;
    }
    case WM_APP_TRAY: tray_.HandleCallback(lParam); return 0;
    case WM_APP_TRAY_WINDOW:
        HandleTrayUpdate(trayWindows_.HandleCallback(wParam, lParam));
        return 0;
    case WM_APP_CANCEL_MENU:
        if (menuActive_.load(std::memory_order_acquire)) EndMenu();
        return 0;
    case WM_APP_MENU_COMMAND:
        RequestMenuCommand(static_cast<MenuCommand>(lParam));
        return 0;
    case WM_APP_MENU_POINTER: {
        POINT point{ UnpackMenuPointerX(wParam), UnpackMenuPointerY(lParam) };
        HandleMenuPointer(point);
        return 0;
    }
    case WM_APP_OVERLAY_POINTER:
        HandleOverlayPointer();
        return 0;
    case WM_APP_TOGGLE_INPUT: ToggleInputEnabled(); return 0;
    case WM_APP_TOGGLE_NATIVE_TITLE_RENAME: ToggleNativeTitleRename(); return 0;
    case WM_APP_RESTART_ELEVATED: BeginElevatedRestart(); return 0;
    case WM_APP_TOGGLE_STARTUP_TASK: ToggleStartupTask(); return 0;
    case WM_APP_STARTUP_TASK_COMPLETE:
        CompleteStartupTaskChange(static_cast<StartupTaskCompletion>(wParam));
        return 0;
    case WM_APP_CHAR_JUMP:
        HandleCharJump(static_cast<DWORD>(lParam));
        return 0;
    case WM_APP_RESTART:
        if (LaunchSimpleRestart().Ready()) {
            Shutdown();
            PostQuitMessage(0);
        } else {
            MessageBoxW(hwnd, L"再起動プロセスを開始できませんでした。AltTabCは実行を続けます。",
                        L"AltTabC", MB_OK | MB_ICONERROR);
        }
        return 0;
    case WM_APP_ACTIVATION_COMPLETE:
        HandleActivationCompletion(lParam);
        return 0;
    case WM_TIMER:
        if (wParam == TIMER_HEARTBEAT) {
            const auto now = GetTickCount64();
            heartbeat_.store(now, std::memory_order_release);
            tray_.RetryIfDue(now);
        } else if (wParam == TIMER_TRAY_WINDOWS) {
            HandleTrayUpdate(trayWindows_.Monitor());
        }
        else if (wParam == TIMER_ACTIVATION_DEADLINE) {
            ProcessActivationDeadline();
        }
        else if (wParam == TIMER_ACTIVATION_WORKER_RECOVERY) {
            ProcessActivationWorkerWatchdog();
        }
        return 0;
    case WM_CLOSE:
        Shutdown(); PostQuitMessage(0); return 0;
    case WM_DESTROY: return 0;
    default: return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}
}
