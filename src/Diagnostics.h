#pragma once
#include <windows.h>
#include <string_view>

namespace alttabc
{
class Diagnostics
{
public:
    static bool Enabled();
    static void Log(std::wstring_view category, std::wstring_view detail);
    static void Shutdown();
};
}
