#pragma once
#include "CoreTypes.h"
#include "TitleRenamePolicy.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace alttabc
{
constexpr std::uint32_t kRecoveryStateVersion = 2;

enum class RecoveryReason : std::uint32_t
{
    ActivationWorkerTimeout = 1,
    UserRequestedElevation = 2,
};

struct PersistentWindowIdentity
{
    std::uint64_t hwnd{};
    DWORD processId{};
    DWORD threadId{};
    std::optional<FILETIME> processCreationTime;
};

struct RecoveryAlias
{
    PersistentWindowIdentity identity;
    std::wstring name;
    std::optional<NativeTitleState> nativeTitle;
};

struct RecoveryTrayWindow
{
    PersistentWindowIdentity identity;
    std::wstring title;
};

struct RecoveryState
{
    std::uint32_t version{ kRecoveryStateVersion };
    RecoveryReason reason{ RecoveryReason::ActivationWorkerTimeout };
    DWORD sourceProcessId{};
    DWORD sourceIntegrityLevel{};
    ULONGLONG createdAt{};
    std::optional<ULONGLONG> lastAutomaticRecoveryAt;
    bool inputEnabled{ true };
    std::vector<PersistentWindowIdentity> windowOrder;
    std::vector<RecoveryAlias> aliases;
    std::vector<RecoveryTrayWindow> trayWindows;
};

[[nodiscard]] PersistentWindowIdentity PersistWindowIdentity(
    const WindowToken& token) noexcept;
[[nodiscard]] bool MatchesPersistentIdentity(
    const PersistentWindowIdentity& identity, const WindowToken& token) noexcept;
[[nodiscard]] bool PersistentIdentityMatchesLiveWindow(
    const PersistentWindowIdentity& identity) noexcept;
[[nodiscard]] std::optional<DWORD> CurrentProcessIntegrityLevel() noexcept;
[[nodiscard]] bool RecoverySourceIntegrityMatches(
    HANDLE sourceProcess, DWORD expectedIntegrityLevel) noexcept;

[[nodiscard]] std::optional<std::vector<std::byte>> EncodeRecoveryState(
    const RecoveryState& state);
[[nodiscard]] std::optional<RecoveryState> DecodeRecoveryState(
    std::span<const std::byte> bytes);

[[nodiscard]] bool IsValidRecoveryId(std::wstring_view recoveryId) noexcept;
[[nodiscard]] std::optional<std::wstring> SaveRecoveryState(const RecoveryState& state);
[[nodiscard]] std::optional<RecoveryState> LoadRecoveryState(
    std::wstring_view recoveryId) noexcept;
void DeleteRecoveryState(std::wstring_view recoveryId) noexcept;
[[nodiscard]] bool SanitizeRecoveryState(RecoveryState& state) noexcept;
void ShowRecoveryTrayWindows(const RecoveryState& state) noexcept;
}
