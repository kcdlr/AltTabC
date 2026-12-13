#pragma once
#include "ActivationWorker.h"
#include "ArrowNavigationPolicy.h"
#include "ContextMenuPresenter.h"
#include "ControllerDisplayModel.h"
#include "ControllerEventState.h"
#include "EventTime.h"
#include "ActivationPolicy.h"
#include "GdiPlusSession.h"
#include "InputHook.h"
#include "InteractionGate.h"
#include "MetadataLoader.h"
#include "MetadataLedger.h"
#include "OverlayView.h"
#include "RecoveryPolicy.h"
#include "RecoveryState.h"
#include "RuntimeOrder.h"
#include "SwitcherSession.h"
#include "StartupTask.h"
#include "TitleRenamePolicy.h"
#include "TrayIcon.h"
#include "TrayWindowManager.h"
#include "WindowCatalog.h"
#include "WindowCommands.h"
#include "WindowEventPolicy.h"
#include <atomic>
#include <memory>
#include <string_view>
#include <unordered_map>

namespace alttabc
{
struct AppControllerTestAccess;

enum class AppShutdownMode
{
    Normal,
    RecoveryHandoff,
};

class AppController final : public OverlaySink
{
public:
    explicit AppController(HINSTANCE instance,
                           ActivationWorker::ExecuteFunction activate = &ForegroundActivation::ExecuteOnce,
                           ActivationWorker::ObserveFunction observe = &ForegroundActivation::ObserveTarget);
    ~AppController();
    bool Initialize(const std::optional<RecoveryState>& recoveryState = std::nullopt);
    int Run();
    void Shutdown(AppShutdownMode mode = AppShutdownMode::Normal);

    void OnOverlayClose(const WindowToken& token) override;
    void OnOverlayPointerBegin() override;
    void OnOverlayPointerCompleted(const PointerCompletion& completion) override;

private:
    friend struct AppControllerTestAccess;

    struct PostedWindowEvent
    {
        DWORD event{};
        HWND eventWindow{};
        DWORD eventTick{};
    };

    struct AliasEntry
    {
        WindowToken token;
        std::wstring name;
        std::optional<NativeTitleState> nativeTitle;
    };

    struct DeferredActivation
    {
        WindowToken target;
        ULONGLONG blockingStartedAt{};

        [[nodiscard]] ULONGLONG Deadline() const noexcept
        {
            return blockingStartedAt + kActivationDeadlineMs;
        }
    };

    static LRESULT CALLBACK ControllerProc(HWND, UINT, WPARAM, LPARAM);
    static void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    LRESULT HandleMessage(HWND, UINT, WPARAM, LPARAM);
    void HandleWindowEvent(const PostedWindowEvent& event);
    void HandleInput(HookEvent event);
    void HandleCycle(bool forward);
    void PrepareCycle(HWND foreground);
    void HandleArrowNavigation(DWORD virtualKey, ArrowMessageContext context);
    void HandleCharJump(DWORD vkCode);
    void Execute(SessionAction action);
    struct CatalogForeground
    {
        std::optional<WindowToken> token;
        bool wasTracked{};
    };
    [[nodiscard]] CatalogForeground RefreshCatalog(HWND foreground, std::wstring_view cause);
    void Synchronize(HWND foreground = GetForegroundWindow());
    void PruneStaleAliases();
    [[nodiscard]] std::vector<WindowItem> BuildDisplayItems() const;
    void RebuildDisplayModel(std::optional<WindowToken> preferred = std::nullopt,
                             std::optional<std::size_t> fallbackIndex = std::nullopt);
    void RefreshOverlay(std::optional<WindowToken> preferred = std::nullopt,
                        std::optional<std::size_t> fallbackIndex = std::nullopt);
    bool Commit(const WindowToken& token);
    std::optional<ActivationSubmitResult> RequestActivation(
        const WindowToken& token, bool requireEligibility);
    void HideOverlay();
    bool ArmMouseMonitoring(std::wstring_view origin);
    void CompleteCommitUi();
    void HandleActivationCompletion(LPARAM payload);
    bool ArmActivationDeadlineTimer();
    void ProcessActivationDeadline();
    void RememberDeferredActivation(const WindowToken& token,
                                    const ActivationSubmitResult& blocker);
    void DiscardDeferredActivation(std::wstring_view reason);
    void ResumeDeferredActivation();
    void HandleTrayUpdate(TrayUpdate update);
    void RequestTrayActivation(const WindowToken& token);
    void CancelActivation(std::wstring_view reason);
    void ObserveActivationTarget(const WindowToken& token, ForegroundStamp stamp);
    void ObserveForeground(const WindowToken& token, ForegroundStamp stamp,
                           bool wasTracked = true);
    void RequestVisibleMetadata();
    bool CommitPointerTarget(const WindowToken& token);
    bool ReorderPointerTargets(const WindowToken& source, const WindowToken& target);
    void MatchRuntimeZOrder(const WindowToken& source, std::wstring_view origin);
    void LogListOrderChange(std::wstring_view cause,
                            const std::vector<WindowToken>& previous,
                            const WindowToken* source = nullptr,
                            const WindowToken* target = nullptr) const;
    void ShowPointerContextMenu(const WindowToken& token, POINT screenPoint);
    void RequestMenuCommand(MenuCommand command);
    void HandleMenuPointer(POINT screenPoint);
    void HandleOverlayPointer();
    void RequestClose(const WindowToken& token, std::wstring_view origin);
    void ProcessMenuAction(WindowAction action, const WindowToken& token);
    void ApplyWindowName(const WindowToken& token, std::wstring name,
                         std::optional<NativeTitleState> previousNativeTitle);
    bool RestoreNativeTitle(const WindowToken& token, const NativeTitleState& state);
    void ResetWindowName(const WindowToken& token);
    void ToggleInputEnabled();
    void ToggleNativeTitleRename();
    [[nodiscard]] RecoveryState CaptureRecoveryState(
        RecoveryReason reason, ULONGLONG recoveryAt) const;
    void ApplyRecoveryState(const RecoveryState& state);
    bool ArmActivationWorkerWatchdog();
    void ClearActivationWorkerWatchdog();
    void ProcessActivationWorkerWatchdog();
    void BeginAutomaticRecovery(ULONGLONG detectedAt);
    void BeginElevatedRestart();
    void ToggleStartupTask();
    void CompleteStartupTaskChange(StartupTaskCompletion completion);
    bool InstallWinEvents();
    void RemoveWinEvents();

    HINSTANCE instance_{};
    HWND controller_{};
    UINT taskbarCreated_{};
    GdiPlusSession gdiPlus_;
    WindowCatalog catalog_;
    RuntimeOrder order_;
    SwitcherSession session_;
    ControllerDisplayModel displayModel_;
    WindowCommands commands_;
    ActivationWorker activationWorker_;
    ActivationWorker::ObserveFunction observeActivation_;
    OverlayView overlay_;
    ContextMenuPresenter menu_;
    TrayIcon tray_;
    TrayWindowManager trayWindows_;
    std::unique_ptr<MetadataLoader> metadata_;
    std::unique_ptr<InputHook> input_;
    std::unordered_map<HWND, AliasEntry> aliases_;
    HWINEVENTHOOK foregroundHook_{};
    HWINEVENTHOOK objectHook_{};
    std::atomic<bool> inputReady_{};
    std::atomic<bool> userInputEnabled_{ true };
    std::atomic<bool> overlayActive_{};
    std::atomic<bool> menuActive_{};
    std::atomic<bool> modalDialogActive_{};
    std::atomic<bool> pointerActiveForHook_{};
    std::atomic<std::size_t> candidateCount_{};
    std::atomic<ULONGLONG> heartbeat_{};
    HWND sessionAnchor_{};
    InteractionGate interaction_;
    bool shuttingDown_{};
    struct ForegroundObservation {
        HWND hwnd{};
        std::optional<WindowToken> token;
        ForegroundStamp stamp;
    };
    std::vector<ForegroundObservation> pendingForegrounds_;
    ControllerEventState eventState_;
    PendingActivation pendingActivation_;
    std::optional<DeferredActivation> deferredActivation_;
    std::optional<ULONGLONG> lastAutomaticRecoveryAt_;
    bool activeMenuHasAlias_{};
    bool activeMenuHasAudio_{};
    std::optional<WindowAction> pendingMenuAction_;
    bool nativeTitleRenameEnabled_{};
    bool startupTaskEnabled_{};
    bool startupTaskAvailable_{};
    bool startupTaskChangePending_{};
    wchar_t charJumpLastChar_{};
    std::size_t charJumpLastIndex_{};
    MetadataLedger metadataLedger_;
    static AppController* eventTarget_;
};
}
