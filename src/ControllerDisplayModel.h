#pragma once
#include "CoreTypes.h"
#include <algorithm>
#include <cwctype>
#include <utility>

namespace alttabc
{
[[nodiscard]] inline std::size_t SelectReplacementIndex(
    const std::vector<WindowItem>& items, std::size_t current,
    const std::optional<WindowToken>& preferred,
    const std::optional<std::size_t>& fallback)
{
    if (items.empty()) return 0;
    if (preferred) {
        const auto found = std::find_if(items.begin(), items.end(),
            [&](const WindowItem& item) { return item.token == *preferred; });
        if (found != items.end()) current = static_cast<std::size_t>(found - items.begin());
        else if (fallback) current = *fallback;
    } else if (fallback) {
        current = *fallback;
    }
    return (std::min)(current, items.size() - 1);
}

class ControllerDisplayModel
{
public:
    void Replace(std::vector<WindowItem> items,
                 std::optional<WindowToken> preferred = std::nullopt,
                 std::optional<std::size_t> fallbackIndex = std::nullopt)
    {
        snapshot_.items = std::move(items);
        snapshot_.selected = SelectReplacementIndex(
            snapshot_.items, snapshot_.selected, preferred, fallbackIndex);
    }

    void BeginCycle(std::size_t foregroundIndex, bool forward) noexcept
    {
        if (snapshot_.items.empty()) return;
        snapshot_.selected = foregroundIndex < snapshot_.items.size() ? foregroundIndex : 0;
        Advance(forward);
    }

    void Advance(bool forward) noexcept
    {
        const std::size_t count = snapshot_.items.size();
        if (!count) return;
        snapshot_.selected = forward ? (snapshot_.selected + 1) % count
                                     : (snapshot_.selected + count - 1) % count;
    }

    void Clear() noexcept
    {
        snapshot_.items.clear();
        snapshot_.selected = 0;
    }

    void SelectIndex(std::size_t index) noexcept
    {
        if (index < snapshot_.items.size()) snapshot_.selected = index;
    }

    [[nodiscard]] const OverlaySnapshot& Snapshot() const noexcept { return snapshot_; }
    [[nodiscard]] std::size_t Count() const noexcept { return snapshot_.items.size(); }
    [[nodiscard]] std::size_t SelectedIndex() const noexcept { return snapshot_.selected; }
    [[nodiscard]] std::optional<WindowToken> SelectedToken() const
    {
        if (snapshot_.selected >= snapshot_.items.size()) return std::nullopt;
        return snapshot_.items[snapshot_.selected].token;
    }
    [[nodiscard]] std::optional<std::size_t> IndexOf(const WindowToken& token) const
    {
        const auto found = std::find_if(snapshot_.items.begin(), snapshot_.items.end(),
            [&](const WindowItem& item) { return item.token == token; });
        if (found == snapshot_.items.end()) return std::nullopt;
        return static_cast<std::size_t>(found - snapshot_.items.begin());
    }
    [[nodiscard]] std::optional<std::size_t> FindByTitleChar(
        wchar_t ch, std::size_t startAfter) const
    {
        const std::size_t count = snapshot_.items.size();
        if (!count) return std::nullopt;
        const wchar_t upper = static_cast<wchar_t>(towupper(ch));
        for (std::size_t i = 1; i <= count; ++i) {
            const std::size_t index = (startAfter + i) % count;
            const auto& title = snapshot_.items[index].title;
            if (!title.empty() && static_cast<wchar_t>(towupper(title[0])) == upper)
                return index;
        }
        return std::nullopt;
    }

private:
    OverlaySnapshot snapshot_;
};
}
