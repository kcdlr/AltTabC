#pragma once
#include "ForegroundActivation.h"
#include "UniqueHandles.h"
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>

namespace alttabc
{
constexpr ULONGLONG kActivationRetryAtMs = 250;
constexpr ULONGLONG kActivationDeadlineMs = 500;

struct ActivationRequest
{
    WindowToken token;
    ULONGLONG startedAt{};
};

struct ActivationCompletion
{
    WindowToken token;
    ForegroundRequestResult initialResult;
    std::optional<ForegroundRequestResult> retryResult;
    ForegroundActivationStatus status{ ForegroundActivationStatus::Pending };
    TargetPresentation observation;
    ULONGLONG startedAt{};
    ULONGLONG completedAt{};
};

enum class ActivationAdmissionState
{
    Idle,
    Busy,
    Terminal,
};

struct ActivationAdmissionSnapshot
{
    ActivationAdmissionState state{ ActivationAdmissionState::Terminal };
    ULONGLONG startedAt{};
};

// A copyable, lock-free read view for the low-level input hook. The encoded
// value is one atomic fact, so state and Busy start time cannot disagree.
class ActivationAdmissionView
{
public:
    ActivationAdmissionView();
    [[nodiscard]] ActivationAdmissionSnapshot Load() const noexcept;

private:
    struct Storage;
    void PublishIdle() const noexcept;
    void PublishBusy(ULONGLONG startedAt) const noexcept;
    void PublishTerminal() const noexcept;

    std::shared_ptr<Storage> storage_;
    friend class ActivationWorker;
};

enum class ActivationSubmitStatus
{
    Accepted,
    Busy,
    Terminal,
};

struct ActivationSubmitResult
{
    ActivationSubmitStatus status{ ActivationSubmitStatus::Terminal };
    ULONGLONG blockingStartedAt{};

    [[nodiscard]] bool Accepted() const noexcept
    {
        return status == ActivationSubmitStatus::Accepted;
    }
};

class ActivationWorker
{
public:
    using ExecuteFunction = ForegroundRequestResult (*)(const WindowToken&);
    using ObserveFunction = TargetPresentation (*)(const WindowToken&);
    using ValidateFunction = bool (*)(const WindowToken&);

    explicit ActivationWorker(
        ExecuteFunction execute = &ForegroundActivation::ExecuteOnce,
        ObserveFunction observe = &ForegroundActivation::ObserveTarget,
        ValidateFunction validate = &ForegroundActivation::MatchesLiveIdentity);
    ~ActivationWorker();
    ActivationWorker(const ActivationWorker&) = delete;
    ActivationWorker& operator=(const ActivationWorker&) = delete;

    bool Start(HWND completionTarget, UINT completionMessage);
    ActivationSubmitResult TrySubmit(ActivationRequest request);
    bool StopFurtherAttempts();
    [[nodiscard]] ActivationAdmissionView Admission() const noexcept { return admission_; }

    void BeginProcessExit();
    bool StopForProcessExit(DWORD timeoutMs = 200);

    [[nodiscard]] static std::unique_ptr<ActivationCompletion>
        TakeCompletion(LPARAM payload) noexcept;

private:
    struct State;
    static DWORD WINAPI ThreadMain(void* context);
    static std::unique_ptr<ActivationCompletion> CompleteRequest(
        const std::shared_ptr<State>& state, const ActivationRequest& request,
        bool executeInitialAttempt, bool& terminal);
    static bool PublishCompletion(const std::shared_ptr<State>& state,
                                  std::unique_ptr<ActivationCompletion> completion,
                                  bool terminal);
    static void Run(const std::shared_ptr<State>& state);

    ExecuteFunction execute_{};
    ObserveFunction observe_{};
    ValidateFunction validate_{};
    ActivationAdmissionView admission_;
    std::shared_ptr<State> state_;
    UniqueHandle thread_;
    bool stopped_{};
};
}
