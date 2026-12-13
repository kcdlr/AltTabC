#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <span>
#include <optional>
#include <string>
#include <string_view>
#include "UniqueHandles.h"

namespace alttabc
{
enum class RestartDisposition
{
    StartNormally,
    WaitForPreviousProcess,
    Invalid
};

struct RestartRequest
{
    RestartDisposition disposition{ RestartDisposition::StartNormally };
    DWORD processId{};
    std::optional<std::wstring> recoveryId;
};

enum class RestartLaunchStatus
{
    Ready,
    Cancelled,
    LaunchFailed,
    ChildExited,
    TimedOut,
};

struct RestartLaunchResult
{
    RestartLaunchStatus status{ RestartLaunchStatus::LaunchFailed };
    DWORD error{};
    DWORD childExitCode{};
    [[nodiscard]] bool Ready() const noexcept { return status == RestartLaunchStatus::Ready; }
};

[[nodiscard]] RestartRequest ParseRestartArguments(
    std::span<const std::wstring_view> arguments) noexcept;
[[nodiscard]] RestartRequest ReadRestartRequest() noexcept;
[[nodiscard]] std::wstring BuildRestartCommandLine(std::wstring_view executablePath,
                                                    DWORD processId,
                                                    std::optional<std::wstring_view> recoveryId = std::nullopt);
[[nodiscard]] std::wstring BuildRestartArguments(
    DWORD processId, std::optional<std::wstring_view> recoveryId = std::nullopt);
[[nodiscard]] bool WaitForPreviousProcess(DWORD processId, DWORD timeoutMs) noexcept;
[[nodiscard]] RestartLaunchResult LaunchSimpleRestart() noexcept;
[[nodiscard]] RestartLaunchResult LaunchRecoveryRestart(
    std::wstring_view recoveryId, bool elevated) noexcept;
[[nodiscard]] UniqueHandle OpenValidatedRecoverySource(
    DWORD processId, bool requireElevatedChild) noexcept;
[[nodiscard]] bool CurrentProcessIsElevated() noexcept;
[[nodiscard]] bool SignalRecoveryReady(std::wstring_view recoveryId) noexcept;
}
