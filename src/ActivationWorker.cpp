#include "ActivationWorker.h"
#include "Diagnostics.h"
#include <chrono>
#include <format>
#include <limits>

namespace alttabc
{
namespace
{
constexpr ULONGLONG kAdmissionIdle = std::numeric_limits<ULONGLONG>::max() - 1;
constexpr ULONGLONG kAdmissionTerminal = std::numeric_limits<ULONGLONG>::max();

ForegroundActivationStatus FinalStatus(const ForegroundRequestResult& result,
                                       const WindowToken& token) noexcept
{
    if (result.status == ForegroundActivationStatus::DetachFailed ||
        result.status == ForegroundActivationStatus::InvalidTarget ||
        result.status == ForegroundActivationStatus::IdentityMismatch ||
        result.status == ForegroundActivationStatus::ExecutionFailed)
        return result.status;
    return result.observation.Presents(token)
               ? ForegroundActivationStatus::Success
               : ForegroundActivationStatus::Pending;
}

bool IsTerminalDetach(const ForegroundRequestResult& result) noexcept
{
    return result.status == ForegroundActivationStatus::DetachFailed ||
           (result.attachedInput && !result.detachedInput);
}
}

struct ActivationAdmissionView::Storage
{
    std::atomic<ULONGLONG> encoded{ kAdmissionTerminal };
};

ActivationAdmissionView::ActivationAdmissionView() : storage_(std::make_shared<Storage>()) {}

ActivationAdmissionSnapshot ActivationAdmissionView::Load() const noexcept
{
    if (!storage_) return {};
    const ULONGLONG encoded = storage_->encoded.load(std::memory_order_acquire);
    if (encoded == kAdmissionIdle) return { ActivationAdmissionState::Idle, 0 };
    if (encoded == kAdmissionTerminal) return { ActivationAdmissionState::Terminal, 0 };
    return { ActivationAdmissionState::Busy, encoded };
}

void ActivationAdmissionView::PublishIdle() const noexcept
{
    storage_->encoded.store(kAdmissionIdle, std::memory_order_release);
}

void ActivationAdmissionView::PublishBusy(ULONGLONG startedAt) const noexcept
{
    if (startedAt >= kAdmissionIdle) startedAt = kAdmissionIdle - 1;
    storage_->encoded.store(startedAt, std::memory_order_release);
}

void ActivationAdmissionView::PublishTerminal() const noexcept
{
    storage_->encoded.store(kAdmissionTerminal, std::memory_order_release);
}

struct ActivationWorker::State
{
    struct ActiveRequest
    {
        ActivationRequest value;
        bool allowFurtherAttempts{ true };
    };

    State(ExecuteFunction executeFunction, ObserveFunction observeFunction,
          ValidateFunction validateFunction, ActivationAdmissionView admissionView,
          HWND target, UINT message)
        : execute(executeFunction), observe(observeFunction), validate(validateFunction),
          admission(std::move(admissionView)), completionTarget(target),
          completionMessage(message) {}

    ExecuteFunction execute{};
    ObserveFunction observe{};
    ValidateFunction validate{};
    ActivationAdmissionView admission;
    HWND completionTarget{};
    UINT completionMessage{};
    std::mutex mutex;
    std::condition_variable changed;
    bool stopping{};
    std::optional<ActiveRequest> activeRequest;
};

ActivationWorker::ActivationWorker(ExecuteFunction execute, ObserveFunction observe,
                                   ValidateFunction validate)
    : execute_(execute), observe_(observe), validate_(validate) {}

ActivationWorker::~ActivationWorker()
{
    StopForProcessExit();
}

bool ActivationWorker::Start(HWND completionTarget, UINT completionMessage)
{
    if (state_)
        return admission_.Load().state != ActivationAdmissionState::Terminal;
    if (stopped_ || !execute_ || !observe_ || !validate_ ||
        !completionTarget || !completionMessage) {
        admission_.PublishTerminal();
        return false;
    }
    auto state = std::make_shared<State>(execute_, observe_, validate_, admission_,
                                         completionTarget, completionMessage);
    auto retained = std::make_unique<std::shared_ptr<State>>(state);
    UniqueHandle thread(CreateThread(nullptr, 0, ThreadMain, retained.get(), 0, nullptr));
    if (!thread) {
        admission_.PublishTerminal();
        return false;
    }
    retained.release();
    state_ = std::move(state);
    thread_ = std::move(thread);
    admission_.PublishIdle();
    return true;
}

ActivationSubmitResult ActivationWorker::TrySubmit(ActivationRequest request)
{
    const auto state = state_;
    if (!state) return {};
    ActivationSubmitResult result;
    {
        std::lock_guard lock(state->mutex);
        if (state->stopping || state->admission.Load().state ==
                                   ActivationAdmissionState::Terminal)
            return result;
        const auto admission = state->admission.Load();
        if (admission.state == ActivationAdmissionState::Busy) {
            result.status = ActivationSubmitStatus::Busy;
            result.blockingStartedAt = admission.startedAt;
            return result;
        }
        const ULONGLONG startedAt = request.startedAt;
        state->activeRequest.emplace(State::ActiveRequest{ std::move(request), true });
        state->admission.PublishBusy(startedAt);
        result.status = ActivationSubmitStatus::Accepted;
        const auto& token = state->activeRequest->value.token;
        Diagnostics::Log(L"activation-queued", std::format(
            L"hwnd={:#x} incarnation={} pid={} start={} deadline={}",
            reinterpret_cast<std::uintptr_t>(token.hwnd), token.incarnation,
            token.processId, startedAt, startedAt + kActivationDeadlineMs));
    }
    state->changed.notify_one();
    return result;
}

bool ActivationWorker::StopFurtherAttempts()
{
    const auto state = state_;
    if (!state) return false;
    bool stopped = false;
    {
        std::lock_guard lock(state->mutex);
        if (state->activeRequest) {
            state->activeRequest->allowFurtherAttempts = false;
            stopped = true;
        }
    }
    if (stopped) state->changed.notify_one();
    return stopped;
}

void ActivationWorker::BeginProcessExit()
{
    stopped_ = true;
    admission_.PublishTerminal();
    const auto state = state_;
    if (!state) return;
    {
        std::lock_guard lock(state->mutex);
        state->stopping = true;
        state->completionTarget = nullptr;
        state->completionMessage = 0;
        if (state->activeRequest)
            state->activeRequest->allowFurtherAttempts = false;
        state->admission.PublishTerminal();
    }
    state->changed.notify_one();
}

bool ActivationWorker::StopForProcessExit(DWORD timeoutMs)
{
    BeginProcessExit();
    const auto state = state_;
    if (!state) {
        thread_.reset();
        return true;
    }
    const DWORD wait = thread_ ? WaitForSingleObject(thread_.get(), timeoutMs) : WAIT_OBJECT_0;
    thread_.reset();
    state_.reset();
    return wait == WAIT_OBJECT_0;
}

std::unique_ptr<ActivationCompletion> ActivationWorker::TakeCompletion(
    LPARAM payload) noexcept
{
    return std::unique_ptr<ActivationCompletion>(
        reinterpret_cast<ActivationCompletion*>(payload));
}

DWORD WINAPI ActivationWorker::ThreadMain(void* context)
{
    std::unique_ptr<std::shared_ptr<State>> retained(
        static_cast<std::shared_ptr<State>*>(context));
    Run(*retained);
    return 0;
}

std::unique_ptr<ActivationCompletion> ActivationWorker::CompleteRequest(
    const std::shared_ptr<State>& state, const ActivationRequest& request,
    bool executeInitialAttempt, bool& terminal)
{
    auto completion = std::make_unique<ActivationCompletion>();
    completion->token = request.token;
    completion->startedAt = request.startedAt;
    if (!executeInitialAttempt) {
        completion->completedAt = GetTickCount64();
        return completion;
    }
    try {
        completion->initialResult = state->execute(request.token);
    } catch (...) {
        completion->initialResult.status = ForegroundActivationStatus::ExecutionFailed;
    }
    completion->status = FinalStatus(completion->initialResult, request.token);
    completion->observation = completion->initialResult.observation;
    terminal = IsTerminalDetach(completion->initialResult);

    if (!terminal && completion->status == ForegroundActivationStatus::Pending) {
        bool mayRetry = false;
        {
            std::unique_lock lock(state->mutex);
            if (state->stopping) return nullptr;
            const ULONGLONG now = GetTickCount64();
            const ULONGLONG elapsed = now - request.startedAt;
            if (state->activeRequest->allowFurtherAttempts && elapsed < kActivationRetryAtMs) {
                const auto remaining = std::chrono::milliseconds(kActivationRetryAtMs - elapsed);
                state->changed.wait_until(lock,
                    std::chrono::steady_clock::now() + remaining, [&] {
                        return state->stopping ||
                               !state->activeRequest->allowFurtherAttempts;
                    });
            }
            if (state->stopping) return nullptr;
            mayRetry = state->activeRequest->allowFurtherAttempts;
        }

        if (mayRetry) {
            TargetPresentation deadlineObservation{};
            try {
                deadlineObservation = state->observe(request.token);
            } catch (...) {
                completion->status = ForegroundActivationStatus::ExecutionFailed;
            }
            completion->observation = deadlineObservation;
            if (deadlineObservation.Presents(request.token)) {
                completion->status = ForegroundActivationStatus::Success;
            } else if (completion->status != ForegroundActivationStatus::ExecutionFailed) {
                bool identityMatches = false;
                bool identityCheckFailed = false;
                try {
                    identityMatches = state->validate(request.token);
                } catch (...) {
                    identityCheckFailed = true;
                    completion->status = ForegroundActivationStatus::ExecutionFailed;
                }
                const bool sourceStable =
                    deadlineObservation.foreground ==
                    completion->initialResult.observation.foreground;
                if (!identityCheckFailed && !identityMatches) {
                    completion->status = ForegroundActivationStatus::IdentityMismatch;
                } else if (!identityCheckFailed && sourceStable) {
                    bool retryClaimed = false;
                    {
                        std::lock_guard lock(state->mutex);
                        if (state->stopping) return nullptr;
                        const bool withinGiveUp =
                            GetTickCount64() - request.startedAt < kActivationDeadlineMs;
                        if (state->activeRequest &&
                            state->activeRequest->allowFurtherAttempts && withinGiveUp) {
                            // This lock acquisition is the retry's start boundary. A
                            // Controller stop observed before it prevents the retry;
                            // one observed after it cannot interrupt a Win32 call.
                            state->activeRequest->allowFurtherAttempts = false;
                            retryClaimed = true;
                        }
                    }
                    if (!retryClaimed) {
                        completion->completedAt = GetTickCount64();
                        return completion;
                    }
                    ForegroundRequestResult retry;
                    try {
                        retry = state->execute(request.token);
                    } catch (...) {
                        retry.status = ForegroundActivationStatus::ExecutionFailed;
                    }
                    completion->retryResult = retry;
                    completion->status = FinalStatus(retry, request.token);
                    completion->observation = retry.observation;
                    terminal = IsTerminalDetach(retry);
                }
            }
        }
    }
    completion->completedAt = GetTickCount64();
    return completion;
}

bool ActivationWorker::PublishCompletion(
    const std::shared_ptr<State>& state,
    std::unique_ptr<ActivationCompletion> completion, bool terminal)
{
    bool posted = false;
    {
        std::lock_guard lock(state->mutex);
        if (state->stopping) return false;
        state->activeRequest.reset();
        // Publish the actual state before waking the Controller. A notification
        // may be consumed immediately, or after another request has started.
        if (terminal) state->admission.PublishTerminal();
        else state->admission.PublishIdle();
        if (state->completionTarget && state->completionMessage) {
            posted = PostMessageW(state->completionTarget, state->completionMessage, 0,
                                  reinterpret_cast<LPARAM>(completion.get())) != FALSE;
        }
        if (!posted) state->admission.PublishTerminal();
    }
    if (posted) completion.release();
    return posted && !terminal;
}

void ActivationWorker::Run(const std::shared_ptr<State>& state)
{
    // AttachThreadInput requires both threads to own message queues. Create the
    // worker queue once before it can accept an activation request.
    MSG message{};
    PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

    for (;;) {
        ActivationRequest request;
        bool executeInitialAttempt{};
        {
            std::unique_lock lock(state->mutex);
            state->changed.wait(lock, [&] {
                return state->stopping || state->activeRequest.has_value();
            });
            if (state->stopping) return;
            request = state->activeRequest->value;
            // Reading this permission while holding the same mutex used by
            // StopFurtherAttempts is the initial attempt's start boundary.
            executeInitialAttempt = state->activeRequest->allowFurtherAttempts;
        }

        bool terminal = false;
        auto completion = CompleteRequest(state, request, executeInitialAttempt, terminal);
        if (completion) {
            Diagnostics::Log(L"activation-complete", std::format(
                L"hwnd={:#x} incarnation={} status={} observed={:#x} iconic={} workerStart={} completedAt={}",
                reinterpret_cast<std::uintptr_t>(completion->token.hwnd),
                completion->token.incarnation, static_cast<int>(completion->status),
                reinterpret_cast<std::uintptr_t>(completion->observation.foreground),
                completion->observation.targetIconic, completion->startedAt,
                completion->completedAt));
        }
        if (!completion || !PublishCompletion(state, std::move(completion), terminal)) return;
    }
}
}
