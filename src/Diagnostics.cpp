#include "Diagnostics.h"
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>

namespace alttabc
{
namespace
{
std::mutex logMutex;
std::ofstream logStream;

std::wstring LogPath()
{
    wchar_t directory[MAX_PATH]{};
    const DWORD length = GetTempPathW(MAX_PATH, directory);
    if (!length || length >= MAX_PATH) return L"AltTabC-diagnostics.log";
    return std::wstring(directory, length) + L"AltTabC-diagnostics.log";
}

std::string EncodeUtf8(std::wstring_view text)
{
    if (text.empty()) return {};
    const int sourceLength = static_cast<int>(text.size());
    const int byteCount = WideCharToMultiByte(CP_UTF8, 0, text.data(), sourceLength,
                                               nullptr, 0, nullptr, nullptr);
    if (byteCount <= 0) return {};
    std::string encoded(static_cast<std::size_t>(byteCount), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, text.data(), sourceLength, encoded.data(), byteCount,
                            nullptr, nullptr) != byteCount)
        return {};
    return encoded;
}

bool EnsureLogOpen()
{
    if (logStream.is_open() && logStream.good()) return true;
    if (logStream.is_open()) logStream.close();
    logStream.clear();
    logStream.open(std::filesystem::path(LogPath()), std::ios::binary | std::ios::app);
    return logStream.good();
}
}

bool Diagnostics::Enabled()
{
    wchar_t value[8]{};
    return GetEnvironmentVariableW(L"ALTTABC_DIAGNOSTICS", value, 8) > 0 && value[0] != L'0';
}

void Diagnostics::Log(std::wstring_view category, std::wstring_view detail)
{
    if (!Enabled()) return;
    std::lock_guard lock(logMutex);
    if (!EnsureLogOpen()) return;
    std::wstring line = std::to_wstring(GetTickCount64());
    line.append(L" ").append(category).append(L" ").append(detail).append(L"\n");
    const std::string encoded = EncodeUtf8(line);
    if (encoded.empty()) return;
    logStream.write(encoded.data(), static_cast<std::streamsize>(encoded.size()));
    logStream.flush();
    if (!logStream) {
        logStream.close();
        logStream.clear();
    }
}

void Diagnostics::Shutdown()
{
    std::lock_guard lock(logMutex);
    if (logStream.is_open()) logStream.close();
    logStream.clear();
}
}
