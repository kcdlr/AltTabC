#pragma once
#include "CoreTypes.h"
#include "UniqueHandles.h"
#include "WindowAudio.h"
#include <optional>

namespace alttabc
{
enum class WindowAction {
    None, Rename = 101, ResetName, Defer, StoreToTray, ToggleTopMost, Close,
    VolumeSlider, Volume0, Volume25, Volume50, Volume75, Volume100, ToggleMute
};

[[nodiscard]] constexpr std::optional<int> VolumePercentFromAction(WindowAction action)
{
    switch (action) {
    case WindowAction::Volume0: return 0;
    case WindowAction::Volume25: return 25;
    case WindowAction::Volume50: return 50;
    case WindowAction::Volume75: return 75;
    case WindowAction::Volume100: return 100;
    default: return std::nullopt;
    }
}

[[nodiscard]] constexpr WindowAction WindowActionFromMenuCommand(MenuCommand command)
{
    switch (command) {
    case MenuCommand::Rename: return WindowAction::Rename;
    case MenuCommand::ResetName: return WindowAction::ResetName;
    case MenuCommand::Defer: return WindowAction::Defer;
    case MenuCommand::StoreToTray: return WindowAction::StoreToTray;
    case MenuCommand::ToggleTopMost: return WindowAction::ToggleTopMost;
    case MenuCommand::Close: return WindowAction::Close;
    case MenuCommand::ToggleMute: return WindowAction::ToggleMute;
    default: return WindowAction::None;
    }
}

class ContextMenuPresenter
{
public:
    [[nodiscard]] UniqueMenu CreateTileMenu(const WindowItem& item, bool hasAlias,
                                           const WindowAudioState& audio) const;
    WindowAction ShowTileMenu(HWND owner, POINT screenPoint, const WindowItem& item, bool hasAlias,
                              const WindowAudioState& audio) const;
    std::optional<std::wstring> PromptForName(HWND owner, const std::wstring& currentName) const;
};
}
