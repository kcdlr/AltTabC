#pragma once

namespace alttabc
{
enum class TrayVisibilityState { Hiding, Stored, Restoring };
enum class TrayVisibilityTransition {
    Wait,
    MarkStored,
    CompleteRestore,
    CancelHide,
    RestoreTimedOut,
    RemoveExternallyShown
};

[[nodiscard]] constexpr TrayVisibilityTransition EvaluateTrayVisibility(
    TrayVisibilityState state, bool visible, bool timedOut) noexcept
{
    switch (state) {
    case TrayVisibilityState::Hiding:
        if (!visible) return TrayVisibilityTransition::MarkStored;
        return timedOut ? TrayVisibilityTransition::CancelHide
                        : TrayVisibilityTransition::Wait;
    case TrayVisibilityState::Restoring:
        if (visible) return TrayVisibilityTransition::CompleteRestore;
        return timedOut ? TrayVisibilityTransition::RestoreTimedOut
                        : TrayVisibilityTransition::Wait;
    case TrayVisibilityState::Stored:
        return visible ? TrayVisibilityTransition::RemoveExternallyShown
                       : TrayVisibilityTransition::Wait;
    }
    return TrayVisibilityTransition::Wait;
}
}
