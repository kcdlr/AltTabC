#pragma once
#include <windows.h>
#include <cstdint>

namespace alttabc
{
struct ForegroundStamp
{
    ULONGLONG occurredAt{};
};

[[nodiscard]] constexpr ULONGLONG ExpandEventTick(DWORD eventTick, ULONGLONG now) noexcept
{
    constexpr ULONGLONG wrap = 1ull << 32;
    constexpr ULONGLONG halfWrap = wrap >> 1;
    ULONGLONG result = (now & ~(wrap - 1)) | eventTick;
    if (result > now && result - now > halfWrap) result -= wrap;
    else if (now > result && now - result > halfWrap) result += wrap;
    return result;
}
}
