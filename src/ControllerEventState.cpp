#include "ControllerEventState.h"
#include <algorithm>

namespace alttabc
{
bool ControllerEventState::ObserveForeground(const WindowToken& token, ForegroundStamp stamp,
                                             bool wasTracked)
{
    if (stamp.occurredAt < lastForegroundStamp_.occurredAt) return false;
    const bool changed = !lastForeground_ || *lastForeground_ != token ||
        !FingerprintsCompatible(*lastForeground_, token);
    lastForeground_ = token;
    lastForegroundStamp_ = stamp;
    return changed || !wasTracked;
}

void ControllerEventState::RetainForeground(const std::vector<WindowToken>& candidates)
{
    if (!lastForeground_) return;
    const auto found = std::find(candidates.begin(), candidates.end(), *lastForeground_);
    if (found == candidates.end() || !FingerprintsCompatible(*found, *lastForeground_))
        lastForeground_.reset();
    // Keep the timestamp watermark: an old queued event must not restore stale focus.
}

void ControllerEventState::Invalidate(HWND hwnd)
{
    if (lastForeground_ && lastForeground_->hwnd == hwnd) lastForeground_.reset();
}

PointerAltDecision ControllerEventState::ResolveAltRelease(
    bool occurredDuringPointer, bool pointerStillActive,
    std::optional<WindowToken> selected)
{
    if (!occurredDuringPointer) return {};
    if (auto completed = TakePointerCompletion()) {
        return { completed->selected ? PointerAltDisposition::Commit
                                     : PointerAltDisposition::Cancel,
                 std::move(completed->selected) };
    }
    if (!pointerStillActive) return { PointerAltDisposition::Cancel, std::nullopt };
    ArmDeferredCommit(std::move(selected));
    return { PointerAltDisposition::Defer, std::nullopt };
}
}
