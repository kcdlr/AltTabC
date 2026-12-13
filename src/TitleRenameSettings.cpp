#include "TitleRenameSettings.h"

namespace alttabc
{
namespace
{
constexpr wchar_t kSettingsKey[] = L"Software\\AltTabC";
constexpr wchar_t kNativeTitleRenameValue[] = L"NativeTitleRename";
}

bool LoadNativeTitleRenameSetting() noexcept
{
    DWORD value{};
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, kSettingsKey,
                                        kNativeTitleRenameValue, RRF_RT_REG_DWORD,
                                        nullptr, &value, &size);
    return status == ERROR_SUCCESS && value == 1;
}

LSTATUS SaveNativeTitleRenameSetting(bool enabled) noexcept
{
    HKEY key{};
    const LSTATUS createStatus = RegCreateKeyExW(
        HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE, nullptr, &key, nullptr);
    if (createStatus != ERROR_SUCCESS) return createStatus;

    const DWORD value = enabled ? 1u : 0u;
    const LSTATUS writeStatus = RegSetValueExW(
        key, kNativeTitleRenameValue, 0, REG_DWORD,
        reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
    return writeStatus;
}
}
