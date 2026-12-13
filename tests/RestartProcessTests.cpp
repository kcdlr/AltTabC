#include "RestartProcessTests.h"
#include "../src/RestartProcess.h"
#include "../src/StartupTask.h"

#include <array>
#include <stdexcept>

namespace
{
void Check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
}

void RunRestartProcessTests()
{
    using namespace alttabc;

    const std::array normal{ std::wstring_view(L"AltTabC.exe") };
    const RestartRequest normalRequest = ParseRestartArguments(normal);
    Check(normalRequest.disposition == RestartDisposition::StartNormally,
          "ordinary startup was mistaken for restart startup");

    const std::array restart{ std::wstring_view(L"AltTabC.exe"),
                              std::wstring_view(L"--restart-after-pid"),
                              std::wstring_view(L"4294967295") };
    const RestartRequest restartRequest = ParseRestartArguments(restart);
    Check(restartRequest.disposition == RestartDisposition::WaitForPreviousProcess &&
              restartRequest.processId == 0xffffffffu && !restartRequest.recoveryId,
          "a valid restart parent PID was not parsed exactly");

    constexpr std::wstring_view recoveryId = L"0123456789abcdef0123456789abcdef";
    const std::array recovery{ std::wstring_view(L"AltTabC.exe"),
                               std::wstring_view(L"--restart-after-pid"),
                               std::wstring_view(L"42"),
                               std::wstring_view(L"--recovery-id"), recoveryId };
    const RestartRequest recoveryRequest = ParseRestartArguments(recovery);
    Check(recoveryRequest.disposition == RestartDisposition::WaitForPreviousProcess &&
              recoveryRequest.processId == 42 && recoveryRequest.recoveryId &&
              *recoveryRequest.recoveryId == recoveryId,
          "a valid recovery restart was not parsed exactly");

    const std::array missingPid{ std::wstring_view(L"AltTabC.exe"),
                                 std::wstring_view(L"--restart-after-pid") };
    const std::array zeroPid{ std::wstring_view(L"AltTabC.exe"),
                              std::wstring_view(L"--restart-after-pid"),
                              std::wstring_view(L"0") };
    const std::array overflowPid{ std::wstring_view(L"AltTabC.exe"),
                                  std::wstring_view(L"--restart-after-pid"),
                                  std::wstring_view(L"4294967296") };
    Check(ParseRestartArguments(missingPid).disposition == RestartDisposition::Invalid &&
              ParseRestartArguments(zeroPid).disposition == RestartDisposition::Invalid &&
              ParseRestartArguments(overflowPid).disposition == RestartDisposition::Invalid,
          "malformed restart parent PIDs were accepted");

    const std::array duplicate{ std::wstring_view(L"AltTabC.exe"),
                                std::wstring_view(L"--restart-after-pid"),
                                std::wstring_view(L"1"),
                                std::wstring_view(L"--restart-after-pid"),
                                std::wstring_view(L"2") };
    Check(ParseRestartArguments(duplicate).disposition == RestartDisposition::Invalid,
          "duplicate restart parent arguments were accepted");

    const std::array orphanRecovery{ std::wstring_view(L"AltTabC.exe"),
                                     std::wstring_view(L"--recovery-id"), recoveryId };
    const std::array invalidRecovery{ std::wstring_view(L"AltTabC.exe"),
                                      std::wstring_view(L"--restart-after-pid"),
                                      std::wstring_view(L"42"),
                                      std::wstring_view(L"--recovery-id"),
                                      std::wstring_view(L"not-a-recovery-id") };
    Check(ParseRestartArguments(orphanRecovery).disposition == RestartDisposition::Invalid &&
              ParseRestartArguments(invalidRecovery).disposition == RestartDisposition::Invalid,
          "orphaned or malformed recovery arguments were accepted");

    Check(BuildRestartCommandLine(LR"(C:\Program Files\AltTabC\AltTabC.exe)", 42) ==
              LR"("C:\Program Files\AltTabC\AltTabC.exe" --restart-after-pid 42)",
          "restart child command line did not preserve a spaced executable path");
    Check(BuildRestartCommandLine(LR"(C:\Program Files\AltTabC\AltTabC.exe)", 42,
                                  recoveryId) ==
              LR"("C:\Program Files\AltTabC\AltTabC.exe" --restart-after-pid 42 --recovery-id 0123456789abcdef0123456789abcdef)",
          "recovery child command line did not preserve its handoff id");
    Check(BuildRestartArguments(42, recoveryId) ==
              LR"(--restart-after-pid 42 --recovery-id 0123456789abcdef0123456789abcdef)",
          "restart arguments were not suitable for an elevated shell launch");

    constexpr std::wstring_view sid = L"S-1-5-21-1-2-3-1001";
    const std::array installTask{
        std::wstring_view(L"AltTabC.exe"), std::wstring_view(L"--startup-task"),
        std::wstring_view(L"install"), std::wstring_view(L"--requester-sid"), sid };
    const StartupTaskRequest taskRequest = ParseStartupTaskArguments(installTask);
    Check(taskRequest.command == StartupTaskCommand::Install &&
              taskRequest.requesterSid == sid,
          "valid startup task maintenance arguments were rejected");
    const std::array malformedTask{
        std::wstring_view(L"AltTabC.exe"), std::wstring_view(L"--startup-task"),
        std::wstring_view(L"install") };
    Check(ParseStartupTaskArguments(malformedTask).command == StartupTaskCommand::Invalid,
          "startup task maintenance accepted a missing requester SID");
    const std::array mixedTask{
        std::wstring_view(L"AltTabC.exe"), std::wstring_view(L"--startup-task"),
        std::wstring_view(L"install"), std::wstring_view(L"--requester-sid"), sid,
        std::wstring_view(L"--restart-after-pid"), std::wstring_view(L"42") };
    Check(ParseStartupTaskArguments(mixedTask).command == StartupTaskCommand::Invalid,
          "startup task maintenance accepted unrelated process-control arguments");
    const std::array removeAllTasks{
        std::wstring_view(L"AltTabC.exe"), std::wstring_view(L"--startup-task"),
        std::wstring_view(L"remove-all") };
    Check(ParseStartupTaskArguments(removeAllTasks).command == StartupTaskCommand::RemoveAll,
          "uninstaller task cleanup arguments were rejected");
    const std::array queryTask{
        std::wstring_view(L"AltTabC.exe"), std::wstring_view(L"--startup-task"),
        std::wstring_view(L"query") };
    Check(ParseStartupTaskArguments(queryTask).command == StartupTaskCommand::Query,
          "read-only startup task query arguments were rejected");
    Check(BuildStartupTaskName(sid) == L"AltTabC-Startup-S-1-5-21-1-2-3-1001",
          "startup task name is not scoped to the requesting user");
    Check(BuildStartupTaskSecurityDescriptor(sid) ==
              L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FRFX;;;S-1-5-21-1-2-3-1001)",
          "startup task ACL did not restrict the user to read and execute");
    Check(!WaitForPreviousProcess(GetCurrentProcessId(), 0),
          "restart parent waiting accepted the current process and deadlocked startup");
    Check(!OpenValidatedRecoverySource(GetCurrentProcessId(), false),
          "recovery source validation accepted the child process itself");
}
