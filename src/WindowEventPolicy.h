#pragma once
#include <windows.h>

namespace alttabc
{
constexpr DWORD kFirstObservedObjectEvent = EVENT_OBJECT_CREATE;
constexpr DWORD kLastObservedObjectEvent = EVENT_OBJECT_UNCLOAKED;

[[nodiscard]] constexpr bool IsCatalogRefreshEvent(DWORD event) noexcept
{
    switch (event) {
    case EVENT_OBJECT_CREATE:
    case EVENT_OBJECT_DESTROY:
    case EVENT_OBJECT_SHOW:
    case EVENT_OBJECT_HIDE:
    case EVENT_OBJECT_REORDER:
    case EVENT_OBJECT_NAMECHANGE:
    case EVENT_OBJECT_PARENTCHANGE:
    case EVENT_OBJECT_CLOAKED:
    case EVENT_OBJECT_UNCLOAKED:
        return true;
    default:
        return false;
    }
}
}
