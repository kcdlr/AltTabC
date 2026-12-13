#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

namespace alttabc
{
class GdiPlusSession
{
public:
    GdiPlusSession() = default;
    ~GdiPlusSession() { Stop(); }
    GdiPlusSession(const GdiPlusSession&) = delete;
    GdiPlusSession& operator=(const GdiPlusSession&) = delete;
    bool Start()
    {
        if (token_) return true;
        Gdiplus::GdiplusStartupInput input;
        return Gdiplus::GdiplusStartup(&token_, &input, nullptr) == Gdiplus::Ok;
    }
    void Stop() noexcept
    {
        if (token_) { Gdiplus::GdiplusShutdown(token_); token_ = 0; }
    }
private:
    ULONG_PTR token_{};
};
}
