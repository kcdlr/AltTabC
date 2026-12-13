#pragma once
#include "CoreTypes.h"

namespace alttabc
{
enum class SessionAction { None, Show, Refresh, Commit, Cancel };

class SwitcherSession
{
public:
    SessionAction Cycle(std::size_t count);
    SessionAction AltStateChanged(bool anyAltDown, bool pointerGesture);
    SessionAction MenuFinished(bool anyAltDown);
    SessionAction Enter();
    SessionAction Escape();
    void EnterMenu();
    void BeginPointer() noexcept { pointerActive_ = true; }
    SessionAction EndPointer(bool actionCommits = false);
    void Stop() noexcept { mode_ = SwitcherMode::Stopping; }
    void Close() noexcept;

    [[nodiscard]] SwitcherMode Mode() const noexcept { return mode_; }

private:
    SwitcherMode mode_{ SwitcherMode::Closed };
    bool pointerActive_{};
    bool commitAfterPointer_{};
};
}
