#pragma once
#include "CoreTypes.h"
#include "EventTime.h"
#include <utility>

namespace alttabc
{
enum class PointerAltDisposition { Normal, Defer, Commit, Cancel };

struct PointerAltDecision
{
    PointerAltDisposition disposition{ PointerAltDisposition::Normal };
    std::optional<WindowToken> target;
};

class ControllerEventState
{
public:
    struct CompletedPointer
    {
        std::optional<WindowToken> selected;
    };

    bool ObserveForeground(const WindowToken& token, ForegroundStamp stamp,
                           bool wasTracked = true);
    void RetainForeground(const std::vector<WindowToken>& candidates);
    void Invalidate(HWND hwnd);

    void ArmDeferredCommit(std::optional<WindowToken> token) { deferredCommit_ = std::move(token); }
    void ClearDeferredCommit() noexcept { deferredCommit_.reset(); }
    [[nodiscard]] std::optional<WindowToken> TakeDeferredCommit() noexcept
    {
        return std::exchange(deferredCommit_, std::nullopt);
    }
    void RememberPointerCompletion(std::optional<WindowToken> selected)
    {
        completedPointer_ = CompletedPointer{ std::move(selected) };
    }
    void ClearPointerCompletion() noexcept { completedPointer_.reset(); }
    [[nodiscard]] std::optional<CompletedPointer> TakePointerCompletion() noexcept
    {
        return std::exchange(completedPointer_, std::nullopt);
    }
    [[nodiscard]] PointerAltDecision ResolveAltRelease(
        bool occurredDuringPointer, bool pointerStillActive,
        std::optional<WindowToken> selected);

private:
    std::optional<WindowToken> lastForeground_;
    ForegroundStamp lastForegroundStamp_{};
    std::optional<WindowToken> deferredCommit_;
    std::optional<CompletedPointer> completedPointer_;
};
}
