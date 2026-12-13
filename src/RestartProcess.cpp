#include "RestartProcess.h"
#include "InstallState.h"
#include "RecoveryState.h"
#include "UniqueHandles.h"

#include <limits>
#include <sddl.h>
#include <shellapi.h>
#include <vector>

namespace alttabc
{
namespace
{
constexpr std::wstring_view kRestartArgument = L"--restart-after-pid";
constexpr std::wstring_view kRecoveryArgument = L"--recovery-id";
constexpr DWORD kRecoveryReadyTimeoutMs = 3000;

class LocalArgumentList
{
public:
    explicit LocalArgumentList(wchar_t** value) noexcept : value_(value) {}
    ~LocalArgumentList() { if (value_) LocalFree(value_); }
    LocalArgumentList(const LocalArgumentList&) = delete;
    LocalArgumentList& operator=(const LocalArgumentList&) = delete;

private:
    wchar_t** value_{};
};

bool ParseProcessId(std::wstring_view text, DWORD& processId) noexcept
{
    if (text.empty()) return false;

    unsigned long long value = 0;
    for (const wchar_t character : text) {
        if (character < L'0' || character > L'9') return false;
        const auto digit = static_cast<unsigned>(character - L'0');
        constexpr auto maximum = (std::numeric_limits<DWORD>::max)();
        if (value > (maximum - digit) / 10) return false;
        value = value * 10 + digit;
    }
    if (value == 0) return false;
    processId = static_cast<DWORD>(value);
    return true;
}

std::wstring QuoteCommandLineArgument(std::wstring_view argument)
{
    std::wstring quoted;
    quoted.reserve(argument.size() + 2);
    quoted.push_back(L'"');

    std::size_t backslashes = 0;
    for (const wchar_t character : argument) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        if (character == L'"') {
            quoted.append(backslashes * 2 + 1, L'\\');
            quoted.push_back(character);
        } else {
            quoted.append(backslashes, L'\\');
            quoted.push_back(character);
        }
        backslashes = 0;
    }
    quoted.append(backslashes * 2, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

std::wstring RecoveryReadyEventName(std::wstring_view recoveryId)
{
    std::wstring name(L"Local\\AltTabC.RecoveryReady.");
    name.append(recoveryId);
    return name;
}

std::optional<std::vector<std::byte>> TokenInformation(HANDLE token,
                                                       TOKEN_INFORMATION_CLASS kind)
{
    DWORD size{};
    GetTokenInformation(token, kind, nullptr, 0, &size);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !size) return std::nullopt;
    std::vector<std::byte> value(size);
    if (!GetTokenInformation(token, kind, value.data(), size, &size)) return std::nullopt;
    return value;
}

bool SameProcessUser(HANDLE leftProcess, HANDLE rightProcess)
{
    HANDLE leftRaw{}, rightRaw{};
    if (!OpenProcessToken(leftProcess, TOKEN_QUERY, &leftRaw) ||
        !OpenProcessToken(rightProcess, TOKEN_QUERY, &rightRaw)) {
        if (leftRaw) CloseHandle(leftRaw);
        return false;
    }
    const UniqueHandle left(leftRaw), right(rightRaw);
    const auto leftUser = TokenInformation(left.get(), TokenUser);
    const auto rightUser = TokenInformation(right.get(), TokenUser);
    if (!leftUser || !rightUser) return false;
    return EqualSid(reinterpret_cast<const TOKEN_USER*>(leftUser->data())->User.Sid,
                    reinterpret_cast<const TOKEN_USER*>(rightUser->data())->User.Sid) != FALSE;
}

std::wstring ProcessImagePath(HANDLE process)
{
    std::vector<wchar_t> path(32768);
    DWORD size = static_cast<DWORD>(path.size());
    return QueryFullProcessImageNameW(process, 0, path.data(), &size)
        ? std::wstring(path.data(), size) : std::wstring{};
}
}

RestartRequest ParseRestartArguments(std::span<const std::wstring_view> arguments) noexcept
{
    RestartRequest request;
    bool foundProcess = false;
    bool foundRecovery = false;
    for (std::size_t index = 1; index < arguments.size(); ++index) {
        if (arguments[index] == kRestartArgument) {
            if (foundProcess || index + 1 >= arguments.size()) return { RestartDisposition::Invalid };
            DWORD processId{};
            if (!ParseProcessId(arguments[++index], processId))
                return { RestartDisposition::Invalid };
            request.disposition = RestartDisposition::WaitForPreviousProcess;
            request.processId = processId;
            foundProcess = true;
        } else if (arguments[index] == kRecoveryArgument) {
            if (foundRecovery || index + 1 >= arguments.size() ||
                !IsValidRecoveryId(arguments[index + 1]))
                return { RestartDisposition::Invalid };
            request.recoveryId = std::wstring(arguments[++index]);
            foundRecovery = true;
        }
    }
    if (foundRecovery && !foundProcess) return { RestartDisposition::Invalid };
    return request;
}

RestartRequest ReadRestartRequest() noexcept
{
    try {
        int argumentCount{};
        wchar_t** argumentValues = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
        if (!argumentValues || argumentCount <= 0) {
            if (argumentValues) LocalFree(argumentValues);
            return { RestartDisposition::Invalid, 0 };
        }
        const LocalArgumentList ownedArguments(argumentValues);

        std::vector<std::wstring_view> arguments;
        arguments.reserve(static_cast<std::size_t>(argumentCount));
        for (int index = 0; index < argumentCount; ++index)
            arguments.emplace_back(argumentValues[index]);
        return ParseRestartArguments(arguments);
    } catch (...) {
        return { RestartDisposition::Invalid, 0 };
    }
}

std::wstring BuildRestartCommandLine(std::wstring_view executablePath, DWORD processId,
                                     std::optional<std::wstring_view> recoveryId)
{
    std::wstring commandLine = QuoteCommandLineArgument(executablePath);
    commandLine.push_back(L' ');
    commandLine.append(BuildRestartArguments(processId, recoveryId));
    return commandLine;
}

std::wstring BuildRestartArguments(DWORD processId,
                                   std::optional<std::wstring_view> recoveryId)
{
    std::wstring commandLine(kRestartArgument);
    commandLine.push_back(L' ');
    commandLine.append(std::to_wstring(processId));
    if (recoveryId) {
        commandLine.append(L" --recovery-id ");
        commandLine.append(*recoveryId);
    }
    return commandLine;
}

bool WaitForPreviousProcess(DWORD processId, DWORD timeoutMs) noexcept
{
    if (!processId || processId == GetCurrentProcessId()) return false;

    SetLastError(ERROR_SUCCESS);
    UniqueHandle process(OpenProcess(SYNCHRONIZE, FALSE, processId));
    if (!process) return GetLastError() == ERROR_INVALID_PARAMETER;
    return WaitForSingleObject(process.get(), timeoutMs) == WAIT_OBJECT_0;
}

namespace
{
RestartLaunchResult LaunchRestart(std::optional<std::wstring_view> recoveryId,
                                  bool elevated) noexcept
{
    try {
        if (recoveryId && !IsValidRecoveryId(*recoveryId))
            return { RestartLaunchStatus::LaunchFailed, ERROR_INVALID_PARAMETER };
        const auto executablePath = CurrentExecutablePath();
        if (!executablePath)
            return { RestartLaunchStatus::LaunchFailed, ERROR_FILE_NOT_FOUND };

        UniqueHandle readyEvent;
        if (recoveryId) {
            const std::wstring eventName = RecoveryReadyEventName(*recoveryId);
            readyEvent.reset(CreateEventW(nullptr, TRUE, FALSE, eventName.c_str()));
            if (!readyEvent)
                return { RestartLaunchStatus::LaunchFailed, GetLastError() };
            ResetEvent(readyEvent.get());
        }

        UniqueHandle processHandle;
        if (elevated) {
            const std::wstring arguments = BuildRestartArguments(
                GetCurrentProcessId(), recoveryId);
            SHELLEXECUTEINFOW execute{};
            execute.cbSize = sizeof(execute);
            execute.fMask = SEE_MASK_NOCLOSEPROCESS;
            execute.lpVerb = L"runas";
            execute.lpFile = executablePath->c_str();
            execute.lpParameters = arguments.c_str();
            execute.nShow = SW_SHOWNORMAL;
            if (!ShellExecuteExW(&execute)) {
                const DWORD error = GetLastError();
                return { error == ERROR_CANCELLED ? RestartLaunchStatus::Cancelled
                                                  : RestartLaunchStatus::LaunchFailed,
                         error };
            }
            processHandle.reset(execute.hProcess);
        } else {
            std::wstring commandLine = BuildRestartCommandLine(
                *executablePath, GetCurrentProcessId(), recoveryId);
            if (commandLine.size() >= 32767)
                return { RestartLaunchStatus::LaunchFailed, ERROR_FILENAME_EXCED_RANGE };
            STARTUPINFOW startup{};
            startup.cb = sizeof(startup);
            PROCESS_INFORMATION process{};
            if (!CreateProcessW(executablePath->c_str(), commandLine.data(), nullptr,
                                nullptr, FALSE, 0, nullptr, nullptr, &startup, &process))
                return { RestartLaunchStatus::LaunchFailed, GetLastError() };
            processHandle.reset(process.hProcess);
            CloseHandle(process.hThread);
        }
        if (!processHandle)
            return { RestartLaunchStatus::LaunchFailed, ERROR_INVALID_HANDLE };
        if (!recoveryId) return { RestartLaunchStatus::Ready };
        const HANDLE waits[]{ readyEvent.get(), processHandle.get() };
        const DWORD wait = WaitForMultipleObjects(2, waits, FALSE, kRecoveryReadyTimeoutMs);
        if (wait == WAIT_OBJECT_0) return { RestartLaunchStatus::Ready };
        if (wait == WAIT_OBJECT_0 + 1) {
            DWORD exitCode{};
            GetExitCodeProcess(processHandle.get(), &exitCode);
            return { RestartLaunchStatus::ChildExited, ERROR_SUCCESS, exitCode };
        }
        return { wait == WAIT_TIMEOUT ? RestartLaunchStatus::TimedOut
                                      : RestartLaunchStatus::LaunchFailed,
                 wait == WAIT_TIMEOUT ? WAIT_TIMEOUT : GetLastError() };
    } catch (...) {
        return { RestartLaunchStatus::LaunchFailed, ERROR_UNHANDLED_EXCEPTION };
    }
}
}

RestartLaunchResult LaunchSimpleRestart() noexcept
{
    return LaunchRestart(std::nullopt, false);
}

RestartLaunchResult LaunchRecoveryRestart(std::wstring_view recoveryId,
                                          bool elevated) noexcept
{
    return LaunchRestart(recoveryId, elevated);
}

bool CurrentProcessIsElevated() noexcept
{
    HANDLE rawToken{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &rawToken)) return false;
    const UniqueHandle token(rawToken);
    TOKEN_ELEVATION elevation{};
    DWORD size{};
    return GetTokenInformation(token.get(), TokenElevation, &elevation,
                               sizeof(elevation), &size) && elevation.TokenIsElevated;
}

UniqueHandle OpenValidatedRecoverySource(DWORD processId,
                                         bool requireElevatedChild) noexcept
{
    if (!processId || processId == GetCurrentProcessId() ||
        (requireElevatedChild && !CurrentProcessIsElevated()))
        return {};
    UniqueHandle source(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                                    FALSE, processId));
    if (!source || !SameProcessUser(source.get(), GetCurrentProcess())) return {};
    DWORD sourceSession{}, currentSession{};
    if (!ProcessIdToSessionId(processId, &sourceSession) ||
        !ProcessIdToSessionId(GetCurrentProcessId(), &currentSession) ||
        sourceSession != currentSession)
        return {};
    const std::wstring sourceImage = ProcessImagePath(source.get());
    const auto currentImage = CurrentExecutablePath();
    if (sourceImage.empty() || !currentImage ||
        _wcsicmp(sourceImage.c_str(), currentImage->c_str()) != 0)
        return {};
    return source;
}

bool SignalRecoveryReady(std::wstring_view recoveryId) noexcept
{
    try {
        if (!IsValidRecoveryId(recoveryId)) return false;
        const std::wstring eventName = RecoveryReadyEventName(recoveryId);
        UniqueHandle event(OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName.c_str()));
        return event && SetEvent(event.get()) != FALSE;
    } catch (...) {
        return false;
    }
}
}
