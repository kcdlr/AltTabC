#include "WindowCommands.h"
#include "WindowCatalog.h"
#include "ZOrderPolicy.h"

#include <algorithm>
#include <optional>
#include <vector>

namespace alttabc
{
namespace
{
std::optional<bool> ReadTopMost(HWND hwnd, DWORD& error)
{
    SetLastError(ERROR_SUCCESS);
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    error = GetLastError();
    if (style == 0 && error != ERROR_SUCCESS) return std::nullopt;
    error = ERROR_SUCCESS;
    return (style & WS_EX_TOPMOST) != 0;
}
}

ZOrderSyncResult WindowCommands::MatchRuntimeZOrder(
    const WindowToken& source, std::span<const WindowToken> desiredOrder,
    SetWindowPosFunction setWindowPos) const
{
    if (!setWindowPos) return { ZOrderSyncStatus::Failed, nullptr, ERROR_INVALID_PARAMETER };
    if (std::find(desiredOrder.begin(), desiredOrder.end(), source) == desiredOrder.end() ||
        !catalog_.Resolve(source))
        return { ZOrderSyncStatus::InvalidTarget, nullptr, ERROR_INVALID_WINDOW_HANDLE };

    DWORD error{};
    const auto sourceTopMost = ReadTopMost(source.hwnd, error);
    if (!sourceTopMost) return { ZOrderSyncStatus::Failed, nullptr, error };
    if (*sourceTopMost) return {};

    std::vector<ZOrderEntry> entries;
    entries.reserve(desiredOrder.size());
    for (const auto& token : desiredOrder) {
        if (!catalog_.Resolve(token))
            return { ZOrderSyncStatus::InvalidTarget, nullptr,
                     ERROR_INVALID_WINDOW_HANDLE };
        const auto topMost = ReadTopMost(token.hwnd, error);
        if (!topMost) return { ZOrderSyncStatus::Failed, nullptr, error };
        entries.push_back({ token, *topMost });
    }

    const ZOrderPlacement placement = PlanNormalZOrderPlacement(source, entries);
    if (placement.kind == ZOrderPlacementKind::NoOp) return {};

    HWND insertAfter = HWND_TOP;
    if (placement.kind == ZOrderPlacementKind::AfterWindow) {
        if (!catalog_.Resolve(placement.insertAfter))
            return { ZOrderSyncStatus::InvalidTarget, nullptr, ERROR_INVALID_WINDOW_HANDLE };
        const auto anchorTopMost = ReadTopMost(placement.insertAfter.hwnd, error);
        if (!anchorTopMost) return { ZOrderSyncStatus::Failed, nullptr, error };
        if (*anchorTopMost) return {};
        insertAfter = placement.insertAfter.hwnd;
    }

    if (!catalog_.Resolve(source))
        return { ZOrderSyncStatus::InvalidTarget, insertAfter, ERROR_INVALID_WINDOW_HANDLE };
    const auto currentSourceTopMost = ReadTopMost(source.hwnd, error);
    if (!currentSourceTopMost) return { ZOrderSyncStatus::Failed, insertAfter, error };
    if (*currentSourceTopMost) return { ZOrderSyncStatus::NoOp, insertAfter, ERROR_SUCCESS };

    constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                           SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS;
    SetLastError(ERROR_SUCCESS);
    if (!setWindowPos(source.hwnd, insertAfter, 0, 0, 0, 0, flags)) {
        error = GetLastError();
        return { ZOrderSyncStatus::Failed, insertAfter,
                 error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error };
    }
    return { ZOrderSyncStatus::QueuedUnverified, insertAfter, ERROR_SUCCESS };
}

CommandResult WindowCommands::ToggleTopMost(
    const WindowToken& token, SetWindowPosFunction setWindowPos) const
{
    if (!setWindowPos) return CommandResult::Failed;
    if (!catalog_.Resolve(token)) return CommandResult::InvalidTarget;

    DWORD error{};
    const auto wasTopMost = ReadTopMost(token.hwnd, error);
    if (!wasTopMost) return CommandResult::Failed;
    const bool requestedTopMost = !*wasTopMost;

    constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                           SWP_ASYNCWINDOWPOS;
    if (!setWindowPos(token.hwnd, requestedTopMost ? HWND_TOPMOST : HWND_NOTOPMOST,
                      0, 0, 0, 0, flags))
        return CommandResult::Failed;
    return CommandResult::Pending;
}

CommandResult WindowCommands::RequestClose(const WindowToken& token) const
{
    if (!catalog_.Resolve(token)) return CommandResult::InvalidTarget;
    return PostMessageW(token.hwnd, WM_CLOSE, 0, 0) ? CommandResult::Success : CommandResult::Failed;
}

std::optional<std::wstring> WindowCommands::ReadTitle(const WindowToken& token) const
{
    if (!catalog_.Resolve(token)) return std::nullopt;

    SetLastError(ERROR_SUCCESS);
    const int length = GetWindowTextLengthW(token.hwnd);
    if (length == 0 && GetLastError() != ERROR_SUCCESS) return std::nullopt;

    std::wstring title(static_cast<std::size_t>(length) + 1, L'\0');
    SetLastError(ERROR_SUCCESS);
    const int copied = GetWindowTextW(token.hwnd, title.data(), static_cast<int>(title.size()));
    if (copied == 0 && GetLastError() != ERROR_SUCCESS) return std::nullopt;
    title.resize(static_cast<std::size_t>(copied));
    return title;
}

TitleCommandResult WindowCommands::SetTitle(
    const WindowToken& token, std::wstring_view title,
    SendMessageTimeoutFunction sendMessageTimeout) const
{
    if (!sendMessageTimeout)
        return { TitleCommandStatus::Failed, ERROR_INVALID_PARAMETER };
    if (!catalog_.Resolve(token))
        return { TitleCommandStatus::InvalidTarget, ERROR_INVALID_WINDOW_HANDLE };

    std::wstring terminatedTitle(title);
    DWORD_PTR messageResult{};
    constexpr UINT flags = SMTO_ABORTIFHUNG | SMTO_BLOCK;
    constexpr UINT timeoutMs = 250;
    SetLastError(ERROR_SUCCESS);
    if (sendMessageTimeout(token.hwnd, WM_SETTEXT, 0,
                           reinterpret_cast<LPARAM>(terminatedTitle.c_str()),
                           flags, timeoutMs, &messageResult)) {
        return messageResult != 0
            ? TitleCommandResult{ TitleCommandStatus::Success, ERROR_SUCCESS }
            : TitleCommandResult{ TitleCommandStatus::Failed, ERROR_GEN_FAILURE };
    }

    const DWORD error = GetLastError();
    return error == ERROR_SUCCESS
        ? TitleCommandResult{ TitleCommandStatus::TimedOut, ERROR_TIMEOUT }
        : TitleCommandResult{ TitleCommandStatus::Failed, error };
}
}
