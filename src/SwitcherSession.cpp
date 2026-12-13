#include "SwitcherSession.h"

namespace alttabc
{
SessionAction SwitcherSession::Cycle(std::size_t count)
{
    if (count < 2 || mode_ == SwitcherMode::Stopping)
        return SessionAction::None;
    if (mode_ == SwitcherMode::ContextMenu || pointerActive_) return SessionAction::None;
    const bool newCycle = mode_ == SwitcherMode::Closed || mode_ == SwitcherMode::Sticky;
    mode_ = SwitcherMode::Cycling;
    return newCycle ? SessionAction::Show : SessionAction::Refresh;
}

SessionAction SwitcherSession::AltStateChanged(bool anyAltDown, bool pointerGesture)
{
    if (mode_ != SwitcherMode::Cycling || anyAltDown) return SessionAction::None;
    if (pointerGesture || pointerActive_) { commitAfterPointer_ = true; return SessionAction::None; }
    return SessionAction::Commit;
}

void SwitcherSession::EnterMenu()
{
    if (mode_ == SwitcherMode::Cycling || mode_ == SwitcherMode::Sticky) {
        commitAfterPointer_ = false;
        mode_ = SwitcherMode::ContextMenu;
    }
}

SessionAction SwitcherSession::MenuFinished(bool anyAltDown)
{
    if (mode_ != SwitcherMode::ContextMenu) return SessionAction::None;
    mode_ = anyAltDown ? SwitcherMode::Cycling : SwitcherMode::Sticky;
    return SessionAction::Refresh;
}

SessionAction SwitcherSession::Enter()
{
    return (mode_ == SwitcherMode::Cycling || mode_ == SwitcherMode::Sticky) ? SessionAction::Commit : SessionAction::None;
}

SessionAction SwitcherSession::Escape()
{
    return (mode_ == SwitcherMode::Cycling || mode_ == SwitcherMode::Sticky) ? SessionAction::Cancel : SessionAction::None;
}

SessionAction SwitcherSession::EndPointer(bool actionCommits)
{
    pointerActive_ = false;
    if (actionCommits) { commitAfterPointer_ = false; return SessionAction::None; }
    if (mode_ == SwitcherMode::Stopping) { commitAfterPointer_ = false; return SessionAction::None; }
    if (commitAfterPointer_) { commitAfterPointer_ = false; return SessionAction::Commit; }
    return SessionAction::None;
}

void SwitcherSession::Close() noexcept
{
    if (mode_ != SwitcherMode::Stopping) mode_ = SwitcherMode::Closed;
    pointerActive_ = false;
    commitAfterPointer_ = false;
}
}
