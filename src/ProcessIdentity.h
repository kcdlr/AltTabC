#pragma once
#include "UniqueHandles.h"
#include <optional>

namespace alttabc
{
// A PID can be reused. Query the live process each time its identity matters.
[[nodiscard]] inline std::optional<FILETIME> QueryProcessCreationTime(DWORD processId) noexcept
{
    UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId));
    if (!process) return std::nullopt;

    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(process.get(), &creation, &exit, &kernel, &user)) return std::nullopt;
    return creation;
}
}
