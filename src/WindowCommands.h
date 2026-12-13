#pragma once
#include "CoreTypes.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace alttabc
{
enum class CommandResult { Success, Pending, InvalidTarget, Failed };
enum class ZOrderSyncStatus { QueuedUnverified, NoOp, InvalidTarget, Failed };
enum class TitleCommandStatus { Success, InvalidTarget, TimedOut, Failed };

struct ZOrderSyncResult
{
    ZOrderSyncStatus status{ ZOrderSyncStatus::NoOp };
    HWND insertAfter{};
    DWORD error{};
};

struct TitleCommandResult
{
    TitleCommandStatus status{ TitleCommandStatus::Failed };
    DWORD error{};
};

using SetWindowPosFunction = BOOL (WINAPI *)(HWND, HWND, int, int, int, int, UINT);
using SendMessageTimeoutFunction = LRESULT (WINAPI *)(
    HWND, UINT, WPARAM, LPARAM, UINT, UINT, PDWORD_PTR);

class WindowCatalog;

class WindowCommands
{
public:
    explicit WindowCommands(WindowCatalog& catalog) : catalog_(catalog) {}
    ZOrderSyncResult MatchRuntimeZOrder(
        const WindowToken& source, std::span<const WindowToken> desiredOrder,
        SetWindowPosFunction setWindowPos = &::SetWindowPos) const;
    CommandResult ToggleTopMost(
        const WindowToken& token,
        SetWindowPosFunction setWindowPos = &::SetWindowPos) const;
    CommandResult RequestClose(const WindowToken& token) const;
    [[nodiscard]] std::optional<std::wstring> ReadTitle(const WindowToken& token) const;
    TitleCommandResult SetTitle(
        const WindowToken& token, std::wstring_view title,
        SendMessageTimeoutFunction sendMessageTimeout = &::SendMessageTimeoutW) const;
private:
    WindowCatalog& catalog_;
};
}
