#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <memory>
#include <type_traits>
#include <utility>

namespace alttabc
{
struct IconDeleter
{
    void operator()(HICON icon) const noexcept { DestroyIcon(icon); }
};

using UniqueIcon = std::unique_ptr<std::remove_pointer_t<HICON>, IconDeleter>;

class UniqueHandle
{
public:
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE value) : value_(value) {}
    ~UniqueHandle() { reset(); }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    UniqueHandle(UniqueHandle&& other) noexcept : value_(std::exchange(other.value_, nullptr)) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept { if (this != &other) reset(std::exchange(other.value_, nullptr)); return *this; }
    void reset(HANDLE value = nullptr) noexcept { if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); value_ = value; }
    [[nodiscard]] HANDLE get() const noexcept { return value_; }
    [[nodiscard]] explicit operator bool() const noexcept { return value_ && value_ != INVALID_HANDLE_VALUE; }
private:
    HANDLE value_{};
};

class UniqueMenu
{
public:
    explicit UniqueMenu(HMENU menu = nullptr) : menu_(menu) {}
    ~UniqueMenu() { if (menu_) DestroyMenu(menu_); }
    UniqueMenu(const UniqueMenu&) = delete;
    UniqueMenu& operator=(const UniqueMenu&) = delete;
    UniqueMenu(UniqueMenu&& other) noexcept : menu_(other.release()) {}
    [[nodiscard]] HMENU get() const noexcept { return menu_; }
    [[nodiscard]] HMENU release() noexcept { return std::exchange(menu_, nullptr); }
private:
    HMENU menu_{};
};

class UniqueThumbnail
{
public:
    UniqueThumbnail() = default;
    explicit UniqueThumbnail(HTHUMBNAIL value) : value_(value) {}
    ~UniqueThumbnail() { reset(); }
    UniqueThumbnail(const UniqueThumbnail&) = delete;
    UniqueThumbnail& operator=(const UniqueThumbnail&) = delete;
    UniqueThumbnail(UniqueThumbnail&& other) noexcept : value_(std::exchange(other.value_, nullptr)) {}
    UniqueThumbnail& operator=(UniqueThumbnail&& other) noexcept { if (this != &other) reset(std::exchange(other.value_, nullptr)); return *this; }
    void reset(HTHUMBNAIL value = nullptr) noexcept { if (value_) DwmUnregisterThumbnail(value_); value_ = value; }
    [[nodiscard]] HTHUMBNAIL get() const noexcept { return value_; }
private:
    HTHUMBNAIL value_{};
};
}
