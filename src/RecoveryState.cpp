#include "RecoveryState.h"
#include "ProcessIdentity.h"
#include "UniqueHandles.h"

#include <algorithm>
#include <array>
#include <bcrypt.h>
#include <cstring>
#include <format>
#include <sddl.h>
#include <limits>

namespace alttabc
{
namespace
{
constexpr std::uint32_t kRecoveryMagic = 0x43525441; // "ATRC"
constexpr std::size_t kMaximumRecoveryBytes = 1024 * 1024;
constexpr std::uint32_t kMaximumRecoveryEntries = 4096;
constexpr std::uint32_t kMaximumRecoveryStringLength = 32767;
constexpr wchar_t kRecoveryRoot[] = L"Software\\AltTabC\\Recovery";
constexpr wchar_t kRecoveryValue[] = L"State";

constexpr bool IsKnownRecoveryReason(RecoveryReason reason) noexcept
{
    return reason == RecoveryReason::ActivationWorkerTimeout ||
           reason == RecoveryReason::UserRequestedElevation;
}

std::uint64_t FileTimeValue(FILETIME value) noexcept
{
    ULARGE_INTEGER integer{};
    integer.LowPart = value.dwLowDateTime;
    integer.HighPart = value.dwHighDateTime;
    return integer.QuadPart;
}

FILETIME FileTimeFromValue(std::uint64_t value) noexcept
{
    ULARGE_INTEGER integer{};
    integer.QuadPart = value;
    return { integer.LowPart, integer.HighPart };
}

class BinaryWriter
{
public:
    template <typename T>
    bool Write(const T& value)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        if (bytes_.size() > kMaximumRecoveryBytes - sizeof(value)) return false;
        const auto* begin = reinterpret_cast<const std::byte*>(&value);
        bytes_.insert(bytes_.end(), begin, begin + sizeof(value));
        return true;
    }

    bool WriteString(std::wstring_view value)
    {
        if (value.size() > kMaximumRecoveryStringLength) return false;
        const auto length = static_cast<std::uint32_t>(value.size());
        const std::size_t byteCount = value.size() * sizeof(wchar_t);
        if (!Write(length) || bytes_.size() > kMaximumRecoveryBytes - byteCount) return false;
        const auto* begin = reinterpret_cast<const std::byte*>(value.data());
        bytes_.insert(bytes_.end(), begin, begin + byteCount);
        return true;
    }

    [[nodiscard]] std::vector<std::byte> Finish() && { return std::move(bytes_); }

private:
    std::vector<std::byte> bytes_;
};

class BinaryReader
{
public:
    explicit BinaryReader(std::span<const std::byte> bytes) : bytes_(bytes) {}

    template <typename T>
    bool Read(T& value)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        if (offset_ > bytes_.size() || bytes_.size() - offset_ < sizeof(value)) return false;
        std::memcpy(&value, bytes_.data() + offset_, sizeof(value));
        offset_ += sizeof(value);
        return true;
    }

    bool ReadString(std::wstring& value)
    {
        std::uint32_t length{};
        if (!Read(length) || length > kMaximumRecoveryStringLength) return false;
        const std::size_t byteCount = static_cast<std::size_t>(length) * sizeof(wchar_t);
        if (offset_ > bytes_.size() || bytes_.size() - offset_ < byteCount) return false;
        value.resize(length);
        if (byteCount) std::memcpy(value.data(), bytes_.data() + offset_, byteCount);
        offset_ += byteCount;
        return true;
    }

    [[nodiscard]] bool Finished() const noexcept { return offset_ == bytes_.size(); }

private:
    std::span<const std::byte> bytes_;
    std::size_t offset_{};
};

bool WriteIdentity(BinaryWriter& writer, const PersistentWindowIdentity& identity)
{
    const std::uint8_t hasCreationTime = identity.processCreationTime ? 1u : 0u;
    const std::uint64_t creationTime = identity.processCreationTime
        ? FileTimeValue(*identity.processCreationTime) : 0;
    return writer.Write(identity.hwnd) && writer.Write(identity.processId) &&
           writer.Write(identity.threadId) && writer.Write(hasCreationTime) &&
           writer.Write(creationTime);
}

bool ReadIdentity(BinaryReader& reader, PersistentWindowIdentity& identity)
{
    std::uint8_t hasCreationTime{};
    std::uint64_t creationTime{};
    if (!reader.Read(identity.hwnd) || !reader.Read(identity.processId) ||
        !reader.Read(identity.threadId) || !reader.Read(hasCreationTime) ||
        !reader.Read(creationTime) || hasCreationTime > 1)
        return false;
    if (hasCreationTime) identity.processCreationTime = FileTimeFromValue(creationTime);
    return identity.hwnd != 0 && identity.processId != 0 && identity.threadId != 0;
}

std::wstring RecoveryKeyPath(std::wstring_view recoveryId)
{
    std::wstring path(kRecoveryRoot);
    path.push_back(L'\\');
    path.append(recoveryId);
    return path;
}

std::wstring GenerateRecoveryId()
{
    std::array<std::uint64_t, 2> random{};
    if (!BCRYPT_SUCCESS(BCryptGenRandom(
            nullptr, reinterpret_cast<PUCHAR>(random.data()), sizeof(random),
            BCRYPT_USE_SYSTEM_PREFERRED_RNG))) return {};
    return std::format(L"{:016x}{:016x}", random[0], random[1]);
}

std::optional<std::vector<std::byte>> QueryTokenInfo(
    HANDLE token, TOKEN_INFORMATION_CLASS kind)
{
    DWORD size{};
    GetTokenInformation(token, kind, nullptr, 0, &size);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !size) return std::nullopt;
    std::vector<std::byte> value(size);
    if (!GetTokenInformation(token, kind, value.data(), size, &size)) return std::nullopt;
    return value;
}

std::optional<DWORD> ProcessIntegrityLevel(HANDLE process)
{
    HANDLE rawToken{};
    if (!OpenProcessToken(process, TOKEN_QUERY, &rawToken)) return std::nullopt;
    const UniqueHandle token(rawToken);
    const auto label = QueryTokenInfo(token.get(), TokenIntegrityLevel);
    if (!label) return std::nullopt;
    const PSID sid = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(label->data())->Label.Sid;
    const UCHAR count = *GetSidSubAuthorityCount(sid);
    return count ? std::optional(*GetSidSubAuthority(sid, count - 1)) : std::nullopt;
}

bool ProcessMatchesCurrentUserAndSession(HANDLE process, DWORD processId)
{
    HANDLE currentRaw{}, targetRaw{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &currentRaw) ||
        !OpenProcessToken(process, TOKEN_QUERY, &targetRaw)) {
        if (currentRaw) CloseHandle(currentRaw);
        return false;
    }
    const UniqueHandle current(currentRaw), target(targetRaw);
    const auto currentUser = QueryTokenInfo(current.get(), TokenUser);
    const auto targetUser = QueryTokenInfo(target.get(), TokenUser);
    DWORD currentSession{}, targetSession{};
    return currentUser && targetUser &&
        EqualSid(reinterpret_cast<const TOKEN_USER*>(currentUser->data())->User.Sid,
                 reinterpret_cast<const TOKEN_USER*>(targetUser->data())->User.Sid) &&
        ProcessIdToSessionId(GetCurrentProcessId(), &currentSession) &&
        ProcessIdToSessionId(processId, &targetSession) && currentSession == targetSession;
}

std::optional<DWORD> ValidatedTargetIntegrity(const PersistentWindowIdentity& identity)
{
    if (!PersistentIdentityMatchesLiveWindow(identity)) return std::nullopt;
    const UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                           identity.processId));
    if (!process || !ProcessMatchesCurrentUserAndSession(process.get(), identity.processId))
        return std::nullopt;
    return ProcessIntegrityLevel(process.get());
}
}

PersistentWindowIdentity PersistWindowIdentity(const WindowToken& token) noexcept
{
    return { reinterpret_cast<std::uint64_t>(token.hwnd), token.processId,
             token.threadId, token.processCreationTime };
}

bool MatchesPersistentIdentity(const PersistentWindowIdentity& identity,
                               const WindowToken& token) noexcept
{
    if (identity.hwnd != reinterpret_cast<std::uint64_t>(token.hwnd) ||
        identity.processId != token.processId || identity.threadId != token.threadId)
        return false;
    if (!identity.processCreationTime) return true;
    return token.processCreationTime &&
           CompareFileTime(&*identity.processCreationTime, &*token.processCreationTime) == 0;
}

bool PersistentIdentityMatchesLiveWindow(const PersistentWindowIdentity& identity) noexcept
{
    const HWND hwnd = reinterpret_cast<HWND>(identity.hwnd);
    if (!hwnd || !IsWindow(hwnd)) return false;
    DWORD processId{};
    const DWORD threadId = GetWindowThreadProcessId(hwnd, &processId);
    if (processId != identity.processId || threadId != identity.threadId) return false;
    if (!identity.processCreationTime) return true;
    const auto liveCreationTime = QueryProcessCreationTime(processId);
    return liveCreationTime &&
           CompareFileTime(&*identity.processCreationTime, &*liveCreationTime) == 0;
}

std::optional<DWORD> CurrentProcessIntegrityLevel() noexcept
{
    try {
        return ProcessIntegrityLevel(GetCurrentProcess());
    } catch (...) {
        return std::nullopt;
    }
}

bool RecoverySourceIntegrityMatches(HANDLE sourceProcess,
                                    DWORD expectedIntegrityLevel) noexcept
{
    try {
        const auto actual = ProcessIntegrityLevel(sourceProcess);
        return actual && *actual == expectedIntegrityLevel;
    } catch (...) {
        return false;
    }
}

std::optional<std::vector<std::byte>> EncodeRecoveryState(const RecoveryState& state)
{
    if (state.version != kRecoveryStateVersion || !IsKnownRecoveryReason(state.reason) ||
        !state.sourceProcessId || !state.sourceIntegrityLevel ||
        state.windowOrder.size() > kMaximumRecoveryEntries ||
        state.aliases.size() > kMaximumRecoveryEntries ||
        state.trayWindows.size() > kMaximumRecoveryEntries)
        return std::nullopt;

    BinaryWriter writer;
    const std::uint8_t inputEnabled = state.inputEnabled ? 1u : 0u;
    const std::uint8_t hasLastRecovery = state.lastAutomaticRecoveryAt ? 1u : 0u;
    const ULONGLONG lastRecovery = state.lastAutomaticRecoveryAt.value_or(0);
    const auto orderCount = static_cast<std::uint32_t>(state.windowOrder.size());
    const auto aliasCount = static_cast<std::uint32_t>(state.aliases.size());
    const auto trayCount = static_cast<std::uint32_t>(state.trayWindows.size());
    const auto reason = static_cast<std::uint32_t>(state.reason);
    if (!writer.Write(kRecoveryMagic) || !writer.Write(state.version) ||
        !writer.Write(reason) || !writer.Write(state.sourceProcessId) ||
        !writer.Write(state.sourceIntegrityLevel) ||
        !writer.Write(state.createdAt) ||
        !writer.Write(hasLastRecovery) || !writer.Write(lastRecovery) ||
        !writer.Write(inputEnabled) || !writer.Write(orderCount) ||
        !writer.Write(aliasCount) || !writer.Write(trayCount))
        return std::nullopt;

    for (const auto& identity : state.windowOrder)
        if (!WriteIdentity(writer, identity)) return std::nullopt;
    for (const auto& alias : state.aliases) {
        const std::uint8_t hasNativeTitle = alias.nativeTitle ? 1u : 0u;
        if (!WriteIdentity(writer, alias.identity) || !writer.WriteString(alias.name) ||
            !writer.Write(hasNativeTitle))
            return std::nullopt;
        if (alias.nativeTitle &&
            (!writer.WriteString(alias.nativeTitle->originalTitle) ||
             !writer.WriteString(alias.nativeTitle->appliedTitle)))
            return std::nullopt;
    }
    for (const auto& tray : state.trayWindows)
        if (!WriteIdentity(writer, tray.identity) || !writer.WriteString(tray.title))
            return std::nullopt;
    return std::move(writer).Finish();
}

std::optional<RecoveryState> DecodeRecoveryState(std::span<const std::byte> bytes)
{
    if (bytes.empty() || bytes.size() > kMaximumRecoveryBytes) return std::nullopt;
    BinaryReader reader(bytes);
    RecoveryState state;
    std::uint32_t magic{};
    std::uint32_t reason{};
    std::uint8_t hasLastRecovery{};
    ULONGLONG lastRecovery{};
    std::uint8_t inputEnabled{};
    std::uint32_t orderCount{}, aliasCount{}, trayCount{};
    if (!reader.Read(magic) || magic != kRecoveryMagic || !reader.Read(state.version) ||
        state.version != kRecoveryStateVersion || !reader.Read(reason) ||
        !IsKnownRecoveryReason(static_cast<RecoveryReason>(reason)) ||
        !reader.Read(state.sourceProcessId) || !reader.Read(state.sourceIntegrityLevel) ||
        !state.sourceProcessId || !state.sourceIntegrityLevel ||
        !reader.Read(state.createdAt) ||
        !reader.Read(hasLastRecovery) || hasLastRecovery > 1 ||
        !reader.Read(lastRecovery) || !reader.Read(inputEnabled) || inputEnabled > 1 ||
        !reader.Read(orderCount) || !reader.Read(aliasCount) || !reader.Read(trayCount) ||
        orderCount > kMaximumRecoveryEntries || aliasCount > kMaximumRecoveryEntries ||
        trayCount > kMaximumRecoveryEntries ||
        (hasLastRecovery && lastRecovery > state.createdAt))
        return std::nullopt;
    state.reason = static_cast<RecoveryReason>(reason);
    if (hasLastRecovery) state.lastAutomaticRecoveryAt = lastRecovery;
    state.inputEnabled = inputEnabled != 0;

    state.windowOrder.resize(orderCount);
    for (auto& identity : state.windowOrder)
        if (!ReadIdentity(reader, identity)) return std::nullopt;
    state.aliases.resize(aliasCount);
    for (auto& alias : state.aliases) {
        std::uint8_t hasNativeTitle{};
        if (!ReadIdentity(reader, alias.identity) || !reader.ReadString(alias.name) ||
            !reader.Read(hasNativeTitle) || hasNativeTitle > 1)
            return std::nullopt;
        if (hasNativeTitle) {
            NativeTitleState nativeTitle;
            if (!reader.ReadString(nativeTitle.originalTitle) ||
                !reader.ReadString(nativeTitle.appliedTitle))
                return std::nullopt;
            alias.nativeTitle = std::move(nativeTitle);
        }
    }
    state.trayWindows.resize(trayCount);
    for (auto& tray : state.trayWindows)
        if (!ReadIdentity(reader, tray.identity) || !reader.ReadString(tray.title))
            return std::nullopt;
    return reader.Finished() ? std::optional(std::move(state)) : std::nullopt;
}

bool IsValidRecoveryId(std::wstring_view recoveryId) noexcept
{
    return recoveryId.size() == 32 && std::all_of(
        recoveryId.begin(), recoveryId.end(), [](wchar_t character) {
            return (character >= L'0' && character <= L'9') ||
                   (character >= L'a' && character <= L'f') ||
                   (character >= L'A' && character <= L'F');
        });
}

std::optional<std::wstring> SaveRecoveryState(const RecoveryState& state)
{
    try {
        const auto encoded = EncodeRecoveryState(state);
        if (!encoded) return std::nullopt;
        const std::wstring recoveryId = GenerateRecoveryId();
        if (recoveryId.empty()) return std::nullopt;
        const std::wstring path = RecoveryKeyPath(recoveryId);
        HKEY key{};
        const LSTATUS created = RegCreateKeyExW(
            HKEY_CURRENT_USER, path.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
            KEY_SET_VALUE, nullptr, &key, nullptr);
        if (created != ERROR_SUCCESS) return std::nullopt;
        const LSTATUS written = RegSetValueExW(
            key, kRecoveryValue, 0, REG_BINARY,
            reinterpret_cast<const BYTE*>(encoded->data()),
            static_cast<DWORD>(encoded->size()));
        RegCloseKey(key);
        if (written != ERROR_SUCCESS) {
            RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
            return std::nullopt;
        }
        return recoveryId;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<RecoveryState> LoadRecoveryState(std::wstring_view recoveryId) noexcept
{
    try {
        if (!IsValidRecoveryId(recoveryId)) return std::nullopt;
        const std::wstring path = RecoveryKeyPath(recoveryId);
        DWORD type{};
        DWORD size{};
        LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, path.c_str(), kRecoveryValue,
                                      RRF_RT_REG_BINARY, &type, nullptr, &size);
        if (status != ERROR_SUCCESS || size == 0 || size > kMaximumRecoveryBytes)
            return std::nullopt;
        std::vector<std::byte> bytes(size);
        status = RegGetValueW(HKEY_CURRENT_USER, path.c_str(), kRecoveryValue,
                              RRF_RT_REG_BINARY, &type, bytes.data(), &size);
        if (status != ERROR_SUCCESS) return std::nullopt;
        bytes.resize(size);
        return DecodeRecoveryState(bytes);
    } catch (...) {
        return std::nullopt;
    }
}

void DeleteRecoveryState(std::wstring_view recoveryId) noexcept
{
    if (!IsValidRecoveryId(recoveryId)) return;
    try {
        const std::wstring path = RecoveryKeyPath(recoveryId);
        RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    } catch (...) {
    }
}

bool SanitizeRecoveryState(RecoveryState& state) noexcept
{
    try {
        if (!state.sourceIntegrityLevel) return false;
        std::erase_if(state.windowOrder, [](const auto& identity) {
            return !identity.processCreationTime || !ValidatedTargetIntegrity(identity);
        });
        std::erase_if(state.aliases, [&state](auto& alias) {
            if (!alias.identity.processCreationTime) return true;
            const auto integrity = ValidatedTargetIntegrity(alias.identity);
            if (!integrity) return true;
            if (*integrity > state.sourceIntegrityLevel) alias.nativeTitle.reset();
            return false;
        });
        std::erase_if(state.trayWindows, [&state](const auto& tray) {
            if (!tray.identity.processCreationTime) return true;
            const auto integrity = ValidatedTargetIntegrity(tray.identity);
            const HWND hwnd = reinterpret_cast<HWND>(tray.identity.hwnd);
            return !integrity || *integrity > state.sourceIntegrityLevel ||
                   IsWindowVisible(hwnd) != FALSE;
        });
        return true;
    } catch (...) {
        return false;
    }
}

void ShowRecoveryTrayWindows(const RecoveryState& state) noexcept
{
    for (const auto& tray : state.trayWindows) {
        if (!PersistentIdentityMatchesLiveWindow(tray.identity)) continue;
        ShowWindowAsync(reinterpret_cast<HWND>(tray.identity.hwnd), SW_SHOW);
    }
}
}
