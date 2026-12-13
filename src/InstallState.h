#pragma once

#include <optional>
#include <string>

namespace alttabc
{
inline constexpr wchar_t kInstallRegistryKey[] = L"Software\\AltTabC";
inline constexpr wchar_t kInstallPathValue[] = L"InstallPath";
inline constexpr wchar_t kInstallVersionValue[] = L"Version";

[[nodiscard]] std::optional<std::wstring> CurrentExecutablePath() noexcept;
[[nodiscard]] std::optional<std::wstring> InstalledExecutablePath() noexcept;
[[nodiscard]] bool IsInstalledBuild() noexcept;
}
