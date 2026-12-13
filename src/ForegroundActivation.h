#pragma once
#include "CoreTypes.h"

namespace alttabc
{
enum class ForegroundActivationStatus
{
    Success,
    Pending,
    InvalidTarget,
    IdentityMismatch,
    ExecutionFailed,
    DetachFailed,
};

struct TargetPresentation
{
    HWND foreground{};
    bool targetIconic{};

    [[nodiscard]] bool Presents(const WindowToken& token) const noexcept
    {
        return token.hwnd && foreground == token.hwnd && !targetIconic;
    }
};

// The result of one foreground-activation API sequence. Retry policy belongs
// to ActivationWorker, so this type intentionally contains no retry state.
struct ForegroundRequestResult
{
    ForegroundActivationStatus status{ ForegroundActivationStatus::Pending };
    TargetPresentation observation;
    bool restoreAttempted{};
    bool attachAttempted{};
    bool attachedInput{};
    bool detachedInput{};
    bool broughtToTop{};
    bool apiAccepted{};
    ULONGLONG restoreMs{};
    ULONGLONG attachMs{};
    ULONGLONG bringMs{};
    ULONGLONG foregroundMs{};
    ULONGLONG detachMs{};
    ULONGLONG totalMs{};
};

class ForegroundActivation
{
public:
    [[nodiscard]] static bool MatchesLiveIdentity(const WindowToken& token);
    [[nodiscard]] static TargetPresentation ObserveTarget(
        const WindowToken& token) noexcept;
    static ForegroundRequestResult ExecuteOnce(const WindowToken& token);
};
}
