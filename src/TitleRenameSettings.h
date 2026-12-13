#pragma once

#include <windows.h>

namespace alttabc
{
[[nodiscard]] bool LoadNativeTitleRenameSetting() noexcept;
[[nodiscard]] LSTATUS SaveNativeTitleRenameSetting(bool enabled) noexcept;
}
