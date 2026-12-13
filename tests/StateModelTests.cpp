#include "StateModelTests.h"
#include "../src/ControllerDisplayModel.h"
#include "../src/ControllerEventState.h"
#include "../src/IdentityRegistry.h"
#include "../src/InteractionGate.h"
#include "../src/MetadataLedger.h"
#include "../third_party/powertoys/AltWindowCycleLogic.h"
#include <stdexcept>

using namespace alttabc;
namespace
{
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
WindowToken Token(std::uintptr_t hwnd, std::uint64_t incarnation = 1)
{
    return { reinterpret_cast<HWND>(hwnd), incarnation, static_cast<DWORD>(hwnd),
             static_cast<DWORD>(hwnd + 10), std::nullopt };
}
WindowItem Item(const WindowToken& token) { return { token, L"window", false }; }
}

void RunStateModelTests()
{
    const auto a = Token(1), b = Token(2), c = Token(3);
    Check(SelectReplacementIndex({}, 4, std::nullopt, std::nullopt) == 0,
          "empty display replacement has no selection");
    Check(SelectReplacementIndex({ Item(a), Item(b), Item(c) }, 0, b, std::nullopt) == 1,
          "replacement prefers a surviving token");
    Check(SelectReplacementIndex({ Item(a), Item(b) }, 0, c, 9) == 1,
          "replacement clamps a missing preferred token to the fallback");
    Check(SelectReplacementIndex({ Item(a), Item(b) }, 1, c, std::nullopt) == 1,
          "replacement keeps the current selection without a fallback");
    ControllerDisplayModel model;
    model.Replace({ Item(a), Item(b), Item(c) });
    model.BeginCycle(0, true);
    Check(model.SelectedToken() == b, "display model advances from the foreground token");
    const auto rendered = model.Snapshot();
    model.Advance(true);
    Check(model.SelectedToken() == c && rendered.items[rendered.selected].token == b,
          "render copy cannot replace controller selection");
    model.Replace({ Item(a), Item(b) }, c, 1);
    Check(model.SelectedToken() == b, "removed selection uses explicit fallback");

    ControllerEventState events;
    Check(events.ObserveForeground(a, { 100 }), "first foreground promotes");
    Check(events.ObserveForeground(b, { 120 }), "new foreground promotes");
    Check(!events.ObserveForeground(a, { 110 }), "older foreground timestamp is rejected");
    events.RetainForeground({ a, b });
    Check(!events.ObserveForeground(b, { 121 }),
          "retaining a foreground preserves duplicate suppression for manual order");
    events.RetainForeground({ a });
    Check(!events.ObserveForeground(b, { 110 }),
          "removing a foreground retains the timestamp watermark");
    Check(events.ObserveForeground(b, { 122 }),
          "re-added foreground promotes even when already tracked by the runtime order");
    Check(!events.ObserveForeground(b, { 123 }),
          "re-added foreground resumes duplicate suppression after promotion");
    events.ArmDeferredCommit(b);
    events.Invalidate(b.hwnd);
    Check(events.TakeDeferredCommit() == b,
          "destroyed deferred target stays explicit rather than falling back by index");
    events.RememberPointerCompletion(b);
    const auto delayed = events.ResolveAltRelease(true, false, a);
    Check(delayed.disposition == PointerAltDisposition::Commit && delayed.target == b,
          "delayed Alt-up commits the token retained at pointer completion");

    MetadataLedger metadata;
    Check(metadata.Begin(a) && metadata.Accept(a), "metadata result matches the tracked identity");
    Check(!metadata.Begin(a), "completed identity is not requested repeatedly");

    InteractionGate gate;
    gate.BeginPointer();
    gate.DeferSynchronization();
    Check(gate.DefersModelUpdates() && gate.SynchronizationPending(),
          "pointer gesture freezes and remembers model synchronization");

    IdentityRegistry identities;
    FILETIME firstTime{ 1, 0 }, secondTime{ 2, 0 };
    const HWND hwnd = reinterpret_cast<HWND>(99);
    const auto first = identities.Observe(hwnd, 7, 8, firstTime);
    const auto reused = identities.Observe(hwnd, 7, 8, secondTime);
    Check(reused.incarnation != first.incarnation && !identities.Validate(first, 7, 8),
          "changed process generation invalidates a reused HWND");

    using AltWindowCycleLogic::IsAltTabEligible;
    using AltWindowCycleLogic::WindowEligibility;
    Check(IsAltTabEligible(WindowEligibility{ true, false, true, false, false, false }),
          "visible root owner remains eligible when an owned popup is active");
    Check(IsAltTabEligible(WindowEligibility{ true, false, false, true, false, true }),
          "representative owned app window remains independently eligible");
    Check(IsAltTabEligible(WindowEligibility{ true, false, false, false, false, true }),
          "owned app window eligibility does not depend on last-active popup state");
}
