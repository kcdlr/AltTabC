#pragma once
#include "CoreTypes.h"
#include "EventTime.h"

namespace alttabc
{
enum class ActivationObservation { NoRequest, Unrelated, Succeeded, Expired };

class PendingActivation
{
public:
    void Begin(const WindowToken& token, ForegroundStamp started, ULONGLONG timeoutMs)
    {
        token_ = token;
        startedAt_ = started.occurredAt;
        deadline_ = started.occurredAt + timeoutMs;
    }

    ActivationObservation Observe(const WindowToken& token, ForegroundStamp observation)
    {
        if (!token_) return ActivationObservation::NoRequest;
        if (observation.occurredAt >= deadline_) {
            token_.reset();
            return ActivationObservation::Expired;
        }
        if (*token_ != token || !FingerprintsCompatible(*token_, token))
            return ActivationObservation::Unrelated;
        token_.reset();
        return ActivationObservation::Succeeded;
    }

    bool Cancel() noexcept { const bool had = token_.has_value(); token_.reset(); return had; }
    [[nodiscard]] const std::optional<WindowToken>& Token() const noexcept { return token_; }
    [[nodiscard]] ULONGLONG StartedAt() const noexcept { return startedAt_; }
    [[nodiscard]] ULONGLONG Deadline() const noexcept { return deadline_; }

private:
    std::optional<WindowToken> token_;
    ULONGLONG startedAt_{};
    ULONGLONG deadline_{};
};
}
