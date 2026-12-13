#include "InstallState.h"
#include "UniqueHandles.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <vector>

namespace alttabc
{
namespace
{
std::optional<std::wstring> CanonicalPath(std::wstring_view path) noexcept
{
    try {
        const std::wstring owned(path);
        UniqueHandle file(CreateFileW(owned.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!file) return std::nullopt;
        std::vector<wchar_t> buffer(32768);
        const DWORD length = GetFinalPathNameByHandleW(
            file.get(), buffer.data(), static_cast<DWORD>(buffer.size()),
            FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (!length || length >= buffer.size()) return std::nullopt;
        std::wstring result(buffer.data(), length);
        constexpr std::wstring_view prefix = L"\\\\?\\";
        if (result.starts_with(prefix)) result.erase(0, prefix.size());
        return result;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<std::wstring> ReadMachineString(const wchar_t* name) noexcept
{
    DWORD size{};
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kInstallRegistryKey, name,
                     RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS ||
        size < sizeof(wchar_t))
        return std::nullopt;
    std::vector<wchar_t> value(size / sizeof(wchar_t));
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kInstallRegistryKey, name,
                     RRF_RT_REG_SZ, nullptr, value.data(), &size) != ERROR_SUCCESS)
        return std::nullopt;
    return std::wstring(value.data());
}
}

std::optional<std::wstring> CurrentExecutablePath() noexcept
{
    try {
        std::vector<wchar_t> buffer(260);
        for (;;) {
            SetLastError(ERROR_SUCCESS);
            const DWORD length = GetModuleFileNameW(
                nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
            if (!length) return std::nullopt;
            if (length < buffer.size() - 1 ||
                (length < buffer.size() && GetLastError() != ERROR_INSUFFICIENT_BUFFER))
                return std::wstring(buffer.data(), length);
            if (buffer.size() >= 32768) return std::nullopt;
            buffer.resize((std::min<std::size_t>)(buffer.size() * 2, 32768));
        }
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<std::wstring> InstalledExecutablePath() noexcept
{
    return ReadMachineString(kInstallPathValue);
}

bool IsInstalledBuild() noexcept
{
    const auto current = CurrentExecutablePath();
    const auto installed = InstalledExecutablePath();
    if (!current || !installed) return false;
    const auto currentCanonical = CanonicalPath(*current);
    const auto installedCanonical = CanonicalPath(*installed);
    PWSTR programFilesRaw{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT,
                                    nullptr, &programFilesRaw))) return false;
    const std::wstring expectedPath = std::wstring(programFilesRaw) + L"\\AltTabC\\AltTabC.exe";
    CoTaskMemFree(programFilesRaw);
    const auto expectedCanonical = CanonicalPath(expectedPath);
    return currentCanonical && installedCanonical && expectedCanonical &&
           _wcsicmp(currentCanonical->c_str(), installedCanonical->c_str()) == 0 &&
           _wcsicmp(currentCanonical->c_str(), expectedCanonical->c_str()) == 0;
}
}
