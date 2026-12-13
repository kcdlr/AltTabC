#include "ForegroundActivation.h"
#include "ProcessIdentity.h"

namespace alttabc
{
bool ForegroundActivation::MatchesLiveIdentity(const WindowToken& token)
{
    if (!token.hwnd || !IsWindow(token.hwnd)) return false;
    DWORD processId{};
    const DWORD threadId = GetWindowThreadProcessId(token.hwnd, &processId);
    if (processId != token.processId || threadId != token.threadId) return false;
    if (token.processCreationTime) {
        const auto liveCreationTime = QueryProcessCreationTime(processId);
        if (!liveCreationTime ||
            CompareFileTime(&*token.processCreationTime, &*liveCreationTime) != 0) return false;
    }
    return true;
}

TargetPresentation ForegroundActivation::ObserveTarget(const WindowToken& token) noexcept
{
    return { GetForegroundWindow(), token.hwnd && IsIconic(token.hwnd) != FALSE };
}

ForegroundRequestResult ForegroundActivation::ExecuteOnce(const WindowToken& token)
{
    ForegroundRequestResult result;
    const ULONGLONG started = GetTickCount64();
    ULONGLONG phase = started;
    const auto finish = [&](ForegroundActivationStatus status) {
        result.status = status;
        result.totalMs = GetTickCount64() - started;
        return result;
    };

    if (!token.hwnd || !IsWindow(token.hwnd))
        return finish(ForegroundActivationStatus::InvalidTarget);
    if (!MatchesLiveIdentity(token))
        return finish(ForegroundActivationStatus::IdentityMismatch);

    result.restoreAttempted = IsIconic(token.hwnd) != FALSE;
    if (result.restoreAttempted)
        (void)ShowWindow(token.hwnd, SW_RESTORE);
    ULONGLONG now = GetTickCount64();
    result.restoreMs = now - phase;
    phase = now;

    if (!MatchesLiveIdentity(token)) {
        result.observation = ObserveTarget(token);
        return finish(ForegroundActivationStatus::IdentityMismatch);
    }

    const TargetPresentation afterRestore = ObserveTarget(token);
    const HWND source = afterRestore.foreground;
    if (afterRestore.Presents(token)) {
        result.observation = afterRestore;
        return finish(ForegroundActivationStatus::Success);
    }

    const DWORD foregroundThread = source ? GetWindowThreadProcessId(source, nullptr) : 0;
    const DWORD currentThread = GetCurrentThreadId();
    result.attachAttempted = foregroundThread && foregroundThread != currentThread;
    if (result.attachAttempted)
        result.attachedInput = AttachThreadInput(currentThread, foregroundThread, TRUE) != FALSE;
    now = GetTickCount64();
    result.attachMs = now - phase;
    phase = now;

    const bool identityMatchesAfterAttach = MatchesLiveIdentity(token);
    if (identityMatchesAfterAttach &&
        (!result.attachAttempted || result.attachedInput))
        result.broughtToTop = BringWindowToTop(token.hwnd) != FALSE;
    now = GetTickCount64();
    result.bringMs = now - phase;
    phase = now;

    const bool identityMatchesBeforeRequest =
        identityMatchesAfterAttach && MatchesLiveIdentity(token);
    if (identityMatchesBeforeRequest)
        result.apiAccepted = SetForegroundWindow(token.hwnd) != FALSE;
    now = GetTickCount64();
    result.foregroundMs = now - phase;
    phase = now;

    if (result.attachedInput)
        result.detachedInput = AttachThreadInput(currentThread, foregroundThread, FALSE) != FALSE;
    now = GetTickCount64();
    result.detachMs = now - phase;
    result.observation = ObserveTarget(token);

    if (result.attachedInput && !result.detachedInput)
        return finish(ForegroundActivationStatus::DetachFailed);
    if (!identityMatchesAfterAttach || !identityMatchesBeforeRequest ||
        !MatchesLiveIdentity(token))
        return finish(ForegroundActivationStatus::IdentityMismatch);
    return finish(result.observation.Presents(token)
                      ? ForegroundActivationStatus::Success
                      : ForegroundActivationStatus::Pending);
}
}
