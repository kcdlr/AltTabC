#include <stdexcept>
#include <string>
#include <vector>

#define ForegroundActivation ForegroundActivationUnderTest
#include "../src/ForegroundActivation.h"

namespace foreground_test
{
struct Desktop
{
    HWND source{ reinterpret_cast<HWND>(1) };
    HWND target{ reinterpret_cast<HWND>(2) };
    HWND foreground{ source };
    DWORD sourcePid{ 11 };
    DWORD targetPid{ 22 };
    DWORD sourceTid{ 10 };
    DWORD targetTid{ 20 };
    bool attachAllowed{ true };
    bool detachAllowed{ true };
    bool iconic{};
    bool restoreCompletes{ true };
    bool acceptWithoutActivation{};
    bool activateWithoutSource{};
    bool suppressActivation{};
    bool invalidateTargetOnRestore{};
    bool invalidateTargetOnAttach{};
    bool invalidateTargetOnBring{};
    bool attached{};
    bool broughtWhileAttached{};
    unsigned probeCalls{};
    unsigned bringCalls{};
    unsigned foregroundCalls{};
    unsigned detachCalls{};
    ULONGLONG tick{};
    std::vector<std::string> calls;
};
Desktop desktop;

BOOL WINAPI IsWindow(HWND hwnd) { return hwnd == desktop.source || hwnd == desktop.target; }
BOOL WINAPI IsIconic(HWND hwnd) { return hwnd == desktop.target && desktop.iconic; }
BOOL WINAPI ShowWindow(HWND, int)
{
    desktop.calls.push_back("restore");
    if (desktop.restoreCompletes) desktop.iconic = false;
    if (desktop.invalidateTargetOnRestore) ++desktop.targetPid;
    return TRUE;
}
HWND WINAPI GetForegroundWindow() { return desktop.foreground; }
DWORD WINAPI GetWindowThreadProcessId(HWND hwnd, LPDWORD processId)
{
    const bool target = hwnd == desktop.target;
    if (processId) *processId = target ? desktop.targetPid : desktop.sourcePid;
    return target ? desktop.targetTid : desktop.sourceTid;
}
DWORD WINAPI GetCurrentThreadId() { return 30; }
ULONGLONG WINAPI GetTickCount64() { return ++desktop.tick; }
HANDLE WINAPI OpenProcess(DWORD, BOOL, DWORD) { return nullptr; }
BOOL WINAPI GetProcessTimes(HANDLE, LPFILETIME, LPFILETIME, LPFILETIME, LPFILETIME)
{
    return FALSE;
}
BOOL WINAPI CloseHandle(HANDLE) { return TRUE; }
BOOL WINAPI AttachThreadInput(DWORD, DWORD, BOOL attach)
{
    if (attach) {
        desktop.calls.push_back("attach");
        if (!desktop.attachAllowed) return FALSE;
        desktop.attached = true;
        if (desktop.invalidateTargetOnAttach) ++desktop.targetPid;
        return TRUE;
    }
    desktop.calls.push_back("detach");
    ++desktop.detachCalls;
    if (!desktop.detachAllowed) return FALSE;
    desktop.attached = false;
    return TRUE;
}
LRESULT WINAPI SendMessageTimeoutW(HWND, UINT, WPARAM, LPARAM, UINT, UINT, PDWORD_PTR)
{
    ++desktop.probeCalls;
    desktop.calls.push_back("probe");
    return 0;
}
BOOL WINAPI BringWindowToTop(HWND)
{
    desktop.calls.push_back("bring");
    ++desktop.bringCalls;
    desktop.broughtWhileAttached = desktop.attached;
    if (desktop.invalidateTargetOnBring) ++desktop.targetPid;
    return TRUE;
}
BOOL WINAPI SetForegroundWindow(HWND hwnd)
{
    desktop.calls.push_back("foreground");
    ++desktop.foregroundCalls;
    if (desktop.acceptWithoutActivation || desktop.suppressActivation) return TRUE;
    if ((desktop.attached && desktop.broughtWhileAttached) ||
        (!desktop.source && desktop.activateWithoutSource))
        desktop.foreground = hwnd;
    return TRUE;
}
void Check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
alttabc::WindowToken TargetToken()
{
    return { desktop.target, 1, desktop.targetPid, desktop.targetTid, std::nullopt };
}
}

#define IsWindow foreground_test::IsWindow
#define IsIconic foreground_test::IsIconic
#define ShowWindow foreground_test::ShowWindow
#define GetForegroundWindow foreground_test::GetForegroundWindow
#define GetWindowThreadProcessId foreground_test::GetWindowThreadProcessId
#define GetCurrentThreadId foreground_test::GetCurrentThreadId
#define GetTickCount64 foreground_test::GetTickCount64
#define OpenProcess foreground_test::OpenProcess
#define GetProcessTimes foreground_test::GetProcessTimes
#define CloseHandle foreground_test::CloseHandle
#define AttachThreadInput foreground_test::AttachThreadInput
#define SendMessageTimeoutW foreground_test::SendMessageTimeoutW
#define BringWindowToTop foreground_test::BringWindowToTop
#define SetForegroundWindow foreground_test::SetForegroundWindow
#include "../src/ForegroundActivation.cpp"
#undef IsWindow
#undef IsIconic
#undef ShowWindow
#undef GetForegroundWindow
#undef GetWindowThreadProcessId
#undef GetCurrentThreadId
#undef GetTickCount64
#undef OpenProcess
#undef GetProcessTimes
#undef CloseHandle
#undef AttachThreadInput
#undef SendMessageTimeoutW
#undef BringWindowToTop
#undef SetForegroundWindow
#undef ForegroundActivation

void RunForegroundActivationTests()
{
    using namespace foreground_test;
    using alttabc::ForegroundActivationStatus;
    using alttabc::ForegroundActivationUnderTest;

    desktop = {};
    auto result = ForegroundActivationUnderTest::ExecuteOnce(TargetToken());
    Check(result.status == ForegroundActivationStatus::Success &&
          result.observation.Presents(TargetToken()),
          "attached Bring sequence did not activate the target");
    Check(result.attachedInput && result.detachedInput && !desktop.attached &&
          desktop.detachCalls == 1,
          "successful input attachment was not detached exactly once");
    Check(desktop.probeCalls == 0 &&
          desktop.calls == std::vector<std::string>{
              "attach", "bring", "foreground", "detach" },
          "one activation attempt probed responsiveness or changed API order");

    desktop = {};
    desktop.acceptWithoutActivation = true;
    result = ForegroundActivationUnderTest::ExecuteOnce(TargetToken());
    Check(result.apiAccepted && result.status == ForegroundActivationStatus::Pending &&
          desktop.foregroundCalls == 1,
          "API acceptance without observed foreground was reported as success");

    desktop = {};
    desktop.suppressActivation = true;
    result = ForegroundActivationUnderTest::ExecuteOnce(TargetToken());
    Check(result.status == ForegroundActivationStatus::Pending &&
          desktop.foregroundCalls == 1 && desktop.detachCalls == 1,
          "ExecuteOnce retried or failed to detach after a pending attempt");

    desktop = {};
    desktop.attachAllowed = false;
    result = ForegroundActivationUnderTest::ExecuteOnce(TargetToken());
    Check(result.attachAttempted && !result.attachedInput && desktop.detachCalls == 0 &&
          desktop.bringCalls == 0 && desktop.foregroundCalls == 1,
          "failed attachment reached Bring or skipped SetForegroundWindow");

    desktop = {};
    desktop.detachAllowed = false;
    result = ForegroundActivationUnderTest::ExecuteOnce(TargetToken());
    Check(result.status == ForegroundActivationStatus::DetachFailed &&
          result.attachedInput && !result.detachedInput && desktop.detachCalls == 1,
          "failed detach was not reported exactly once");

    desktop = {};
    desktop.invalidateTargetOnAttach = true;
    const auto invalidatedDuringAttach = TargetToken();
    result = ForegroundActivationUnderTest::ExecuteOnce(invalidatedDuringAttach);
    Check(result.status == ForegroundActivationStatus::IdentityMismatch &&
          desktop.bringCalls == 0 && desktop.foregroundCalls == 0 &&
          desktop.detachCalls == 1,
          "identity change while attached reached a target API or skipped detach");

    desktop = {};
    desktop.invalidateTargetOnBring = true;
    const auto invalidatedToken = TargetToken();
    result = ForegroundActivationUnderTest::ExecuteOnce(invalidatedToken);
    Check(result.status == ForegroundActivationStatus::IdentityMismatch &&
          desktop.foregroundCalls == 0 && desktop.detachCalls == 1,
          "identity change after attach reached SetForegroundWindow or skipped detach");

    desktop = {};
    desktop.iconic = true;
    result = ForegroundActivationUnderTest::ExecuteOnce(TargetToken());
    Check(result.restoreAttempted && result.status == ForegroundActivationStatus::Success &&
          result.observation.Presents(TargetToken()) &&
          desktop.calls == std::vector<std::string>{
              "restore", "attach", "bring", "foreground", "detach" },
          "minimized target was not synchronously restored before activation");

    desktop = {};
    desktop.iconic = true;
    desktop.restoreCompletes = false;
    result = ForegroundActivationUnderTest::ExecuteOnce(TargetToken());
    Check(result.restoreAttempted && result.status == ForegroundActivationStatus::Pending &&
          result.observation.foreground == desktop.target &&
          result.observation.targetIconic,
          "foreground equality reported success while the target remained minimized");

    desktop = {};
    desktop.iconic = true;
    desktop.invalidateTargetOnRestore = true;
    const auto invalidatedDuringRestore = TargetToken();
    result = ForegroundActivationUnderTest::ExecuteOnce(invalidatedDuringRestore);
    Check(result.status == ForegroundActivationStatus::IdentityMismatch &&
          desktop.calls == std::vector<std::string>{ "restore" },
          "identity change during restore reached the foreground API sequence");

    desktop = {};
    desktop.foreground = desktop.target;
    result = ForegroundActivationUnderTest::ExecuteOnce(TargetToken());
    Check(result.status == ForegroundActivationStatus::Success && desktop.calls.empty(),
          "an already-foreground target reached foreground APIs");

    desktop = {};
    desktop.foreground = nullptr;
    desktop.source = nullptr;
    desktop.activateWithoutSource = true;
    result = ForegroundActivationUnderTest::ExecuteOnce(TargetToken());
    Check(result.status == ForegroundActivationStatus::Success &&
          !result.attachAttempted && desktop.bringCalls == 1,
          "missing foreground incorrectly prevented activation");

    desktop = {};
    auto wrongIdentity = TargetToken();
    ++wrongIdentity.processId;
    result = ForegroundActivationUnderTest::ExecuteOnce(wrongIdentity);
    Check(result.status == ForegroundActivationStatus::IdentityMismatch &&
          desktop.foregroundCalls == 0,
          "mismatched PID reached foreground APIs");

    desktop = {};
    auto unverifiable = TargetToken();
    unverifiable.processCreationTime = FILETIME{ 1, 0 };
    result = ForegroundActivationUnderTest::ExecuteOnce(unverifiable);
    Check(result.status == ForegroundActivationStatus::IdentityMismatch &&
          desktop.foregroundCalls == 0,
          "unverifiable process creation time was accepted");
}
