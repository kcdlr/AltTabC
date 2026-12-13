#include "../src/ActivationWorker.h"
#include <atomic>
#include <stdexcept>

namespace
{
enum class ExecutionMode
{
    Success,
    Pending,
    SucceedOnRetry,
    DetachFailure,
};

std::atomic<ExecutionMode> executionMode{};
std::atomic<unsigned> executionCalls{};
std::atomic<unsigned> observationCalls{};
std::atomic<HWND> observedForeground{};
std::atomic<bool> observedTargetIconic{};
std::atomic<bool> identityValid{ true };
std::atomic<bool> blockExecution{};
HANDLE enteredEvent{};
HANDLE releaseEvent{};
HANDLE returnedEvent{};

alttabc::ForegroundRequestResult ExecuteForWorkerTest(const alttabc::WindowToken& token)
{
    const unsigned call = executionCalls.fetch_add(1, std::memory_order_acq_rel) + 1;
    SetEvent(enteredEvent);
    if (blockExecution.load(std::memory_order_acquire))
        WaitForSingleObject(releaseEvent, 5000);

    alttabc::ForegroundRequestResult result;
    switch (executionMode.load(std::memory_order_acquire)) {
    case ExecutionMode::Success:
        result.status = alttabc::ForegroundActivationStatus::Success;
        result.observation = { token.hwnd, false };
        observedForeground.store(token.hwnd, std::memory_order_release);
        observedTargetIconic.store(false, std::memory_order_release);
        break;
    case ExecutionMode::Pending:
        result.status = alttabc::ForegroundActivationStatus::Pending;
        result.observation = {
            observedForeground.load(std::memory_order_acquire),
            observedTargetIconic.load(std::memory_order_acquire) };
        break;
    case ExecutionMode::SucceedOnRetry:
        result.status = call == 1 ? alttabc::ForegroundActivationStatus::Pending
                                  : alttabc::ForegroundActivationStatus::Success;
        result.observation = {
            call == 1 ? observedForeground.load(std::memory_order_acquire) : token.hwnd,
            false };
        if (call > 1) {
            observedForeground.store(token.hwnd, std::memory_order_release);
            observedTargetIconic.store(false, std::memory_order_release);
        }
        break;
    case ExecutionMode::DetachFailure:
        result.status = alttabc::ForegroundActivationStatus::DetachFailed;
        result.observation = {
            observedForeground.load(std::memory_order_acquire),
            observedTargetIconic.load(std::memory_order_acquire) };
        result.attachedInput = true;
        result.detachedInput = false;
        break;
    }
    SetEvent(returnedEvent);
    return result;
}

alttabc::TargetPresentation ObserveForWorkerTest(const alttabc::WindowToken&)
{
    observationCalls.fetch_add(1, std::memory_order_acq_rel);
    return { observedForeground.load(std::memory_order_acquire),
             observedTargetIconic.load(std::memory_order_acquire) };
}

bool ValidateForWorkerTest(const alttabc::WindowToken&)
{
    return identityValid.load(std::memory_order_acquire);
}

void CheckWorker(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

void ResetScenario(ExecutionMode mode, HWND foreground)
{
    executionMode.store(mode, std::memory_order_release);
    executionCalls.store(0, std::memory_order_release);
    observationCalls.store(0, std::memory_order_release);
    observedForeground.store(foreground, std::memory_order_release);
    observedTargetIconic.store(false, std::memory_order_release);
    identityValid.store(true, std::memory_order_release);
    blockExecution.store(false, std::memory_order_release);
    ResetEvent(enteredEvent);
    ResetEvent(releaseEvent);
    ResetEvent(returnedEvent);
}

alttabc::ActivationRequest Request(const alttabc::WindowToken& token)
{
    return { token, GetTickCount64() };
}

std::unique_ptr<alttabc::ActivationCompletion> WaitForCompletion(
    HWND target, DWORD timeoutMs)
{
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    do {
        MSG message{};
        if (PeekMessageW(&message, target, alttabc::WM_APP_ACTIVATION_COMPLETE,
                         alttabc::WM_APP_ACTIVATION_COMPLETE, PM_REMOVE)) {
            CheckWorker(message.wParam == 0 && message.lParam != 0,
                        "completion message did not own a result pointer");
            return alttabc::ActivationWorker::TakeCompletion(message.lParam);
        }
        Sleep(1);
    } while (GetTickCount64() < deadline);
    return nullptr;
}

HWND CreateNotificationWindow()
{
    return CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC",
        L"AltTabC activation worker test", WS_POPUP, 0, 0, 0, 0,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}

bool WaitForAdmission(const alttabc::ActivationAdmissionView& admission,
                      alttabc::ActivationAdmissionState expected, DWORD timeoutMs)
{
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    do {
        if (admission.Load().state == expected) return true;
        Sleep(1);
    } while (GetTickCount64() < deadline);
    return false;
}
}

void RunActivationWorkerTests()
{
    using namespace alttabc;
    enteredEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    releaseEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    returnedEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CheckWorker(enteredEvent && releaseEvent && returnedEvent,
                "worker test synchronization could not be created");
    HWND notificationWindow = CreateNotificationWindow();
    CheckWorker(notificationWindow != nullptr,
                "worker test notification window could not be created");

    const HWND source = reinterpret_cast<HWND>(1);
    const WindowToken token{ reinterpret_cast<HWND>(2), 3, 4, 5, std::nullopt };

    ResetScenario(ExecutionMode::Success, source);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE),
                    "worker did not start");
        CheckWorker(worker.Admission().Load().state == ActivationAdmissionState::Idle,
                    "started worker was not idle");
        const ActivationRequest request = Request(token);
        const auto submit = worker.TrySubmit(request);
        CheckWorker(submit.Accepted(), "idle worker rejected its request");
        CheckWorker(WaitForAdmission(worker.Admission(), ActivationAdmissionState::Idle,
                                     2000),
                    "worker did not publish Idle after execution finished");
        const auto completion = WaitForCompletion(notificationWindow, 2000);
        CheckWorker(completion && completion->token == token &&
                    completion->startedAt == request.startedAt &&
                    completion->status == ForegroundActivationStatus::Success &&
                    completion->observation.Presents(token) &&
                    !completion->retryResult,
                    "completion did not preserve the request and one-attempt result");
        CheckWorker(worker.Admission().Load().state == ActivationAdmissionState::Idle,
                    "consuming a completion changed the idle worker state");
        CheckWorker(worker.StopForProcessExit(200),
                    "idle worker did not stop within its budget");
        CheckWorker(worker.Admission().Load().state == ActivationAdmissionState::Terminal,
                    "stopped worker admission was not terminal");
    }

    ResetScenario(ExecutionMode::Success, source);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(Request(token)).Accepted(),
                    "first same-window request did not start");
        CheckWorker(WaitForAdmission(worker.Admission(), ActivationAdmissionState::Idle,
                                     2000),
                    "first same-window execution did not finish");

        ResetScenario(ExecutionMode::Success, source);
        blockExecution.store(true, std::memory_order_release);
        CheckWorker(worker.TrySubmit(Request(token)).Accepted(),
                    "unconsumed completion prevented a second same-window request");
        CheckWorker(WaitForSingleObject(enteredEvent, 2000) == WAIT_OBJECT_0,
                    "second same-window execution did not enter its blocking call");
        const auto firstCompletion = WaitForCompletion(notificationWindow, 2000);
        CheckWorker(firstCompletion && firstCompletion->token == token &&
                    firstCompletion->status == ForegroundActivationStatus::Success &&
                    worker.Admission().Load().state == ActivationAdmissionState::Busy &&
                    WaitForSingleObject(returnedEvent, 0) == WAIT_TIMEOUT,
                    "consuming the first completion changed the second execution");

        SetEvent(releaseEvent);
        const auto secondCompletion = WaitForCompletion(notificationWindow, 2000);
        CheckWorker(secondCompletion && secondCompletion->token == token &&
                    secondCompletion->status == ForegroundActivationStatus::Success &&
                    worker.Admission().Load().state == ActivationAdmissionState::Idle &&
                    executionCalls.load(std::memory_order_acquire) == 1,
                    "second same-window request did not finish independently");
        CheckWorker(worker.StopForProcessExit(200),
                    "same-window completion worker did not stop");
    }

    ResetScenario(ExecutionMode::Success, source);
    blockExecution.store(true, std::memory_order_release);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE),
                    "blocking worker did not start");
        const ActivationRequest blockingRequest = Request(token);
        CheckWorker(worker.TrySubmit(blockingRequest).Accepted(),
                    "blocking request was rejected");
        CheckWorker(WaitForSingleObject(enteredEvent, 2000) == WAIT_OBJECT_0,
                    "blocking executor was not entered");
        const auto admission = worker.Admission().Load();
        const auto rejected = worker.TrySubmit(Request(token));
        CheckWorker(admission.state == ActivationAdmissionState::Busy &&
                    admission.startedAt == blockingRequest.startedAt &&
                    rejected.status == ActivationSubmitStatus::Busy &&
                    rejected.blockingStartedAt == admission.startedAt,
                    "request, Busy admission, and rejected submission used different clocks");
        SetEvent(releaseEvent);
        CheckWorker(WaitForCompletion(notificationWindow, 2000) != nullptr,
                    "released request did not complete");
        CheckWorker(worker.StopForProcessExit(200),
                    "released worker did not stop");
    }

    ResetScenario(ExecutionMode::Pending, source);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(Request(token)).Accepted(),
                    "cancelable pending request did not start");
        CheckWorker(WaitForSingleObject(returnedEvent, 2000) == WAIT_OBJECT_0,
                    "initial pending attempt did not return");
        CheckWorker(worker.StopFurtherAttempts(),
                    "current pending execution did not accept the stop notification");
        const ULONGLONG stoppedAt = GetTickCount64();
        const auto completion = WaitForCompletion(notificationWindow, 500);
        CheckWorker(completion && !completion->retryResult && executionCalls.load() == 1 &&
                    observationCalls.load() == 0 &&
                    GetTickCount64() - stoppedAt < 200,
                    "Controller stop notification did not promptly suppress retry");
        CheckWorker(!worker.StopFurtherAttempts(),
                    "an idle worker reported stopping a completed execution");
        CheckWorker(worker.StopForProcessExit(200),
                    "notified worker did not stop");
    }

    ResetScenario(ExecutionMode::Pending, source);
    blockExecution.store(true, std::memory_order_release);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(Request(token)).Accepted(),
                    "in-flight stop-notification request did not start");
        CheckWorker(WaitForSingleObject(enteredEvent, 2000) == WAIT_OBJECT_0 &&
                    worker.StopFurtherAttempts(),
                    "in-flight request did not accept its stop notification");
        CheckWorker(WaitForSingleObject(returnedEvent, 30) == WAIT_TIMEOUT,
                    "stop notification claimed to interrupt the synchronous API");
        SetEvent(releaseEvent);
        const auto completion = WaitForCompletion(notificationWindow, 1000);
        CheckWorker(completion && !completion->retryResult &&
                    executionCalls.load() == 1 && observationCalls.load() == 0,
                    "in-flight stop notification allowed a later observation or retry");
        CheckWorker(worker.StopForProcessExit(200),
                    "in-flight-notified worker did not stop");
    }

    ResetScenario(ExecutionMode::Pending, source);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(Request(token)).Accepted(),
                    "deadline-observation request did not start");
        CheckWorker(WaitForSingleObject(returnedEvent, 2000) == WAIT_OBJECT_0,
                    "deadline-observation initial attempt did not return");
        observedForeground.store(token.hwnd, std::memory_order_release);
        const auto completion = WaitForCompletion(notificationWindow, 1000);
        CheckWorker(completion && completion->status == ForegroundActivationStatus::Success &&
                    completion->observation.Presents(token) &&
                    !completion->retryResult && executionCalls.load() == 1 &&
                    observationCalls.load() == 1,
                    "250ms observation did not detect success without retry");
        CheckWorker(worker.StopForProcessExit(200),
                    "deadline-observation worker did not stop");
    }

    ResetScenario(ExecutionMode::Pending, source);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(Request(token)).Accepted(),
                    "minimized-observation request did not start");
        CheckWorker(WaitForSingleObject(returnedEvent, 2000) == WAIT_OBJECT_0,
                    "minimized-observation initial attempt did not return");
        observedForeground.store(token.hwnd, std::memory_order_release);
        observedTargetIconic.store(true, std::memory_order_release);
        const auto completion = WaitForCompletion(notificationWindow, 1000);
        CheckWorker(completion && completion->status == ForegroundActivationStatus::Pending &&
                    completion->observation.foreground == token.hwnd &&
                    completion->observation.targetIconic && !completion->retryResult &&
                    executionCalls.load() == 1 && observationCalls.load() == 1,
                    "250ms observation accepted a minimized foreground target");
        CheckWorker(worker.StopForProcessExit(200),
                    "minimized-observation worker did not stop");
    }

    ResetScenario(ExecutionMode::SucceedOnRetry, source);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(Request(token)).Accepted(),
                    "retry request did not start");
        const auto completion = WaitForCompletion(notificationWindow, 1000);
        CheckWorker(completion && completion->retryResult &&
                    completion->status == ForegroundActivationStatus::Success &&
                    executionCalls.load() == 2 && observationCalls.load() == 1,
                    "stable pending request was not retried exactly once");
        CheckWorker(worker.StopForProcessExit(200), "retry worker did not stop");
    }

    ResetScenario(ExecutionMode::Pending, source);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(Request(token)).Accepted(),
                    "foreground-change request did not start");
        CheckWorker(WaitForSingleObject(returnedEvent, 2000) == WAIT_OBJECT_0,
                    "foreground-change initial attempt did not return");
        observedForeground.store(reinterpret_cast<HWND>(3), std::memory_order_release);
        const auto completion = WaitForCompletion(notificationWindow, 1000);
        CheckWorker(completion && !completion->retryResult && executionCalls.load() == 1 &&
                    observationCalls.load() == 1 &&
                    completion->observation.foreground == reinterpret_cast<HWND>(3),
                    "retry overwrote a newer foreground window");
        CheckWorker(worker.StopForProcessExit(200),
                    "foreground-change worker did not stop");
    }

    ResetScenario(ExecutionMode::Pending, source);
    identityValid.store(false, std::memory_order_release);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(Request(token)).Accepted(),
                    "identity-invalid request did not start");
        const auto completion = WaitForCompletion(notificationWindow, 1000);
        CheckWorker(completion && !completion->retryResult && executionCalls.load() == 1 &&
                    observationCalls.load() == 1 &&
                    completion->status == ForegroundActivationStatus::IdentityMismatch,
                    "invalid identity reached the retry API sequence");
        CheckWorker(worker.StopForProcessExit(200),
                    "identity-invalid worker did not stop");
    }

    ResetScenario(ExecutionMode::Pending, source);
    blockExecution.store(true, std::memory_order_release);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(Request(token)).Accepted(),
                    "slow initial request did not start");
        CheckWorker(WaitForSingleObject(enteredEvent, 2000) == WAIT_OBJECT_0,
                    "slow initial executor was not entered");
        Sleep(525);
        SetEvent(releaseEvent);
        const auto completion = WaitForCompletion(notificationWindow, 1000);
        CheckWorker(completion && !completion->retryResult &&
                    executionCalls.load() == 1 && observationCalls.load() == 1,
                    "an initial API returning after 500ms was retried");
        CheckWorker(worker.StopForProcessExit(200),
                    "slow initial worker did not stop");
    }

    ResetScenario(ExecutionMode::Pending, source);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        const ActivationRequest overdue{
            token, GetTickCount64() - kActivationDeadlineMs - 1 };
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(overdue).Accepted(),
                    "overdue single-clock request did not start");
        const auto completion = WaitForCompletion(notificationWindow, 1000);
        CheckWorker(completion && completion->startedAt == overdue.startedAt &&
                    !completion->retryResult && executionCalls.load() == 1 &&
                    observationCalls.load() == 1,
                    "request start time was not shared by admission and retry policy");
        CheckWorker(worker.StopForProcessExit(200),
                    "overdue single-clock worker did not stop");
    }

    ResetScenario(ExecutionMode::DetachFailure, source);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(Request(token)).Accepted(),
                    "detach-failure request did not start");
        const auto completion = WaitForCompletion(notificationWindow, 1000);
        CheckWorker(completion &&
                    completion->status == ForegroundActivationStatus::DetachFailed &&
                    worker.Admission().Load().state == ActivationAdmissionState::Terminal &&
                    worker.TrySubmit(Request(token)).status ==
                        ActivationSubmitStatus::Terminal,
                    "detach failure left the worker reusable");
        CheckWorker(worker.StopForProcessExit(200),
                    "terminal detach worker did not stop");
    }

    ResetScenario(ExecutionMode::Success, source);
    blockExecution.store(true, std::memory_order_release);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(Request(token)).Accepted(),
                    "notification-failure request did not start");
        CheckWorker(WaitForSingleObject(enteredEvent, 2000) == WAIT_OBJECT_0,
                    "notification-failure executor was not entered");
        DestroyWindow(notificationWindow);
        notificationWindow = nullptr;
        SetEvent(releaseEvent);
        CheckWorker(WaitForAdmission(worker.Admission(),
                                     ActivationAdmissionState::Terminal, 2000) &&
                    worker.TrySubmit(Request(token)).status ==
                        ActivationSubmitStatus::Terminal,
                    "failed completion post left the Worker reusable");
        CheckWorker(worker.StopForProcessExit(200),
                    "notification-failure worker did not stop");
    }
    notificationWindow = CreateNotificationWindow();
    CheckWorker(notificationWindow != nullptr,
                "notification window could not be recreated after post failure");

    ResetScenario(ExecutionMode::Success, source);
    blockExecution.store(true, std::memory_order_release);
    {
        ActivationWorker worker(ExecuteForWorkerTest, ObserveForWorkerTest,
                                ValidateForWorkerTest);
        CheckWorker(worker.Start(notificationWindow, WM_APP_ACTIVATION_COMPLETE) &&
                    worker.TrySubmit(Request(token)).Accepted(),
                    "shutdown-blocked request did not start");
        CheckWorker(WaitForSingleObject(enteredEvent, 2000) == WAIT_OBJECT_0,
                    "shutdown-blocked executor was not entered");
        const ULONGLONG stopStarted = GetTickCount64();
        CheckWorker(!worker.StopForProcessExit(25) &&
                    GetTickCount64() - stopStarted < 500 &&
                    worker.Admission().Load().state == ActivationAdmissionState::Terminal,
                    "blocked Worker did not return from bounded terminal shutdown");
        SetEvent(releaseEvent);
        CheckWorker(WaitForSingleObject(returnedEvent, 2000) == WAIT_OBJECT_0,
                    "released shutdown executor did not return");
        CheckWorker(!WaitForCompletion(notificationWindow, 50),
                    "Worker notified Controller after process shutdown began");
    }

    DestroyWindow(notificationWindow);
    CloseHandle(returnedEvent);
    CloseHandle(releaseEvent);
    CloseHandle(enteredEvent);
    returnedEvent = nullptr;
    releaseEvent = nullptr;
    enteredEvent = nullptr;
}
