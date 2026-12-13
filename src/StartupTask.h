#pragma once
#include <windows.h>
#include <span>
#include <string>
#include <string_view>

namespace alttabc
{
enum class StartupTaskCommand { NotRequested, Query, Install, Remove, RemoveAll, Invalid };
struct StartupTaskRequest
{
    StartupTaskCommand command{ StartupTaskCommand::NotRequested };
    std::wstring requesterSid;
};
enum class StartupTaskState { Missing, Valid, Invalid, Error };
enum class StartupTaskLaunchResult { Started, Cancelled, Failed };
enum class StartupTaskCompletion : WPARAM { Succeeded, Failed };

[[nodiscard]] StartupTaskRequest ParseStartupTaskArguments(
    std::span<const std::wstring_view> arguments);
[[nodiscard]] StartupTaskRequest ReadStartupTaskRequest() noexcept;
[[nodiscard]] int RunStartupTaskMaintenance(const StartupTaskRequest& request) noexcept;
[[nodiscard]] StartupTaskState QueryStartupTaskState() noexcept;
[[nodiscard]] StartupTaskLaunchResult LaunchStartupTaskMaintenanceAsync(
    bool install, HWND owner, UINT completionMessage) noexcept;
[[nodiscard]] std::wstring BuildStartupTaskName(std::wstring_view userSid);
[[nodiscard]] std::wstring BuildStartupTaskSecurityDescriptor(std::wstring_view userSid);
}
