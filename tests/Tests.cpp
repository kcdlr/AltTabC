#include "../src/ArrowNavigationPolicy.h"
#include "../src/InputPolicy.h"
#include "../src/ContextMenuPresenter.h"
#include "../src/InteractionGate.h"
#include "../src/IdentityRegistry.h"
#include "../src/ActivationPolicy.h"
#include "../src/ControllerDisplayModel.h"
#include "../src/ControllerEventState.h"
#include "../src/EventTime.h"
#include "../src/MetadataLedger.h"
#include "../src/PointerPolicy.h"
#include "../src/RecoveryPolicy.h"
#include "../src/RecoveryState.h"
#include "../src/RuntimeOrder.h"
#include "../src/SwitcherSession.h"
#include "../src/ThumbnailPolicy.h"
#include "../src/TitleRenamePolicy.h"
#include "../src/GdiPlusSession.h"
#include "../src/TrayIcon.h"
#include "../src/TrayVisibilityPolicy.h"
#include "../src/WindowEventPolicy.h"
#include "../third_party/powertoys/AltWindowCycleLogic.h"
#include "StateModelTests.h"
#include "AppControllerIntegrationTests.h"
#include "RestartProcessTests.h"
#include "WindowCommandsTests.h"
#include "MetadataLoaderTests.h"
#include "OverlayViewTests.h"
#include "WindowAudioTests.h"
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

using namespace alttabc;
namespace
{
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
WindowToken Token(std::uintptr_t hwnd, std::uint64_t incarnation = 1)
{
    return { reinterpret_cast<HWND>(hwnd), incarnation, static_cast<DWORD>(hwnd), static_cast<DWORD>(hwnd + 10), std::nullopt };
}
WindowItem Item(const WindowToken& token) { return { token, L"window", false }; }

void RuntimeOrderTests()
{
    const auto a = Token(1), b = Token(2), c = Token(3), d = Token(4);
    RuntimeOrder order;
    order.RecordActivation(a);
    Check(order.Items() == std::vector<WindowToken>{ a }, "record the first foreground window");
    order.Synchronize({ a, b, c });
    order.RecordActivation(order.Items()[1]);
    Check(order.Items() == std::vector<WindowToken>({ b, a, c }),
          "promoting an item from the list preserves its identity");
    order.RecordActivation(c);
    order.RecordActivation(b);
    Check(order.Items() == std::vector<WindowToken>({ b, c, a }), "true MRU sequence");
    order.RecordActivation(b);
    Check(order.Items().size() == 3, "activation must not duplicate");
    Check(order.MoveRelativeTo(a, c), "D&D reorder");
    Check(order.Items() == std::vector<WindowToken>({ b, a, c }), "D&D order result");
    Check(order.Defer(a), "defer");
    Check(order.Items() == std::vector<WindowToken>({ b, c, a }), "defer result");
    order.Synchronize({ b, c, d });
    Check(order.Items() == std::vector<WindowToken>({ b, c, d }), "remove stale and append new");

    RuntimeOrder restored;
    restored.Restore({ c, a, c }, { a, b, c, d });
    Check(restored.Items() == std::vector<WindowToken>({ c, a, b, d }),
          "recovery order keeps saved survivors once and appends new candidates");
    restored.Restore(restored.Items(), { a, c, d, d });
    Check(restored.Items() == std::vector<WindowToken>({ c, a, d }),
          "restoring the current order preserves survivors and deduplicates new items");
    order.RecordActivation(a);
    order.Synchronize({ a, b, c, d });
    Check(order.Items().front() == a, "observed new window keeps MRU position");
    Check(!(Token(1, 1) == Token(1, 2)), "incarnation rejects stale token");
}

void WindowEligibilityTests()
{
    using AltWindowCycleLogic::IsAltTabEligible;
    using AltWindowCycleLogic::WindowEligibility;

    WindowEligibility primary{ true, false, true, false, false, false };
    Check(IsAltTabEligible(primary),
          "a visible root owner remains listed while an owned app window is active");

    WindowEligibility appWindow{ true, false, false, true, false, true };
    Check(IsAltTabEligible(appWindow),
          "an owned WS_EX_APPWINDOW is listed separately from its root owner");

    WindowEligibility inactiveAppWindow{ true, false, false, false, false, true };
    Check(IsAltTabEligible(inactiveAppWindow),
          "an owned WS_EX_APPWINDOW remains listed after its owner becomes active");

    WindowEligibility ordinaryDialog{ true, false, false, true, false, false };
    Check(!IsAltTabEligible(ordinaryDialog),
          "an ordinary owned dialog remains grouped with its root owner");

    WindowEligibility toolWindow{ true, false, true, true, true, false };
    Check(!IsAltTabEligible(toolWindow),
          "a tool-only root owner remains excluded");
}

void OverlayLayoutTests()
{
    const RECT work{ 0, 0, 1920, 1080 };
    const auto layout = AltWindowCycleLogic::ComputeOverlayLayout(work, 10, 0.0);
    Check(layout.cols > 0 && layout.tileW > 0 && layout.tileH > 0,
          "invalid window DPI falls back to a usable overlay scale");
}

void MiddleClickTests()
{
    const auto a = Token(1), b = Token(2);
    MiddleClickGesture gesture;

    Check(!gesture.Complete(std::optional(a)),
          "a middle-button release without a press cannot close a window");

    gesture.Begin(a);
    Check(!gesture.Complete(std::optional(b)) && !gesture.Active(),
          "a middle-button release over a different target cancels the gesture");

    gesture.Begin(a);
    const auto completed = gesture.Complete(std::optional(a));
    Check(completed == std::optional(a) && !gesture.Active(),
          "matching middle-button press and release closes exactly the pressed target");

    gesture.Begin(a);
    gesture.Cancel();
    Check(!gesture.Active() && !gesture.Complete(std::optional(a)),
          "capture loss cancels a pending middle click");

    gesture.Begin(a);
    Check(!gesture.Complete(std::optional(Token(1, 2))),
          "a replacement window at the pressed handle cannot complete the gesture");

    auto originalProcess = a, replacementProcess = a;
    originalProcess.processCreationTime = FILETIME{ 1, 0 };
    replacementProcess.processCreationTime = FILETIME{ 2, 0 };
    gesture.Begin(originalProcess);
    Check(!gesture.Complete(std::optional(replacementProcess)),
          "an incompatible process fingerprint cannot complete a pointer gesture");
}

void DragReorderTests()
{
    const auto a = Token(1), b = Token(2), c = Token(3), d = Token(4), missing = Token(99);
    const std::vector<WindowToken> initial{ a, b, c, d };
    const auto checkMove = [&](const WindowToken& source, const WindowToken& target,
                               std::vector<WindowToken> expected, const char* message) {
        RuntimeOrder order;
        order.Synchronize(initial);
        Check(order.MoveRelativeTo(source, target), message);
        Check(order.Items() == expected, message);
    };

    checkMove(a, d, { b, c, d, a }, "drag first to last");
    checkMove(b, d, { a, c, d, b }, "drag right after target");
    checkMove(d, a, { d, a, b, c }, "drag last to first");
    checkMove(c, a, { c, a, b, d }, "drag left before target");
    checkMove(b, c, { a, c, b, d }, "drag to adjacent right");
    checkMove(c, b, { a, c, b, d }, "drag to adjacent left");

    RuntimeOrder unchanged;
    unchanged.Synchronize(initial);
    Check(!unchanged.MoveRelativeTo(a, a), "drop on source is ignored");
    Check(!unchanged.MoveRelativeTo(missing, b), "missing source is ignored");
    Check(!unchanged.MoveRelativeTo(a, missing), "missing target is ignored");
    Check(unchanged.Items() == initial, "invalid drops preserve order");
}

void SessionTests()
{
    SwitcherSession session;
    Check(session.Cycle(3) == SessionAction::Show, "first cycle starts the session");
    Check(session.Cycle(3) == SessionAction::Refresh, "repeat refreshes the session");
    Check(session.AltStateChanged(false, false) == SessionAction::Commit, "Alt-up commits");
    session.Close();
    session.Cycle(3);
    session.BeginPointer();
    Check(session.AltStateChanged(false, true) == SessionAction::None, "pointer defers commit");
    Check(session.EndPointer() == SessionAction::Commit, "pointer release commits");
    session.Close();
    session.Cycle(3);
    session.BeginPointer();
    session.AltStateChanged(false, true);
    Check(session.EndPointer(true) == SessionAction::None,
          "a pointer action that commits clears the deferred commit");
    Check(session.Mode() == SwitcherMode::Cycling, "pointer completion keeps the active session");
    session.Close();
    session.Cycle(3);
    session.BeginPointer();
    session.AltStateChanged(false, true);
    session.EnterMenu();
    Check(session.MenuFinished(false) == SessionAction::Refresh && session.Mode() == SwitcherMode::Sticky, "menu Alt-up becomes sticky");
    Check(session.EndPointer() == SessionAction::None, "menu clears deferred commit");
    Check(session.Escape() == SessionAction::Cancel, "sticky Escape cancels");
    session.Close();
    session.Cycle(3);
    session.EnterMenu();
    Check(session.MenuFinished(true) == SessionAction::Refresh && session.Mode() == SwitcherMode::Cycling, "either Alt keeps cycling");
    session.Close();
    session.Cycle(3);
    session.BeginPointer();
    Check(session.Cycle(3) == SessionAction::None && session.Mode() == SwitcherMode::Cycling,
          "Tab during a pointer gesture keeps the displayed selection frozen");
    session.EndPointer();
    session.EnterMenu();
    Check(session.Cycle(3) == SessionAction::None && session.Mode() == SwitcherMode::ContextMenu,
          "Tab received while the tile menu is open preserves the menu and its selection");
    Check(session.MenuFinished(false) == SessionAction::Refresh &&
          session.Mode() == SwitcherMode::Sticky,
          "releasing Alt in the tile menu intentionally leaves the overlay sticky");
    Check(session.Escape() == SessionAction::Cancel,
          "sticky overlay remains cancellable after a menu-time cycle notification");
    Check(session.Cycle(3) == SessionAction::Show && session.Mode() == SwitcherMode::Cycling,
          "Tab received by a sticky overlay starts cycling again");
    session.BeginPointer();
    session.AltStateChanged(false, true);
    session.Close();
    Check(session.Cycle(3) == SessionAction::Show && session.EndPointer() == SessionAction::None,
          "closing clears the deferred pointer commit before a new cycle");
    session.Close();
    Check(session.Cycle(1) == SessionAction::None, "one candidate cannot start a session");
}

void WindowEventPolicyTests()
{
    Check(IsCatalogRefreshEvent(EVENT_OBJECT_CREATE) &&
          IsCatalogRefreshEvent(EVENT_OBJECT_DESTROY) &&
          IsCatalogRefreshEvent(EVENT_OBJECT_SHOW) &&
          IsCatalogRefreshEvent(EVENT_OBJECT_HIDE) &&
          IsCatalogRefreshEvent(EVENT_OBJECT_NAMECHANGE) &&
          IsCatalogRefreshEvent(EVENT_OBJECT_CLOAKED) &&
          IsCatalogRefreshEvent(EVENT_OBJECT_UNCLOAKED),
          "candidate lifetime, visibility, title, and cloak events refresh the catalog");
    Check(!IsCatalogRefreshEvent(EVENT_OBJECT_LOCATIONCHANGE),
          "location changes use the thumbnail-only path");
}

void TrayIconRegistrationTests()
{
    GdiPlusSession gdiplus;
    Check(gdiplus.Start(), "tray test needs GDI+");

    // Simulate Explorer starting late without changing the desktop's real icons.
    static std::vector<DWORD> calls;
    static std::wstring lastTip;
    static std::optional<DWORD> failOperation;
    const auto notify = [](DWORD operation, NOTIFYICONDATAW* data) -> BOOL {
        calls.push_back(operation);
        if (operation == NIM_ADD) lastTip = data->szTip;
        return operation != failOperation;
    };
    TrayIcon tray(notify);
    calls.clear();
    failOperation = NIM_ADD;
    const auto beforeStart = GetTickCount64();
    tray.Initialize(GetDesktopWindow());
    tray.SetInputEnabled(false);
    tray.RetryIfDue(beforeStart + 999);
    Check(calls == std::vector<DWORD>{ NIM_ADD }, "retry must wait while the shell starts");

    calls.clear();
    failOperation = NIM_SETVERSION;
    const auto firstRetry = GetTickCount64() + 1000;
    tray.RetryIfDue(firstRetry);
    tray.RetryIfDue(firstRetry + 1999);
    Check(calls == std::vector<DWORD>{ NIM_ADD, NIM_SETVERSION, NIM_DELETE },
          "a partial registration must be removed and the next retry delayed");

    calls.clear();
    failOperation.reset();
    tray.RetryIfDue(firstRetry + 2000);
    tray.RetryIfDue(GetTickCount64() + 60000);
    Check(calls == std::vector<DWORD>{ NIM_ADD, NIM_SETVERSION } &&
          lastTip == L"AltTabC（一時停止中）",
          "retry must restore the current icon state and stop on success");

    failOperation = NIM_ADD;
    tray.ReRegister();
    auto retry = GetTickCount64() + 1000;
    for (const UINT delay : { 2000u, 4000u, 8000u, 15000u, 15000u }) {
        calls.clear();
        tray.RetryIfDue(retry);
        retry += delay;
        tray.RetryIfDue(retry - 1);
        Check(calls == std::vector<DWORD>{ NIM_ADD }, "incorrect tray retry interval");
    }
    calls.clear();
    failOperation.reset();
    tray.ReRegister();
    tray.RetryIfDue(GetTickCount64() + 60000);
    Check(calls == std::vector<DWORD>{ NIM_DELETE, NIM_ADD, NIM_SETVERSION },
          "taskbar creation must retry immediately and cancel the pending retry");

    failOperation = NIM_ADD;
    tray.ReRegister();
    tray.Shutdown();
    calls.clear();
    tray.RetryIfDue(GetTickCount64() + 60000);
    Check(calls.empty(), "shutdown must cancel pending icon registration");
}

void TrayVisibilityPolicyTests()
{
    using State = TrayVisibilityState;
    using Transition = TrayVisibilityTransition;
    Check(EvaluateTrayVisibility(State::Hiding, true, false) == Transition::Wait &&
          EvaluateTrayVisibility(State::Hiding, false, false) == Transition::MarkStored &&
          EvaluateTrayVisibility(State::Hiding, true, true) == Transition::CancelHide,
          "tray hide waits, completes on observation, and rolls back on timeout");
    Check(EvaluateTrayVisibility(State::Restoring, false, false) == Transition::Wait &&
          EvaluateTrayVisibility(State::Restoring, true, false) == Transition::CompleteRestore &&
          EvaluateTrayVisibility(State::Restoring, false, true) == Transition::RestoreTimedOut,
          "tray restore activates only after visibility and remains retryable after timeout");
    Check(EvaluateTrayVisibility(State::Stored, true, false) ==
              Transition::RemoveExternallyShown,
          "an externally shown stored window leaves tray ownership");
}

void DisplayModelTests()
{
    const auto a = Token(1), b = Token(2), c = Token(3);
    ControllerDisplayModel model;
    model.Replace({ Item(a), Item(b), Item(c) });
    model.BeginCycle(0, true);
    Check(model.SelectedToken() == b && model.SelectedIndex() == 1,
          "forward cycle selects the next controller-owned token");

    OverlaySnapshot rendered = model.Snapshot();
    model.Advance(true);
    Check(model.SelectedToken() == c && rendered.items[rendered.selected].token == b,
          "a view copy cannot replace the controller selection");
    rendered.selected = 0;
    Check(model.SelectedToken() == c,
          "mutating a rendered snapshot cannot feed state back into the controller model");

    model.Replace({ Item(a), Item(b) }, c, 1);
    Check(model.SelectedToken() == b && model.SelectedIndex() == 1,
          "a removed selection uses the explicit fallback index");
    Check(!model.IndexOf(c) && model.IndexOf(b) == 1,
          "current display tokens distinguish a removed pointer target from its replacement index");

    model.Replace({ Item(b), Item(a) }, b);
    Check(model.SelectedToken() == b && model.SelectedIndex() == 0,
          "reconciliation preserves a surviving selected token after reordering");
    model.BeginCycle(99, false);
    Check(model.SelectedToken() == a,
          "an unavailable foreground falls back to index zero before reverse cycling");
    model.Clear();
    Check(model.Count() == 0 && !model.SelectedToken(),
          "closing the controller model clears the active selection");
}

void ThumbnailPolicyTests()
{
    const auto immediate = SelectThumbnailRetry(0);
    Check(immediate.schedule && immediate.delayMs == 50 && immediate.retryNumber == 1 &&
              !immediate.exhausted,
          "thumbnail retry policy selects the first retry from a count");
    const auto final = SelectThumbnailRetry(2);
    Check(final.schedule && final.delayMs == 200 && final.retryNumber == 3 &&
              !final.exhausted,
          "thumbnail retry policy selects the final scheduled retry from a count");
    const auto exhaustedDecision = SelectThumbnailRetry(3);
    Check(!exhaustedDecision.schedule && exhaustedDecision.delayMs == 0 &&
              exhaustedDecision.retryNumber == 0 && exhaustedDecision.exhausted,
          "thumbnail retry policy becomes exhausted after its retry table");

    ThumbnailRetryPolicy retry;
    Check(retry.AttemptNumber() == 1 && !retry.Pending() && !retry.Exhausted(),
          "thumbnail recovery starts with an immediate attempt");
    const auto first = retry.OnFailure();
    Check(first.schedule && first.delayMs == 50 && first.retryNumber == 1 &&
          retry.Pending() && retry.AttemptNumber() == 2,
          "first thumbnail failure schedules the 50ms retry");
    retry.BeginRetry();
    const auto second = retry.OnFailure();
    Check(second.schedule && second.delayMs == 100 && second.retryNumber == 2,
          "second thumbnail failure schedules the 100ms retry");
    retry.BeginRetry();
    const auto third = retry.OnFailure();
    Check(third.schedule && third.delayMs == 200 && third.retryNumber == 3,
          "third thumbnail failure schedules the 200ms retry");
    retry.BeginRetry();
    const auto exhausted = retry.OnFailure();
    Check(!exhausted.schedule && exhausted.retryNumber == 0 && exhausted.exhausted &&
          retry.Exhausted(),
          "four failed attempts exhaust thumbnail recovery without polling");
    retry.Reset();
    Check(retry.AttemptNumber() == 1 && !retry.Pending() && !retry.Exhausted(),
          "an explicit thumbnail refresh restarts recovery");
    const auto scheduledBeforeSuccess = retry.OnFailure();
    Check(scheduledBeforeSuccess.schedule && retry.Pending(),
          "a pending thumbnail retry exists before successful configuration");
    retry.Succeed();
    Check(retry.AttemptNumber() == 1 && !retry.Pending() && !retry.Exhausted(),
          "successful thumbnail configuration cancels recovery");

    Check(SelectThumbnailSourceMode(S_OK, SIZE{ 1920, 1080 }) == ThumbnailSourceMode::Cropped,
          "a valid DWM source size enables cover cropping");
    Check(SelectThumbnailSourceMode(E_FAIL, SIZE{ 1920, 1080 }) == ThumbnailSourceMode::FullWindow &&
          SelectThumbnailSourceMode(S_OK, SIZE{}) == ThumbnailSourceMode::FullWindow,
          "failed or empty DWM source queries retain the full-window preview path");
}

void PageBoundaryTests()
{
    ControllerDisplayModel model;
    std::vector<WindowItem> items;
    for (std::uintptr_t hwnd = 1; hwnd <= 8; ++hwnd) items.push_back(Item(Token(hwnd)));
    model.Replace(std::move(items));
    model.BeginCycle(2, true);
    Check(model.SelectedIndex() == 3 &&
          AltWindowCycleLogic::PageStartForSelection(3, 8, 3) == 3,
          "forward cycling crosses to the next page at its exact boundary");
    model.BeginCycle(3, false);
    Check(model.SelectedIndex() == 2 &&
          AltWindowCycleLogic::PageStartForSelection(2, 8, 3) == 0,
          "reverse cycling crosses back to the preceding page");
    model.BeginCycle(7, true);
    Check(model.SelectedIndex() == 0 &&
          AltWindowCycleLogic::PageStartForSelection(0, 8, 3) == 0,
          "forward cycling wraps from a partial last page to the first page");
    model.BeginCycle(0, false);
    Check(model.SelectedIndex() == 7 &&
          AltWindowCycleLogic::PageStartForSelection(7, 8, 3) == 6,
          "reverse cycling wraps to the partial last page");
}

void ArrowNavigationTests()
{
    Check(IsArrowVirtualKey(VK_LEFT) && IsArrowVirtualKey(VK_RIGHT) &&
          IsArrowVirtualKey(VK_UP) && IsArrowVirtualKey(VK_DOWN) &&
          !IsArrowVirtualKey(VK_TAB), "only arrow virtual keys navigate the grid");
    Check(NextGridArrowIndex(VK_LEFT, 0, 8, 3) == 7 &&
          NextGridArrowIndex(VK_RIGHT, 7, 8, 3) == 0 &&
          NextGridArrowIndex(VK_RIGHT, 2, 8, 3) == 3 &&
          NextGridArrowIndex(VK_LEFT, 3, 8, 3) == 2,
          "horizontal navigation crosses rows and wraps across the full list");
    Check(NextGridArrowIndex(VK_UP, 1, 8, 3) == 7 &&
          NextGridArrowIndex(VK_DOWN, 7, 8, 3) == 1 &&
          NextGridArrowIndex(VK_DOWN, 4, 8, 3) == 7 &&
          NextGridArrowIndex(VK_DOWN, 5, 8, 3) == 2,
          "vertical navigation wraps within existing tiles in the same column");
    Check(NextGridArrowIndex(VK_DOWN, 5, 14, 3) == 8 &&
          NextGridArrowIndex(VK_UP, 8, 14, 3) == 5 &&
          NextGridArrowIndex(VK_UP, 0, 14, 3) == 12,
          "vertical navigation crosses fixed-size page boundaries");
    Check(NextGridArrowIndex(VK_UP, 0, 3, 1) == 2 &&
          NextGridArrowIndex(VK_DOWN, 2, 3, 1) == 0 &&
          NextGridArrowIndex(VK_DOWN, 1, 1, 1) == 0 &&
          NextGridArrowIndex(VK_DOWN, 0, 0, 0) == 0,
          "one-column and empty displays remain bounded");

    SuppressedArrowKeyLedger suppressed;
    suppressed.SuppressDown(VK_LEFT);
    suppressed.SuppressDown(VK_RIGHT);
    Check(suppressed.Contains(VK_LEFT) && suppressed.Contains(VK_RIGHT) &&
          suppressed.ConsumeUp(VK_LEFT) && !suppressed.Contains(VK_LEFT) &&
          suppressed.Contains(VK_RIGHT) && suppressed.ConsumeUp(VK_RIGHT) &&
          !suppressed.ConsumeUp(VK_RIGHT),
          "overlapping arrow presses retain independent matching releases");
    Check(ArrowNavigationMessage(VK_UP) == WM_APP_ARROW_UP &&
          ArrowVirtualKeyFromMessage(WM_APP_ARROW_UP) == VK_UP,
          "arrow message preserves its direction");
    const auto pointerContext = UnpackArrowMessageContext(PackArrowMessageContext(true));
    Check(pointerContext.pointerActive &&
          !UnpackArrowMessageContext(PackArrowMessageContext(false)).pointerActive,
          "arrow message preserves pointer state at key-down");
}

void InputTests()
{
    ModifierLedger keys{};
    keys.leftAlt = 1;
    const auto facts = [&](std::size_t candidateCount, bool inputReady, ULONGLONG heartbeat,
                           ModifierLedger modifiers, ActivationAdmissionSnapshot worker,
                           ULONGLONG now, bool inputEnabled = true) {
        return NewChordFacts{ candidateCount, inputReady, heartbeat, modifiers, worker,
                              now, inputEnabled };
    };
    Check(SelectNewChordOwner(facts(2, true, 1000, keys,
                                         { ActivationAdmissionState::Idle, 0 }, 1100)) ==
              ChordOwner::AltTabC,
          "a healthy UI with candidates and an idle worker owns a new Alt chord");
    Check(SelectNewChordOwner(facts(2, true, 1000, keys,
                                         { ActivationAdmissionState::Busy, 601 }, 1100)) ==
              ChordOwner::AltTabC &&
          SelectNewChordOwner(facts(2, true, 1000, keys,
                                         { ActivationAdmissionState::Busy, 600 }, 1100)) ==
              ChordOwner::Windows,
          "worker busy admission changes exactly at 500ms");
    Check(SelectNewChordOwner(facts(1, true, 1000, keys,
                                         { ActivationAdmissionState::Idle, 0 }, 1100)) ==
              ChordOwner::Windows &&
          SelectNewChordOwner(facts(2, true, 1000, keys,
                                         { ActivationAdmissionState::Terminal, 0 }, 1100)) ==
              ChordOwner::Windows,
          "insufficient candidates and terminal workers use Windows");
    Check(SelectNewChordOwner(facts(2, true, 351, keys,
                                         { ActivationAdmissionState::Idle, 0 }, 1100)) ==
              ChordOwner::AltTabC &&
          SelectNewChordOwner(facts(2, true, 350, keys,
                                         { ActivationAdmissionState::Idle, 0 }, 1100)) ==
              ChordOwner::Windows &&
          SelectNewChordOwner(facts(2, false, 1000, keys,
                                         { ActivationAdmissionState::Idle, 0 }, 1100)) ==
              ChordOwner::Windows,
          "UI heartbeat admission changes exactly at 750ms and requires input readiness");
    Check(SelectNewChordOwner(facts(2, true, 1000, keys,
                                         { ActivationAdmissionState::Idle, 0 }, 1100,
                                         false)) == ChordOwner::Windows,
          "a user-paused input hook passes a new chord to Windows");
    Check(ShouldOwnOverlayCommand(true, false, false, true), "healthy overlay owns command keys");
    Check(!ShouldOwnOverlayCommand(false, false, false, true),
          "a closed overlay does not capture command keys");
    Check(!ShouldOwnOverlayCommand(true, true, false, true), "popup menu owns command keys");
    Check(!ShouldOwnOverlayCommand(true, false, true, true), "modal dialog owns command keys");
    Check(!ShouldOwnOverlayCommand(true, false, false, false), "unhealthy UI passes command keys through");

    PointerDismissalFacts pointerFacts{};
    pointerFacts.buttonDown = true;
    pointerFacts.healthy = true;
    pointerFacts.menuActive = true;
    pointerFacts.overlayActive = true;
    Check(SelectPointerDismissalTarget(pointerFacts) == PointerDismissalTarget::Menu,
          "an outside click targets the menu before the overlay");
    pointerFacts.overMenu = true;
    Check(SelectPointerDismissalTarget(pointerFacts) == PointerDismissalTarget::None,
          "a click inside the tile menu remains in the menu");
    pointerFacts.menuActive = false;
    pointerFacts.overMenu = false;
    Check(SelectPointerDismissalTarget(pointerFacts) == PointerDismissalTarget::Overlay,
          "an outside click targets the overlay after the menu closes");
    pointerFacts.overOverlay = true;
    Check(SelectPointerDismissalTarget(pointerFacts) == PointerDismissalTarget::None,
          "a click inside the overlay does not dismiss it");
    pointerFacts.overOverlay = false;
    pointerFacts.modalDialogActive = true;
    Check(SelectPointerDismissalTarget(pointerFacts) == PointerDismissalTarget::None,
          "the rename dialog suspends outside-click dismissal");

    SuppressedMouseButtonLedger mouseButtons{};
    mouseButtons.Suppress(1u << 0);
    mouseButtons.Suppress(1u << 1);
    Check(mouseButtons.Consume(1u << 0) && !mouseButtons.Empty(),
          "a dismissed mouse down retains other suppressed buttons");
    Check(!mouseButtons.Consume(1u << 2),
          "an unrelated mouse up is not suppressed");
    Check(mouseButtons.Consume(1u << 1) && mouseButtons.Empty(),
          "each matching mouse up is consumed exactly once");
    Check(!mouseButtons.Consume(1u << 1),
          "a completed mouse pair is not suppressed twice");
    Check(keys.IsAltTabChord(), "left Alt starts an Alt-Tab chord");
    keys = {}; keys.rightAlt = 1; keys.rightShift = 1;
    Check(keys.IsAltTabChord() && keys.AnyShift(), "right Alt and right Shift");
    keys.leftCtrl = 1;
    Check(!keys.IsAltTabChord() &&
              SelectNewChordOwner(facts(2, true, 1000, keys,
                                             { ActivationAdmissionState::Idle, 0 }, 1100)) ==
                  ChordOwner::Windows,
          "Ctrl combination gives the chord to Windows");
    keys = {}; keys.rightAlt = 1; keys.leftCtrl = 1;
    Check(keys.IsAltGr() && !keys.IsAltTabChord(), "AltGr passes through");
    keys = {};
    Check(SelectNewChordOwner(facts(2, true, 1000, keys,
                                         { ActivationAdmissionState::Idle, 0 }, 1100)) ==
              ChordOwner::None,
          "Tab without Alt does not establish a chord owner");
    keys = {}; keys.leftAlt = 1; keys.rightAlt = 1; keys.leftShift = 1;
    Check(keys.AnyAlt() && keys.AnyShift(), "both Alt and either Shift aggregate");
    ChordLedger chord{};
    Check(chord.Begin(ChordOwner::AltTabC) == ChordOwner::AltTabC,
          "an admitted AltTabC chord is owned by the application");
    Check(chord.Begin(ChordOwner::Windows) == ChordOwner::AltTabC,
          "an owned chord keeps its original owner");
    Check(!chord.OnAltMask(2) && chord.Owner() == ChordOwner::AltTabC,
          "releasing one of two Alt keys preserves chord ownership");
    Check(chord.OnAltMask(0) && chord.Owner() == ChordOwner::None,
          "the final Alt release clears an AltTabC chord");
    Check(chord.Begin(ChordOwner::Windows) == ChordOwner::Windows &&
              chord.Begin(ChordOwner::AltTabC) == ChordOwner::Windows,
          "a Windows chord stays native even when admission later changes");
    chord.OnAltMask(0);
    Check(chord.Begin(ChordOwner::AltTabC) == ChordOwner::AltTabC,
          "releasing the previous chord allows the application to own the next chord");
    chord.FallBackBeforeFirstSuppression();
    Check(chord.Owner() == ChordOwner::Windows,
          "a failed first dispatch can pass the entire untouched chord to Windows");
    SuppressedKeyLedger suppressed{};
    suppressed.SuppressTabDown();
    Check(suppressed.ConsumeTabUp() && !suppressed.ConsumeTabUp(), "suppressed Tab-up consumed once");
    Check(suppressed.ClassifyMenuKey(VK_ESCAPE, true, false, false, true, true) == MenuKeyDisposition::PassThrough,
          "menu Escape passes outside menu");
    Check(suppressed.ClassifyMenuKey(VK_ESCAPE, true, false, true, true, false) == MenuKeyDisposition::PassThrough,
          "menu Escape fails open when UI is unhealthy");
    Check(suppressed.ClassifyMenuKey(VK_ESCAPE, true, false, true, true, true) == MenuKeyDisposition::Request,
          "healthy menu Escape requests cancellation");
    Check(suppressed.ClassifyMenuKey(VK_ESCAPE, true, false, true, true, true) == MenuKeyDisposition::Request,
          "failed cancellation post leaves Escape unsuppressed");
    suppressed.SuppressMenuKeyDown(VK_ESCAPE);
    Check(suppressed.ClassifyMenuKey(VK_ESCAPE, true, false, false, true, true) == MenuKeyDisposition::Suppress,
          "menu Escape repeat remains suppressed after menu closes");
    Check(suppressed.ClassifyMenuKey(VK_ESCAPE, false, true, false, true, true) == MenuKeyDisposition::Suppress,
          "suppressed menu Escape-up is consumed");
    Check(suppressed.ClassifyMenuKey(VK_ESCAPE, false, true, false, true, true) == MenuKeyDisposition::PassThrough,
          "menu Escape suppression clears on key-up");

    Check(MenuCommandFromVirtualKey('R') == MenuCommand::Rename &&
          MenuCommandFromVirtualKey('B') == MenuCommand::ResetName &&
          MenuCommandFromVirtualKey('D') == MenuCommand::Defer &&
          MenuCommandFromVirtualKey('S') == MenuCommand::StoreToTray &&
          MenuCommandFromVirtualKey('T') == MenuCommand::ToggleTopMost &&
          MenuCommandFromVirtualKey('C') == MenuCommand::Close &&
          MenuCommandFromVirtualKey('M') == MenuCommand::ToggleMute &&
          !MenuCommandFromVirtualKey('X'), "tile menu access-key map is exact");
    Check(WindowActionFromMenuCommand(MenuCommand::Rename) == WindowAction::Rename &&
          WindowActionFromMenuCommand(MenuCommand::ResetName) == WindowAction::ResetName &&
          WindowActionFromMenuCommand(MenuCommand::Defer) == WindowAction::Defer &&
          WindowActionFromMenuCommand(MenuCommand::StoreToTray) == WindowAction::StoreToTray &&
          WindowActionFromMenuCommand(MenuCommand::ToggleTopMost) == WindowAction::ToggleTopMost &&
          WindowActionFromMenuCommand(MenuCommand::Close) == WindowAction::Close,
          "every access key routes to the matching existing window action");
    Check(IsMenuCommandEnabled(MenuCommand::Rename, false) &&
          !IsMenuCommandEnabled(MenuCommand::ResetName, false) &&
          IsMenuCommandEnabled(MenuCommand::ResetName, true),
          "reset-name access key follows the menu enabled state");
    Check(!IsMenuCommandEnabled(MenuCommand::ToggleMute, false, false) &&
          IsMenuCommandEnabled(MenuCommand::ToggleMute, false, true) &&
          WindowActionFromMenuCommand(MenuCommand::ToggleMute) == WindowAction::ToggleMute,
          "mute shortcut follows audio availability and routes to the audio action");
    Check(suppressed.ClassifyMenuKey('R', true, false, true, false, true) == MenuKeyDisposition::PassThrough,
          "Ctrl or Win modified menu commands pass through");
    Check(suppressed.ClassifyMenuKey('R', true, false, true, true, true) == MenuKeyDisposition::Request,
          "healthy active menu owns its access key");
    suppressed.SuppressMenuKeyDown('R');
    Check(suppressed.ClassifyMenuKey('R', true, false, false, true, true) == MenuKeyDisposition::Suppress,
          "menu command repeat remains suppressed after menu closes");
    Check(suppressed.ClassifyMenuKey('D', true, false, true, true, true) == MenuKeyDisposition::PassThrough,
          "a second command is not captured while the first key is held");
    Check(suppressed.ClassifyMenuKey('R', false, true, false, true, true) == MenuKeyDisposition::Suppress,
          "menu command key-up is consumed exactly once");
    Check(suppressed.ClassifyMenuKey('R', false, true, false, true, true) == MenuKeyDisposition::PassThrough,
          "menu command suppression clears on key-up");

    for (const LONG coordinate : { (std::numeric_limits<LONG>::min)(), -123456L, 0L,
                                   234567L, (std::numeric_limits<LONG>::max)() }) {
        Check(UnpackMenuPointerX(PackMenuPointerX(coordinate)) == coordinate &&
              UnpackMenuPointerY(PackMenuPointerY(coordinate)) == coordinate,
              "menu pointer message preserves full signed 32-bit virtual-screen coordinates");
    }

    const LPARAM payload = PackHookEvent(HookAction::AltStateChanged, 2, 0xfedcba98u, true);
    const HookEvent event = UnpackHookEvent(payload);
    Check(event.action == HookAction::AltStateChanged && event.altMask == 2 && event.pointerActive &&
          event.timestamp == 0xfedcba98u, "hook event preserves observed modifier state and timestamp");
}

void ActivationTests()
{
    const auto a = Token(1), b = Token(2);
    PendingActivation pending;
    pending.Begin(a, { 100 }, 250);
    Check(pending.Token() == a && pending.StartedAt() == 100, "activation request begins");
    Check(pending.Observe(b, { 200 }) == ActivationObservation::Unrelated && pending.Token(),
          "unrelated foreground does not complete request");
    Check(pending.Observe(a, { 349 }) == ActivationObservation::Succeeded && !pending.Token(),
          "matching foreground completes request before deadline");
    pending.Begin(a, { 500 }, 250);
    Check(pending.Observe(a, { 500 }) == ActivationObservation::Succeeded && !pending.Token(),
          "a matching foreground observation at the start tick completes activation");
    pending.Begin(a, { 500 }, 250);
    Check(pending.Observe(a, { 750 }) == ActivationObservation::Expired && !pending.Token(),
          "matching foreground at deadline is late");
    pending.Begin(a, { 1200 }, 250);
    pending.Begin(b, { 1410 }, 250);
    Check(pending.Token() == b &&
          pending.Observe(a, { 1420 }) == ActivationObservation::Unrelated,
          "new activation supersedes the old target");

    auto fingerprinted = a;
    FILETIME one{ 1, 0 }, two{ 2, 0 };
    fingerprinted.processCreationTime = one;
    auto conflicting = a;
    conflicting.processCreationTime = two;
    Check(fingerprinted == conflicting, "stable identity excludes optional fingerprints");
    Check(!FingerprintsCompatible(fingerprinted, conflicting),
          "conflicting optional fingerprints reject a stale target");
}

void ControllerEventTests()
{
    const auto a = Token(1), b = Token(2), c = Token(3);
    ControllerEventState events;
    Check(events.ObserveForeground(a, { 100 }), "first foreground promotes");
    Check(events.ObserveForeground(b, { 120 }), "new foreground promotes");
    Check(!events.ObserveForeground(a, { 110 }),
          "late delivery of an older foreground observation is ignored");
    Check(!events.ObserveForeground(a, { 119 }),
          "an older foreground timestamp wins over later callback delivery order");
    Check(!events.ObserveForeground(b, { 121 }),
          "duplicate foreground observation preserves manual order");
    Check(events.ObserveForeground(b, { 122 }, false),
          "a known foreground is promoted when reconciliation had to re-add it");
    Check(events.ObserveForeground(c, { 122 }),
          "a different foreground received in the same tick updates the observed target");

    RuntimeOrder order;
    order.Synchronize({ a, b });
    ControllerEventState connectedEvents;
    if (connectedEvents.ObserveForeground(a, { 100 })) order.RecordActivation(a);
    if (connectedEvents.ObserveForeground(b, { 120 })) order.RecordActivation(b);
    Check(order.MoveRelativeTo(a, b), "manual reorder after observed foreground");
    if (connectedEvents.ObserveForeground(a, { 110 })) order.RecordActivation(a);
    if (connectedEvents.ObserveForeground(b, { 121 })) order.RecordActivation(b);
    Check(order.Items() == std::vector<WindowToken>({ a, b }),
          "late and duplicate foreground events cannot undo manual order");

    events.ArmDeferredCommit(b);
    events.Invalidate(b.hwnd);
    Check(events.TakeDeferredCommit() == b,
          "destroyed deferred target remains explicit instead of falling back by index");
    Check(!events.TakeDeferredCommit(), "deferred target is consumed once");

    events.RememberPointerCompletion(b);
    const auto completed = events.TakePointerCompletion();
    Check(completed && completed->selected == b,
          "late Alt-up uses the token captured when the pointer gesture completed");
    Check(!events.TakePointerCompletion(), "completed pointer state is consumed once");

    const auto normalAlt = events.ResolveAltRelease(false, false, a);
    Check(normalAlt.disposition == PointerAltDisposition::Normal,
          "Alt-up outside a pointer gesture follows the normal session path");
    const auto orphanedAlt = events.ResolveAltRelease(true, false, a);
    Check(orphanedAlt.disposition == PointerAltDisposition::Cancel,
          "Alt-up captured during a missing gesture cannot commit a replacement by index");
    events.RememberPointerCompletion(b);
    const auto delayedAlt = events.ResolveAltRelease(true, false, a);
    Check(delayedAlt.disposition == PointerAltDisposition::Commit && delayedAlt.target == b,
          "delayed Alt-up commits the token retained at pointer completion");
    events.RememberPointerCompletion(b);
    events.ClearPointerCompletion();
    Check(events.ResolveAltRelease(true, false, a).disposition == PointerAltDisposition::Cancel,
          "clearing pointer completion prevents a later release from committing its old target");
    events.RememberPointerCompletion(std::nullopt);
    Check(events.ResolveAltRelease(true, false, a).disposition == PointerAltDisposition::Cancel,
          "a gesture completed without a target cannot commit the current replacement selection");
    const auto activeAlt = events.ResolveAltRelease(true, true, c);
    Check(activeAlt.disposition == PointerAltDisposition::Defer &&
          events.TakeDeferredCommit() == c,
          "Alt-up processed during the gesture defers the current token exactly once");

    const ULONGLONG afterWrap = (1ull << 32) + 25;
    Check(ExpandEventTick(10, afterWrap) == (1ull << 32) + 10,
          "event tick expands into the current wrap epoch");
    const ULONGLONG beforeWrap = (1ull << 32) - 10;
    Check(ExpandEventTick(0xfffffff0u, beforeWrap) == 0xfffffff0ull,
          "event tick expands into the previous wrap epoch");
}

void MetadataTests()
{
    const auto a = Token(1), newer = Token(1, 2);
    MetadataLedger ledger;
    Check(ledger.Begin(a), "first metadata request starts");
    Check(!ledger.Begin(a), "pending metadata request is coalesced");
    Check(ledger.Accept(a), "matching metadata result is accepted");
    Check(!ledger.Begin(a), "iconless completion is cached");
    ledger.Retain({});
    Check(!ledger.Accept(a), "removed candidates reject delayed metadata");
    Check(ledger.Begin(a), "returning candidate starts a refresh");
    Check(ledger.Accept(a) && ledger.Accept(a),
          "old and refreshed results for a returning candidate are both accepted in order");
    Check(!ledger.Begin(a), "refreshed metadata remains cached");
    ledger.Invalidate(a.hwnd);
    Check(ledger.Begin(newer), "new incarnation starts its metadata request");
    Check(!ledger.Accept(a), "old metadata result cannot complete a new incarnation");
    ledger.Retain({});
    Check(!ledger.Accept(newer), "removed replacement rejects delayed metadata");

    auto firstProcess = a, reusedProcess = a;
    firstProcess.processCreationTime = FILETIME{ 1, 0 };
    reusedProcess.processCreationTime = FILETIME{ 2, 0 };
    Check(ledger.Begin(firstProcess) && ledger.Begin(reusedProcess),
          "changed process fingerprint starts a replacement request");
    Check(!ledger.Accept(firstProcess) && ledger.Accept(reusedProcess),
          "incompatible process fingerprint cannot replace current metadata");
}

void InteractionGateTests()
{
    InteractionGate gate;
    gate.BeginPointer();
    Check(gate.DefersModelUpdates(), "pointer freezes the displayed model");
    gate.DeferSynchronization();
    Check(gate.SynchronizationPending(), "deferred catalog update is remembered");
    gate.EndPointer();
    Check(!gate.DefersModelUpdates() && gate.SynchronizationPending(),
          "gesture end permits one reconciliation");
    gate.AppliedSynchronization();
    gate.SetMenuActive(true);
    Check(gate.DefersModelUpdates(), "menu also freezes the displayed model");
}

void IdentityRegistryTests()
{
    IdentityRegistry identities;
    FILETIME firstProcess{ 10, 0 }, reusedProcess{ 20, 0 };
    const HWND hwnd = reinterpret_cast<HWND>(1);
    const auto withoutCreation = identities.Observe(reinterpret_cast<HWND>(2), 17, 18, std::nullopt);
    Check(identities.Validate(withoutCreation, 17, 18) &&
              identities.Validate(withoutCreation, 17, 18, firstProcess),
          "missing stored process creation time does not impose a live-time requirement");
    const auto first = identities.Observe(hwnd, 7, 8, firstProcess);
    Check(identities.Validate(first, 7, 8, firstProcess),
          "matching live process creation time validates while hidden");
    Check(!identities.Validate(first, 7, 8, reusedProcess),
          "live process generation mismatch rejects a hidden stale target");
    Check(!identities.Validate(first, 7, 8),
          "missing live process creation time rejects a stored process generation");
    const auto same = identities.Observe(hwnd, 7, 8, firstProcess);
    Check(same == first, "unchanged window retains incarnation");
    const auto reused = identities.Observe(hwnd, 7, 8, reusedProcess);
    Check(reused.incarnation != first.incarnation && !identities.Validate(first, 7, 8),
          "same HWND PID and TID with a new process generation invalidates the old token");
    identities.Invalidate(hwnd);
    const auto recreated = identities.Observe(hwnd, 7, 8, reusedProcess);
    Check(recreated.incarnation != reused.incarnation &&
              !identities.Validate(reused, 7, 8, reusedProcess) &&
              identities.Validate(recreated, 7, 8, reusedProcess),
          "destroyed lifetime cannot validate against identical HWND PID TID and process time");
}

void TitleRenamePolicyTests()
{
    Check(TitleRenameScopeFromSetting(false) == TitleRenameScope::OverlayOnly &&
          TitleRenameScopeFromSetting(true) == TitleRenameScope::NativeWindow,
          "rename setting maps directly to the requested scope");

    const auto first = RecordNativeTitleChange(L"Original", L"Shared name", std::nullopt);
    Check(first.originalTitle == L"Original" && first.appliedTitle == L"Shared name",
          "first native rename records its restoration boundary");

    const auto second = RecordNativeTitleChange(
        L"Shared name", L"Updated name", std::optional(first));
    Check(second.originalTitle == L"Original" && second.appliedTitle == L"Updated name",
          "re-renaming preserves the original title");

    Check(PlanNativeTitleRestore(std::nullopt, L"anything") ==
              NativeTitleRestoreAction::NothingToRestore &&
          PlanNativeTitleRestore(std::optional(second), L"Original") ==
              NativeTitleRestoreAction::AlreadyRestored &&
          PlanNativeTitleRestore(std::optional(second), L"Updated name") ==
              NativeTitleRestoreAction::RestoreOriginal &&
          PlanNativeTitleRestore(std::optional(second), L"Application update") ==
              NativeTitleRestoreAction::Conflict,
          "native title restoration distinguishes no-op, safe restore, and conflicts");
}

void RecoveryPolicyTests()
{
    Check(EvaluateActivationWatchdog(
              { ActivationAdmissionState::Busy, 1000 }, 2999) ==
              ActivationWatchdogAction::Wait &&
          EvaluateActivationWatchdog(
              { ActivationAdmissionState::Busy, 1000 }, 3000) ==
              ActivationWatchdogAction::Recover,
          "activation worker recovery changes exactly at two seconds");
    Check(EvaluateActivationWatchdog(
              { ActivationAdmissionState::Idle, 0 }, 3000) ==
              ActivationWatchdogAction::Clear &&
          EvaluateActivationWatchdog(
              { ActivationAdmissionState::Terminal, 1000 }, 3000) ==
              ActivationWatchdogAction::Clear,
          "an idle or terminal worker has no busy operation to recover");
    Check(EvaluateActivationWatchdog(
              { ActivationAdmissionState::Busy, 1001 }, 3000) ==
              ActivationWatchdogAction::Wait &&
          EvaluateActivationWatchdog(
              { ActivationAdmissionState::Busy, 1001 }, 3001) ==
              ActivationWatchdogAction::Recover,
          "worker recovery uses the current operation start time after a replacement");
    Check(!AutomaticRecoveryAllowed(1000, 30999) &&
          AutomaticRecoveryAllowed(1000, 31000) &&
          AutomaticRecoveryAllowed(std::nullopt, 1),
          "automatic recovery cooldown changes exactly at thirty seconds");
}

void RecoveryStateTests()
{
    const FILETIME creation{ 0x12345678u, 0x9abcdef0u };
    const PersistentWindowIdentity first{ 0x1234, 41, 42, creation };
    const PersistentWindowIdentity second{ 0x5678, 51, 52, std::nullopt };
    RecoveryState state;
    state.sourceProcessId = 99;
    state.sourceIntegrityLevel = SECURITY_MANDATORY_MEDIUM_RID;
    state.createdAt = 1000;
    state.lastAutomaticRecoveryAt = 950;
    state.inputEnabled = false;
    state.windowOrder = { first, second };
    state.aliases = {
        { first, L"回復名", NativeTitleState{ L"Original", L"Applied" } },
        { second, L"Local only", std::nullopt },
    };
    state.trayWindows = { { second, L"格納中" } };

    const auto encoded = EncodeRecoveryState(state);
    const auto decoded = encoded ? DecodeRecoveryState(*encoded) : std::nullopt;
    Check(decoded && decoded->sourceProcessId == state.sourceProcessId &&
          decoded->sourceIntegrityLevel == SECURITY_MANDATORY_MEDIUM_RID &&
          decoded->reason == RecoveryReason::ActivationWorkerTimeout &&
          decoded->createdAt == state.createdAt &&
          decoded->lastAutomaticRecoveryAt == state.lastAutomaticRecoveryAt &&
          !decoded->inputEnabled && decoded->windowOrder.size() == 2 &&
          decoded->windowOrder[0].processCreationTime &&
          CompareFileTime(&*decoded->windowOrder[0].processCreationTime, &creation) == 0 &&
          decoded->aliases.size() == 2 && decoded->aliases[0].name == L"回復名" &&
          decoded->aliases[0].nativeTitle &&
          decoded->aliases[0].nativeTitle->originalTitle == L"Original" &&
          decoded->trayWindows.size() == 1 && decoded->trayWindows[0].title == L"格納中",
          "recovery state codec did not preserve semantic state");
    if (encoded && !encoded->empty()) {
        auto truncated = *encoded;
        truncated.pop_back();
        Check(!DecodeRecoveryState(truncated),
              "recovery state codec accepted a truncated payload");
        auto unknownReason = *encoded;
        unknownReason[8] = std::byte{ 99 };
        Check(!DecodeRecoveryState(unknownReason),
              "recovery state codec accepted an unknown recovery reason");
    }

    state.reason = RecoveryReason::UserRequestedElevation;
    state.lastAutomaticRecoveryAt = 900;
    const auto elevatedEncoded = EncodeRecoveryState(state);
    const auto elevatedDecoded = elevatedEncoded
        ? DecodeRecoveryState(*elevatedEncoded) : std::nullopt;
    Check(elevatedDecoded &&
              elevatedDecoded->reason == RecoveryReason::UserRequestedElevation &&
              elevatedDecoded->lastAutomaticRecoveryAt == std::optional<ULONGLONG>(900),
          "manual elevation recovery state did not preserve its reason and cooldown history");
    const DWORD integrityLevel = state.sourceIntegrityLevel;
    state.sourceIntegrityLevel = 0;
    Check(!EncodeRecoveryState(state),
          "recovery state encoder accepted an unknown source integrity level");
    state.sourceIntegrityLevel = integrityLevel;
    state.reason = static_cast<RecoveryReason>(99);
    Check(!EncodeRecoveryState(state),
          "recovery state encoder accepted an unknown recovery reason");
    state.reason = RecoveryReason::UserRequestedElevation;

    const auto recoveryId = SaveRecoveryState(state);
    const auto loaded = recoveryId ? LoadRecoveryState(*recoveryId) : std::nullopt;
    if (recoveryId) DeleteRecoveryState(*recoveryId);
    Check(recoveryId && loaded && loaded->aliases.size() == state.aliases.size() &&
          !LoadRecoveryState(*recoveryId),
          "registry recovery snapshot was not written, loaded, and consumed exactly");
}
}

void RunForegroundActivationTests();
void RunActivationWorkerTests();

int main(int argc, char** argv)
{
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--overlay-live") {
            RunVisibleOverlayViewTests();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--audio-live") {
            RunVisibleAudioTests();
            return 0;
        }
        if (argc != 1) throw std::invalid_argument("Usage: AltTabC.Tests.exe [--overlay-live|--audio-live]");
        RuntimeOrderTests();
        WindowEligibilityTests();
        OverlayLayoutTests();
        RunOverlayViewTests();
        MiddleClickTests();
        DragReorderTests();
        SessionTests();
        WindowEventPolicyTests();
        TrayIconRegistrationTests();
        TrayVisibilityPolicyTests();
        DisplayModelTests();
        ThumbnailPolicyTests();
        TitleRenamePolicyTests();
        PageBoundaryTests();
        ArrowNavigationTests();
        InputTests();
        ActivationTests();
        ControllerEventTests();
        MetadataTests();
        InteractionGateTests();
        IdentityRegistryTests();
        RecoveryPolicyTests();
        RecoveryStateTests();
        RunStateModelTests();
        RunAppControllerIntegrationTests();
        RunForegroundActivationTests();
        RunActivationWorkerTests();
        RunRestartProcessTests();
        RunWindowCommandsTests();
        RunWindowAudioTests();
        RunMetadataLoaderTests();
    }
    catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        return 1;
    }
    std::cout << "All AltTabC native tests passed.\n";
    return 0;
}
