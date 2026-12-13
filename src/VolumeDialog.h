#pragma once
#include "WindowAudio.h"

namespace alttabc
{
// Uses the same modal input ownership as the rename prompt. Changes are immediate.
bool ShowVolumeDialog(HWND owner, const std::wstring& title, WindowAudio& audio);
}
