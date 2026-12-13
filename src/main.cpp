#include "AppController.h"
#include "RecoveryState.h"
#include "RestartProcess.h"
#include "StartupTask.h"
#include "UniqueHandles.h"
#include <shellscalingapi.h>

int APIENTRY wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const alttabc::StartupTaskRequest startupTask = alttabc::ReadStartupTaskRequest();
    if (startupTask.command == alttabc::StartupTaskCommand::Invalid) return 1;
    if (startupTask.command != alttabc::StartupTaskCommand::NotRequested)
        return alttabc::RunStartupTaskMaintenance(startupTask);
    const alttabc::RestartRequest restart = alttabc::ReadRestartRequest();
    if (restart.disposition == alttabc::RestartDisposition::Invalid) return 1;
    std::optional<alttabc::RecoveryState> recoveryState;
    alttabc::UniqueHandle recoverySource;
    if (restart.recoveryId) {
        recoveryState = alttabc::LoadRecoveryState(*restart.recoveryId);
        constexpr ULONGLONG kMaximumRecoveryAgeMs = 5 * 60 * 1000;
        const ULONGLONG now = GetTickCount64();
        if (!recoveryState || recoveryState->sourceProcessId != restart.processId ||
            !recoveryState->createdAt || now < recoveryState->createdAt ||
            now - recoveryState->createdAt > kMaximumRecoveryAgeMs)
            return 1;
        recoverySource = alttabc::OpenValidatedRecoverySource(
            restart.processId,
            recoveryState->reason == alttabc::RecoveryReason::UserRequestedElevation);
        if (!recoverySource ||
            !alttabc::RecoverySourceIntegrityMatches(
                recoverySource.get(), recoveryState->sourceIntegrityLevel) ||
            !alttabc::SanitizeRecoveryState(*recoveryState) ||
            !alttabc::SignalRecoveryReady(*restart.recoveryId))
            return 1;
    }
    if (restart.disposition == alttabc::RestartDisposition::WaitForPreviousProcess &&
        !alttabc::WaitForPreviousProcess(restart.processId, 5000)) return 1;
    alttabc::UniqueHandle singleInstance(CreateMutexW(nullptr, FALSE, L"Local\\AltTabC.SingleInstance.991d3cb4"));
    if (!singleInstance || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (recoveryState) {
            alttabc::ShowRecoveryTrayWindows(*recoveryState);
            alttabc::DeleteRecoveryState(*restart.recoveryId);
        }
        return 0;
    }
    alttabc::AppController app(instance);
    if (!app.Initialize(recoveryState)) {
        if (recoveryState) {
            alttabc::ShowRecoveryTrayWindows(*recoveryState);
            alttabc::DeleteRecoveryState(*restart.recoveryId);
        }
        return 1;
    }
    if (recoveryState) alttabc::DeleteRecoveryState(*restart.recoveryId);
    return app.Run();
}
