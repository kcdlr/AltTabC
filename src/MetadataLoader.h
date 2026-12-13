#pragma once
#include "CoreTypes.h"
#include "UniqueHandles.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace alttabc
{
struct MetadataResult
{
    WindowToken token;
    UniqueIcon icon;
    std::optional<FILETIME> creationTime;
};

class MetadataLoader
{
public:
    explicit MetadataLoader(HWND destination, HICON (*loadIcon)(HWND) = LoadIcon);
    ~MetadataLoader();
    bool Start();
    void Stop();
    void Request(const WindowToken& token);
    void Invalidate(HWND hwnd);
    void Retain(const std::vector<WindowToken>& tokens);

private:
    void Run();
    static HICON LoadIcon(HWND hwnd);
    HWND destination_{};
    HICON (*loadIcon_)(HWND);
    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<WindowToken> queue_;
    bool stopping_{};
};
}
