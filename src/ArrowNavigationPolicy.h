#pragma once
#include "CoreTypes.h"
#include <algorithm>
#include <cstddef>

namespace alttabc
{
[[nodiscard]] constexpr unsigned ArrowKeyBit(DWORD virtualKey) noexcept
{
    switch (virtualKey) {
    case VK_LEFT: return 1u << 0;
    case VK_RIGHT: return 1u << 1;
    case VK_UP: return 1u << 2;
    case VK_DOWN: return 1u << 3;
    default: return 0;
    }
}

[[nodiscard]] constexpr bool IsArrowVirtualKey(DWORD virtualKey) noexcept
{
    return ArrowKeyBit(virtualKey) != 0;
}

struct SuppressedArrowKeyLedger
{
    unsigned held{};

    [[nodiscard]] constexpr bool Contains(DWORD virtualKey) const noexcept
    {
        return (held & ArrowKeyBit(virtualKey)) != 0;
    }
    constexpr void SuppressDown(DWORD virtualKey) noexcept { held |= ArrowKeyBit(virtualKey); }
    [[nodiscard]] constexpr bool ConsumeUp(DWORD virtualKey) noexcept
    {
        const unsigned bit = ArrowKeyBit(virtualKey);
        const bool suppressed = (held & bit) != 0;
        held &= ~bit;
        return suppressed;
    }
};

[[nodiscard]] constexpr UINT ArrowNavigationMessage(DWORD virtualKey) noexcept
{
    switch (virtualKey) {
    case VK_LEFT: return WM_APP_ARROW_LEFT;
    case VK_RIGHT: return WM_APP_ARROW_RIGHT;
    case VK_UP: return WM_APP_ARROW_UP;
    case VK_DOWN: return WM_APP_ARROW_DOWN;
    default: return 0;
    }
}

[[nodiscard]] constexpr DWORD ArrowVirtualKeyFromMessage(UINT message) noexcept
{
    switch (message) {
    case WM_APP_ARROW_LEFT: return VK_LEFT;
    case WM_APP_ARROW_RIGHT: return VK_RIGHT;
    case WM_APP_ARROW_UP: return VK_UP;
    case WM_APP_ARROW_DOWN: return VK_DOWN;
    default: return 0;
    }
}

struct ArrowMessageContext
{
    bool pointerActive{};
};

[[nodiscard]] constexpr LPARAM PackArrowMessageContext(bool pointerActive) noexcept
{
    return static_cast<LPARAM>(pointerActive);
}

[[nodiscard]] constexpr ArrowMessageContext UnpackArrowMessageContext(LPARAM payload) noexcept
{
    return { (payload & 1) != 0 };
}

[[nodiscard]] constexpr std::size_t NextGridArrowIndex(DWORD virtualKey,
                                                       std::size_t selected,
                                                       std::size_t count,
                                                       std::size_t columns) noexcept
{
    if (count == 0) return 0;
    selected = (std::min)(selected, count - 1);
    columns = (std::min)((std::max)(columns, std::size_t{ 1 }), count);
    const std::size_t column = selected % columns;
    switch (virtualKey) {
    case VK_LEFT: return selected == 0 ? count - 1 : selected - 1;
    case VK_RIGHT: return selected == count - 1 ? 0 : selected + 1;
    case VK_UP:
        return selected >= columns ? selected - columns
                                   : column + ((count - 1 - column) / columns) * columns;
    case VK_DOWN: return selected < count - columns ? selected + columns : column;
    default: return selected;
    }
}
}
