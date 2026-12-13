#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace alttabc
{
enum class TitleRenameScope { OverlayOnly, NativeWindow };

struct NativeTitleState
{
    std::wstring originalTitle;
    std::wstring appliedTitle;
};

enum class NativeTitleRestoreAction { NothingToRestore, AlreadyRestored, RestoreOriginal, Conflict };

[[nodiscard]] constexpr TitleRenameScope TitleRenameScopeFromSetting(bool nativeTitleRename) noexcept
{
    return nativeTitleRename ? TitleRenameScope::NativeWindow : TitleRenameScope::OverlayOnly;
}

[[nodiscard]] inline NativeTitleState RecordNativeTitleChange(
    std::wstring_view currentNativeTitle, std::wstring_view appliedTitle,
    const std::optional<NativeTitleState>& previousState)
{
    return {
        previousState ? previousState->originalTitle : std::wstring(currentNativeTitle),
        std::wstring(appliedTitle)
    };
}

[[nodiscard]] inline NativeTitleRestoreAction PlanNativeTitleRestore(
    const std::optional<NativeTitleState>& state, std::wstring_view currentNativeTitle) noexcept
{
    if (!state) return NativeTitleRestoreAction::NothingToRestore;
    if (currentNativeTitle == state->originalTitle)
        return NativeTitleRestoreAction::AlreadyRestored;
    if (currentNativeTitle == state->appliedTitle)
        return NativeTitleRestoreAction::RestoreOriginal;
    return NativeTitleRestoreAction::Conflict;
}
}
