#pragma once
#include "ActivationWorker.h"

#include <cstdint>
#include <optional>

namespace alttabc
{
constexpr ULONGLONG kActivationWorkerRecoveryMs = 2000;
constexpr ULONGLONG kAutomaticRecoveryCooldownMs = 30000;

enum class ActivationWatchdogAction
{
    Wait,
    Clear,
    Recover,
};

[[nodiscard]] constexpr ActivationWatchdogAction EvaluateActivationWatchdog(
    const ActivationAdmissionSnapshot& admission, ULONGLONG now) noexcept
{
    if (admission.state != ActivationAdmissionState::Busy)
        return ActivationWatchdogAction::Clear;
    return now - admission.startedAt >= kActivationWorkerRecoveryMs
               ? ActivationWatchdogAction::Recover
               : ActivationWatchdogAction::Wait;
}

[[nodiscard]] constexpr bool AutomaticRecoveryAllowed(
    std::optional<ULONGLONG> lastRecoveryAt, ULONGLONG now) noexcept
{
    return !lastRecoveryAt || now - *lastRecoveryAt >= kAutomaticRecoveryCooldownMs;
}
}
