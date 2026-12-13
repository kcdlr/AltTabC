#include "OverlayView.h"
#include "Diagnostics.h"
#include <dwmapi.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <format>

namespace alttabc
{
namespace
{
constexpr wchar_t kClassName[] = L"AltTabC.Overlay";

std::wstring_view ThumbnailStageName(ThumbnailFailureStage stage)
{
    switch (stage) {
    case ThumbnailFailureStage::Register: return L"register";
    case ThumbnailFailureStage::Query: return L"query";
    case ThumbnailFailureStage::Update: return L"update";
    }
    return L"unknown";
}

COLORREF Background(bool light) { return light ? RGB(243, 243, 243) : RGB(42, 42, 42); }
COLORREF Card(bool light) { return light ? RGB(252, 252, 252) : RGB(31, 31, 31); }
COLORREF Text(bool light) { return light ? RGB(25, 25, 25) : RGB(240, 240, 240); }
bool IsLightTheme()
{
    DWORD value{}, size = sizeof(value), type{};
    HKEY key{};
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_READ, &key) != ERROR_SUCCESS)
        return false;
    const LONG result = RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type,
                                         reinterpret_cast<BYTE*>(&value), &size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && type == REG_DWORD && value != 0;
}

Gdiplus::Color ColorFromRef(COLORREF color)
{
    return Gdiplus::Color(255, GetRValue(color), GetGValue(color), GetBValue(color));
}

void AddRoundedRectangle(Gdiplus::GraphicsPath& path, const RECT& rectangle, int radius)
{
    const Gdiplus::REAL left = static_cast<Gdiplus::REAL>(rectangle.left);
    const Gdiplus::REAL top = static_cast<Gdiplus::REAL>(rectangle.top);
    const Gdiplus::REAL right = static_cast<Gdiplus::REAL>(rectangle.right);
    const Gdiplus::REAL bottom = static_cast<Gdiplus::REAL>(rectangle.bottom);
    const Gdiplus::REAL diameter = static_cast<Gdiplus::REAL>((std::max)(2, radius * 2));
    path.AddArc(left, top, diameter, diameter, 180.0F, 90.0F);
    path.AddArc(right - diameter, top, diameter, diameter, 270.0F, 90.0F);
    path.AddArc(right - diameter, bottom - diameter, diameter, diameter, 0.0F, 90.0F);
    path.AddArc(left, bottom - diameter, diameter, diameter, 90.0F, 90.0F);
    path.CloseFigure();
}

void DrawCloseButton(Gdiplus::Graphics& graphics, const RECT& button,
                     const Gdiplus::GraphicsPath& cardPath, double scale,
                     bool light, bool hovered, bool pressed)
{
    if (hovered) {
        const auto state = graphics.Save();
        graphics.SetClip(&cardPath, Gdiplus::CombineModeIntersect);
        Gdiplus::SolidBrush background(ColorFromRef(pressed ? RGB(190, 15, 29) : RGB(232, 17, 35)));
        graphics.FillRectangle(&background, static_cast<Gdiplus::REAL>(button.left),
            static_cast<Gdiplus::REAL>(button.top),
            static_cast<Gdiplus::REAL>(button.right - button.left),
            static_cast<Gdiplus::REAL>(button.bottom - button.top));
        graphics.Restore(state);
    }
    const auto centerX = static_cast<Gdiplus::REAL>((button.left + button.right) / 2.0);
    const auto centerY = static_cast<Gdiplus::REAL>((button.top + button.bottom) / 2.0);
    const auto halfGlyph = static_cast<Gdiplus::REAL>(6.0 * scale);
    Gdiplus::Pen glyph(ColorFromRef(hovered ? RGB(255, 255, 255) : Text(light)),
                      static_cast<Gdiplus::REAL>(1.5 * scale));
    graphics.DrawLine(&glyph, centerX - halfGlyph, centerY - halfGlyph,
                     centerX + halfGlyph, centerY + halfGlyph);
    graphics.DrawLine(&glyph, centerX + halfGlyph, centerY - halfGlyph,
                     centerX - halfGlyph, centerY + halfGlyph);
}

class PaintBuffer
{
public:
    PaintBuffer(HDC target, int width, int height)
    {
        if (width <= 0 || height <= 0) return;
        dc_ = CreateCompatibleDC(target);
        if (!dc_) return;
        bitmap_ = CreateCompatibleBitmap(target, width, height);
        if (!bitmap_) return;
        previous_ = SelectObject(dc_, bitmap_);
        if (!previous_ || previous_ == HGDI_ERROR) previous_ = nullptr;
    }

    ~PaintBuffer()
    {
        if (previous_) SelectObject(dc_, previous_);
        if (bitmap_) DeleteObject(bitmap_);
        if (dc_) DeleteDC(dc_);
    }

    PaintBuffer(const PaintBuffer&) = delete;
    PaintBuffer& operator=(const PaintBuffer&) = delete;

    [[nodiscard]] HDC Get() const noexcept { return previous_ ? dc_ : nullptr; }

private:
    HDC dc_{};
    HBITMAP bitmap_{};
    HGDIOBJ previous_{};
};
}

OverlayView::~OverlayView() { Shutdown(); }

bool OverlayView::Initialize(HINSTANCE instance, OverlaySink& sink)
{
    instance_ = instance;
    sink_ = &sink;
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            kClassName, L"AltTabC", WS_POPUP, 0, 0, 0, 0,
                            nullptr, nullptr, instance, this);
    if (!hwnd_) return false;
    const int corner = 2;
    DwmSetWindowAttribute(hwnd_, 33, &corner, sizeof(corner));
    return true;
}

void OverlayView::Shutdown()
{
    Hide();
    if (hwnd_) { DestroyWindow(hwnd_); hwnd_ = nullptr; }
    if (instance_) UnregisterClassW(kClassName, instance_);
    icons_.clear();
}

bool OverlayView::Show(const OverlaySnapshot& snapshot, HWND anchor)
{
    Diagnostics::Log(L"overlay-show", L"begin");
    if (!hwnd_ || snapshot.items.empty()) return false;
    snapshot_ = snapshot;
    PruneTransientState();
    RebuildLayout(anchor);
    SetWindowPos(hwnd_, HWND_TOPMOST, layout_.panelX, layout_.panelY, layout_.panelW, layout_.panelH,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    visible_ = true;
    RefreshHoverFromCursor();
    RebuildThumbnails();
    InvalidateRect(hwnd_, nullptr, FALSE);
    ScheduleFeedbackTimer();
    Diagnostics::Log(L"overlay-show", L"complete");
    return true;
}

void OverlayView::Update(const OverlaySnapshot& snapshot)
{
    if (!visible_) return;
    snapshot_ = snapshot;
    if (snapshot_.items.empty()) { Hide(); return; }
    PruneTransientState();
    HWND anchor = snapshot_.items[snapshot_.selected < snapshot_.items.size() ? snapshot_.selected : 0].token.hwnd;
    RebuildLayout(anchor);
    RebuildThumbnails();
    ScheduleFeedbackTimer();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void OverlayView::Hide()
{
    if (!hwnd_) return;
    Diagnostics::Log(L"overlay-hide", std::format(L"begin visible={} nativeVisible={} thumbnails={}",
        visible_, IsWindowVisible(hwnd_) != FALSE, thumbnails_.size()));
    EndMiddleClick();
    EndPointer();
    visible_ = false;
    UpdateHover(std::nullopt);
    TRACKMOUSEEVENT tracking{ sizeof(tracking), TME_CANCEL | TME_LEAVE, hwnd_, 0 };
    TrackMouseEvent(&tracking);
    KillTimer(hwnd_, TIMER_FEEDBACK);
    KillTimer(hwnd_, TIMER_THUMBNAIL_RETRY);
    thumbnails_.clear();
    ShowWindow(hwnd_, SW_HIDE);
    feedback_.clear();
    Diagnostics::Log(L"overlay-hide", std::format(L"complete nativeVisible={} thumbnails={}",
        IsWindowVisible(hwnd_) != FALSE, thumbnails_.size()));
}

void OverlayView::ApplyMetadata(const WindowToken& token, UniqueIcon icon)
{
    if (icon)
        icons_.insert_or_assign(token.hwnd, IconEntry{ token, std::move(icon) });
    else
        icons_.erase(token.hwnd);
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void OverlayView::RetainMetadata(const std::vector<WindowToken>& tokens)
{
    std::erase_if(icons_, [&](const auto& pair) {
        return std::none_of(tokens.begin(), tokens.end(), [&](const WindowToken& token) {
            return token == pair.second.token && FingerprintsCompatible(token, pair.second.token);
        });
    });
}

void OverlayView::SetSelected(std::size_t selected)
{
    if (!visible_ || snapshot_.items.empty()) return;
    const std::size_t oldPageStart = pageStart_;
    snapshot_.selected = (std::min)(selected, snapshot_.items.size() - 1);
    if (PointerActive()) {
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    const bool layoutChanged = RebuildLayout(snapshot_.items[snapshot_.selected].token.hwnd);
    if (layoutChanged || oldPageStart != pageStart_) RebuildThumbnails();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void OverlayView::ShowFeedback(const WindowToken& token, std::wstring text, DWORD durationMs)
{
    feedback_[token.hwnd] = { std::move(text), GetTickCount64() + durationMs };
    InvalidateFeedback(token.hwnd);
    ScheduleFeedbackTimer();
}

std::vector<WindowToken> OverlayView::VisibleTokens() const
{
    std::vector<WindowToken> result;
    const std::size_t end = (std::min)(snapshot_.items.size(), pageStart_ + static_cast<std::size_t>((std::max)(0, layout_.pageSize)));
    result.reserve(end - pageStart_);
    for (std::size_t index = pageStart_; index < end; ++index) result.push_back(snapshot_.items[index].token);
    return result;
}

bool OverlayView::RebuildLayout(HWND anchor)
{
    if (!hwnd_) return false;
    HMONITOR monitor = MonitorFromWindow(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{ sizeof(info) };
    GetMonitorInfoW(monitor, &info);
    UINT dpi = 96;
    if (const HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        if (const auto getDpi = reinterpret_cast<UINT(WINAPI*)(HWND)>(GetProcAddress(user32, "GetDpiForWindow"))) {
            if (const UINT anchorDpi = getDpi(anchor)) dpi = anchorDpi;
        }
    }
    const bool changed = !layoutValid_ || monitor_ != monitor || dpi_ != dpi ||
        layoutItemCount_ != snapshot_.items.size() ||
        !EqualRect(&workArea_, &info.rcWork);
    if (changed) {
        layout_ = AltWindowCycleLogic::ComputeOverlayLayout(info.rcWork,
            static_cast<int>(snapshot_.items.size()), dpi / 96.0);
        monitor_ = monitor;
        workArea_ = info.rcWork;
        layoutValid_ = true;
        dpi_ = dpi;
        layoutItemCount_ = snapshot_.items.size();
    }
    pageStart_ = static_cast<std::size_t>(AltWindowCycleLogic::PageStartForSelection(
        static_cast<int>(snapshot_.selected), static_cast<int>(snapshot_.items.size()), layout_.pageSize));
    if (changed)
        SetWindowPos(hwnd_, nullptr, layout_.panelX, layout_.panelY, layout_.panelW, layout_.panelH,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    RefreshHoverFromCursor();
    return changed;
}

RECT OverlayView::TileRectForIndex(std::size_t absoluteIndex) const
{
    if (absoluteIndex < pageStart_) return {};
    return AltWindowCycleLogic::TileRect(layout_, static_cast<int>(absoluteIndex - pageStart_));
}

RECT OverlayView::CloseButtonRectForIndex(std::size_t absoluteIndex) const
{
    const RECT tile = TileRectForIndex(absoluteIndex);
    const RECT header = AltWindowCycleLogic::HeaderRect(layout_, tile);
    const int insetSize = AltWindowCycleLogic::ScaledValue(layout_.scale, 28);
    // Extend toward the top/right while retaining the title space and lower edge.
    const int bottom = header.top + (layout_.headerH - insetSize) / 2 + insetSize;
    return { header.right - insetSize, tile.top, tile.right, bottom };
}

RECT OverlayView::TitleRectForIndex(std::size_t absoluteIndex) const
{
    RECT title = AltWindowCycleLogic::HeaderRect(layout_, TileRectForIndex(absoluteIndex));
    if (icons_.contains(snapshot_.items[absoluteIndex].token.hwnd))
        title.left += layout_.iconSize + AltWindowCycleLogic::ScaledValue(layout_.scale, 8);
    if (HoveredIndex() == static_cast<int>(absoluteIndex))
        title.right = CloseButtonRectForIndex(absoluteIndex).left -
            AltWindowCycleLogic::ScaledValue(layout_.scale, 8);
    return title;
}

RECT OverlayView::FeedbackRectForIndex(std::size_t absoluteIndex) const
{
    RECT badge = TileRectForIndex(absoluteIndex);
    badge.top = badge.bottom - AltWindowCycleLogic::ScaledValue(layout_.scale, 32);
    return badge;
}

void OverlayView::RebuildThumbnails()
{
    const std::size_t end = (std::min)(snapshot_.items.size(), pageStart_ + static_cast<std::size_t>((std::max)(0, layout_.pageSize)));
    std::vector<WindowToken> desired;
    desired.reserve(end - pageStart_);
    for (std::size_t index = pageStart_; index < end; ++index)
        desired.push_back(snapshot_.items[index].token);
    const auto removed = std::erase_if(thumbnails_, [&](const auto& pair) {
        return std::find(desired.begin(), desired.end(), pair.second.token) == desired.end();
    });
    ThumbnailAttemptStats totals;
    const ULONGLONG now = GetTickCount64();
    for (std::size_t index = pageStart_; index < end; ++index) {
        const auto& token = snapshot_.items[index].token;
        auto found = thumbnails_.find(token.hwnd);
        if (found == thumbnails_.end() || found->second.token != token) {
            if (found != thumbnails_.end()) thumbnails_.erase(found);
            auto inserted = thumbnails_.try_emplace(token.hwnd);
            found = inserted.first;
            found->second.token = token;
        }
        auto& entry = found->second;
        const RECT tile = TileRectForIndex(index);
        const RECT destination = AltWindowCycleLogic::PreviewRect(layout_, tile);
        const bool destinationChanged = entry.configured && !EqualRect(&entry.destination, &destination);
        if (destinationChanged && (entry.retry.Pending() || entry.retry.Exhausted())) {
            entry.retry.Reset();
            entry.nextRetryAt = 0;
        }
        if ((entry.retry.Pending() && entry.nextRetryAt > now) || entry.retry.Exhausted()) continue;
        if (entry.retry.Pending()) entry.retry.BeginRetry();
        const auto attempt = AttemptThumbnail(entry, destination, now);
        totals.added += attempt.added;
        totals.updated += attempt.updated;
        totals.failed += attempt.failed;
    }
    Diagnostics::Log(L"thumbnails", std::format(L"added={} removed={} updated={} failed={} active={}",
        totals.added, removed, totals.updated, totals.failed, thumbnails_.size()));
    ScheduleThumbnailRetryTimer();
}

OverlayView::ThumbnailAttemptStats OverlayView::AttemptThumbnail(
    ThumbnailEntry& entry, const RECT& destination, ULONGLONG now)
{
    ThumbnailAttemptStats stats;
    if (!entry.thumbnail.get()) {
        HTHUMBNAIL registered{};
        const HRESULT result = DwmRegisterThumbnail(hwnd_, entry.token.hwnd, &registered);
        if (FAILED(result)) {
            ++stats.failed;
            entry.configured = false;
            entry.hasAppliedCrop = false;
            RecordThumbnailFailure(entry, ThumbnailFailureStage::Register, result, {}, now);
            return stats;
        }
        entry.thumbnail.reset(registered);
        entry.configured = false;
        entry.hasAppliedCrop = false;
        ++stats.added;
    }

    SIZE source{};
    const HRESULT queryResult = DwmQueryThumbnailSourceSize(entry.thumbnail.get(), &source);
    const ThumbnailSourceMode sourceMode = SelectThumbnailSourceMode(queryResult, source);
    RECT sourceRect{};
    if (sourceMode == ThumbnailSourceMode::Cropped) {
        const RECT available{ 0, 0, source.cx, source.cy };
        sourceRect = AltWindowCycleLogic::CoverSource(destination, available);
        if (entry.configured && entry.hasAppliedCrop && EqualRect(&entry.destination, &destination) &&
            EqualRect(&entry.source, &sourceRect) &&
            entry.sourceSize.cx == source.cx && entry.sourceSize.cy == source.cy) {
            ClearThumbnailFailure(entry);
            return stats;
        }
    } else if (entry.configured && EqualRect(&entry.destination, &destination)) {
        ++stats.failed;
        RecordThumbnailFailure(entry, ThumbnailFailureStage::Query, queryResult, source, now);
        return stats;
    }

    DWM_THUMBNAIL_PROPERTIES properties{};
    properties.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY;
    properties.rcDestination = destination;
    properties.fVisible = TRUE;
    properties.opacity = 255;
    if (sourceMode == ThumbnailSourceMode::Cropped) {
        properties.dwFlags |= DWM_TNP_RECTSOURCE;
        properties.rcSource = sourceRect;
    }

    const HRESULT updateResult = DwmUpdateThumbnailProperties(entry.thumbnail.get(), &properties);
    if (FAILED(updateResult)) {
        ++stats.failed;
        entry.thumbnail.reset();
        entry.configured = false;
        entry.hasAppliedCrop = false;
        RecordThumbnailFailure(entry, ThumbnailFailureStage::Update, updateResult, source, now);
        return stats;
    }

    ++stats.updated;
    entry.destination = destination;
    entry.configured = true;
    if (sourceMode == ThumbnailSourceMode::Cropped) {
        entry.source = sourceRect;
        entry.sourceSize = source;
        entry.hasAppliedCrop = true;
        ClearThumbnailFailure(entry);
    } else {
        // Omitting DWM_TNP_RECTSOURCE uses the full source for a fresh
        // registration. An existing relationship keeps its last valid crop,
        // so retain the matching local state until the query recovers.
        ++stats.failed;
        RecordThumbnailFailure(entry, ThumbnailFailureStage::Query, queryResult, source, now);
    }
    return stats;
}

void OverlayView::RecordThumbnailFailure(ThumbnailEntry& entry, ThumbnailFailureStage stage,
                                         HRESULT result, SIZE source, ULONGLONG now)
{
    const unsigned attempt = entry.retry.AttemptNumber();
    entry.lastFailure = ThumbnailFailure{ stage, result };
    const ThumbnailRetryDecision retry = entry.retry.OnFailure();
    entry.nextRetryAt = retry.schedule ? now + retry.delayMs : 0;
    Diagnostics::Log(L"thumbnail-failure", std::format(
        L"hwnd={:#x} incarnation={} stage={} hr={:#010x} source={}x{} attempt={} retry={} delayMs={} exhausted={}",
        reinterpret_cast<std::uintptr_t>(entry.token.hwnd), entry.token.incarnation,
        ThumbnailStageName(stage), static_cast<unsigned long>(result), source.cx, source.cy,
        attempt, retry.retryNumber, retry.delayMs, retry.exhausted));
}

void OverlayView::ClearThumbnailFailure(ThumbnailEntry& entry)
{
    if (entry.lastFailure) {
        Diagnostics::Log(L"thumbnail-recovered", std::format(
            L"hwnd={:#x} incarnation={} previousStage={} previousHr={:#010x} attempt={}",
            reinterpret_cast<std::uintptr_t>(entry.token.hwnd), entry.token.incarnation,
            ThumbnailStageName(entry.lastFailure->stage),
            static_cast<unsigned long>(entry.lastFailure->error),
            entry.retry.AttemptNumber()));
    }
    entry.retry.Succeed();
    entry.nextRetryAt = 0;
    entry.lastFailure.reset();
}

void OverlayView::ScheduleThumbnailRetryTimer()
{
    if (!hwnd_) return;
    KillTimer(hwnd_, TIMER_THUMBNAIL_RETRY);
    if (!visible_) return;
    ULONGLONG next = MAXULONGLONG;
    for (const auto& [_, entry] : thumbnails_)
        if (entry.retry.Pending()) next = (std::min)(next, entry.nextRetryAt);
    if (next == MAXULONGLONG) return;
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG remaining = next > now ? next - now : 1;
    const UINT delay = static_cast<UINT>((std::min)(remaining,
        static_cast<ULONGLONG>(USER_TIMER_MAXIMUM)));
    SetTimer(hwnd_, TIMER_THUMBNAIL_RETRY, delay, nullptr);
}

void OverlayView::RetryThumbnails()
{
    if (!visible_) return;
    const ULONGLONG now = GetTickCount64();
    ThumbnailAttemptStats totals;
    const std::size_t end = (std::min)(snapshot_.items.size(), pageStart_ +
        static_cast<std::size_t>((std::max)(0, layout_.pageSize)));
    for (std::size_t index = pageStart_; index < end; ++index) {
        const auto found = thumbnails_.find(snapshot_.items[index].token.hwnd);
        if (found == thumbnails_.end() || !found->second.retry.Pending() ||
            found->second.nextRetryAt > now) continue;
        auto& entry = found->second;
        entry.retry.BeginRetry();
        entry.nextRetryAt = 0;
        const RECT destination = AltWindowCycleLogic::PreviewRect(layout_, TileRectForIndex(index));
        const auto attempt = AttemptThumbnail(entry, destination, now);
        totals.added += attempt.added;
        totals.updated += attempt.updated;
        totals.failed += attempt.failed;
    }
    Diagnostics::Log(L"thumbnail-retry", std::format(L"added={} updated={} failed={} active={}",
        totals.added, totals.updated, totals.failed, thumbnails_.size()));
    ScheduleThumbnailRetryTimer();
}

void OverlayView::RefreshThumbnail(HWND source)
{
    if (!visible_) return;
    const auto found = thumbnails_.find(source);
    if (found == thumbnails_.end()) return;
    found->second.ResetForRefresh();
    RebuildThumbnails();
}

void OverlayView::PruneTransientState()
{
    std::erase_if(feedback_, [&](const auto& pair) {
        return std::none_of(snapshot_.items.begin(), snapshot_.items.end(),
            [&](const WindowItem& item) { return item.token.hwnd == pair.first; });
    });
}

void OverlayView::ScheduleFeedbackTimer()
{
    if (!hwnd_) return;
    KillTimer(hwnd_, TIMER_FEEDBACK);
    if (!visible_ || feedback_.empty()) return;

    const ULONGLONG now = GetTickCount64();
    ULONGLONG nextExpiry = MAXULONGLONG;
    for (const auto& [_, feedback] : feedback_)
        nextExpiry = (std::min)(nextExpiry, feedback.second);
    const ULONGLONG remaining = nextExpiry > now ? nextExpiry - now : 1;
    const UINT delay = static_cast<UINT>((std::min)(remaining, static_cast<ULONGLONG>(USER_TIMER_MAXIMUM)));
    SetTimer(hwnd_, TIMER_FEEDBACK, delay, nullptr);
}

void OverlayView::InvalidateFeedback(HWND target)
{
    if (!visible_) return;
    const auto found = std::find_if(snapshot_.items.begin(), snapshot_.items.end(),
                                    [target](const WindowItem& item) { return item.token.hwnd == target; });
    if (found == snapshot_.items.end()) return;
    const std::size_t index = static_cast<std::size_t>(found - snapshot_.items.begin());
    const std::size_t pageEnd = pageStart_ + static_cast<std::size_t>((std::max)(0, layout_.pageSize));
    if (index < pageStart_ || index >= pageEnd) return;
    RECT badge = FeedbackRectForIndex(index);
    InvalidateRect(hwnd_, &badge, FALSE);
}

int OverlayView::HitTest(POINT point) const
{
    const std::size_t end = (std::min)(snapshot_.items.size(), pageStart_ + static_cast<std::size_t>((std::max)(0, layout_.pageSize)));
    for (std::size_t index = pageStart_; index < end; ++index) {
        RECT tile = TileRectForIndex(index);
        if (PtInRect(&tile, point)) return static_cast<int>(index);
    }
    return -1;
}

int OverlayView::HoveredIndex() const
{
    return visible_ && hoverPoint_ && !dragging_ ? HitTest(*hoverPoint_) : -1;
}

bool OverlayView::CloseButtonHovered(std::size_t index) const
{
    if (HoveredIndex() != static_cast<int>(index)) return false;
    const RECT button = CloseButtonRectForIndex(index);
    if (!PtInRect(&button, *hoverPoint_)) return false;
    const RECT tile = TileRectForIndex(index);
    const LONG dx = (std::max)(0L, hoverPoint_->x - (tile.right - layout_.radius));
    const LONG dy = (std::max)(0L, tile.top + layout_.radius - hoverPoint_->y);
    return dx * dx + dy * dy <= layout_.radius * layout_.radius;
}

void OverlayView::InvalidateHeader(int index)
{
    if (index < 0 || !hwnd_) return;
    RECT header = TileRectForIndex(static_cast<std::size_t>(index));
    header.bottom = header.top + layout_.headerH;
    InvalidateRect(hwnd_, &header, FALSE);
}

void OverlayView::UpdateHover(std::optional<POINT> point)
{
    const int previous = HoveredIndex();
    const bool previousButton = previous >= 0 && CloseButtonHovered(static_cast<std::size_t>(previous));
    hoverPoint_ = visible_ ? point : std::nullopt;
    if (hoverPoint_) {
        TRACKMOUSEEVENT tracking{ sizeof(tracking), TME_LEAVE, hwnd_, 0 };
        TrackMouseEvent(&tracking);
    }
    const int current = HoveredIndex();
    const bool currentButton = current >= 0 && CloseButtonHovered(static_cast<std::size_t>(current));
    if (previous == current && previousButton == currentButton) return;
    InvalidateHeader(previous);
    InvalidateHeader(current);
}

void OverlayView::RefreshHoverFromCursor()
{
    POINT screen{};
    if (!visible_ || !GetCursorPos(&screen) ||
        (GetCapture() != hwnd_ && GetAncestor(WindowFromPoint(screen), GA_ROOT) != hwnd_)) {
        UpdateHover(std::nullopt);
        return;
    }
    POINT client = screen;
    if (ScreenToClient(hwnd_, &client)) UpdateHover(client);
    else UpdateHover(std::nullopt);
}

void OverlayView::Paint()
{
    Diagnostics::Log(L"overlay-paint", L"begin");
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(hwnd_, &paint);
    RECT client{};
    GetClientRect(hwnd_, &client);
    PaintBuffer buffer(dc, client.right - client.left, client.bottom - client.top);
    const HDC surface = buffer.Get();
    PaintSurface(surface ? surface : dc);
    if (surface) {
        const int width = paint.rcPaint.right - paint.rcPaint.left;
        const int height = paint.rcPaint.bottom - paint.rcPaint.top;
        if (width > 0 && height > 0) {
            BitBlt(dc, paint.rcPaint.left, paint.rcPaint.top, width, height,
                   surface, paint.rcPaint.left, paint.rcPaint.top, SRCCOPY);
        }
    }
    EndPaint(hwnd_, &paint);
    Diagnostics::Log(L"overlay-paint", std::format(L"complete rect={},{},{},{} buffered={}",
        paint.rcPaint.left, paint.rcPaint.top, paint.rcPaint.right, paint.rcPaint.bottom, surface != nullptr));
}

void OverlayView::PaintSurface(HDC dc)
{
    const bool light = IsLightTheme();
    RECT client{};
    GetClientRect(hwnd_, &client);
    HBRUSH background = CreateSolidBrush(Background(light));
    FillRect(dc, &client, background);
    DeleteObject(background);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, Text(light));
    HFONT font = CreateFontW(-MulDiv(14, GetDeviceCaps(dc, LOGPIXELSY), 72), 0, 0, 0, FW_NORMAL,
                             FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, font);
    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    const std::size_t end = (std::min)(snapshot_.items.size(), pageStart_ + static_cast<std::size_t>((std::max)(0, layout_.pageSize)));
    for (std::size_t index = pageStart_; index < end; ++index) {
        const RECT tile = TileRectForIndex(index);
        const bool selected = index == snapshot_.selected;
        Gdiplus::GraphicsPath cardPath;
        AddRoundedRectangle(cardPath, tile, layout_.radius);
        Gdiplus::SolidBrush cardBrush(ColorFromRef(Card(light)));
        graphics.FillPath(&cardBrush, &cardPath);
        const COLORREF strokeColor = selected ? RGB(0, 120, 215) : (light ? RGB(215, 215, 215) : RGB(75, 75, 75));
        const Gdiplus::REAL strokeWidth = static_cast<Gdiplus::REAL>(selected ?
            (std::max)(2, AltWindowCycleLogic::ScaledValue(layout_.scale, 3)) : 1);
        Gdiplus::Pen cardPen(ColorFromRef(strokeColor), strokeWidth);
        const RECT header = AltWindowCycleLogic::HeaderRect(layout_, tile);
        if (const auto icon = icons_.find(snapshot_.items[index].token.hwnd); icon != icons_.end()) {
            DrawIconEx(dc, header.left, header.top + (layout_.headerH - layout_.iconSize) / 2,
                       icon->second.icon.get(), layout_.iconSize, layout_.iconSize, 0, nullptr, DI_NORMAL);
        }
        RECT title = TitleRectForIndex(index);
        DrawTextW(dc, snapshot_.items[index].title.c_str(), -1, &title,
                  DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (HoveredIndex() == static_cast<int>(index)) {
            const bool hovered = CloseButtonHovered(index);
            const bool pressed = pointerKind_ == PointerKind::Close && pointerSourceToken_ &&
                *pointerSourceToken_ == snapshot_.items[index].token &&
                FingerprintsCompatible(*pointerSourceToken_, snapshot_.items[index].token);
            DrawCloseButton(graphics, CloseButtonRectForIndex(index), cardPath, layout_.scale,
                            light, hovered, pressed);
        }
        graphics.DrawPath(&cardPen, &cardPath);
        if (const auto message = feedback_.find(snapshot_.items[index].token.hwnd); message != feedback_.end()) {
            RECT badge = FeedbackRectForIndex(index);
            HBRUSH shade = CreateSolidBrush(RGB(35, 35, 35));
            FillRect(dc, &badge, shade);
            DeleteObject(shade);
            SetTextColor(dc, RGB(255, 255, 255));
            DrawTextW(dc, message->second.first.c_str(), -1, &badge, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(dc, Text(light));
        }
        if (dragging_ && static_cast<int>(index) == pointerHover_) {
            HPEN dragPen = CreatePen(PS_DOT, 2, RGB(0, 153, 255));
            HGDIOBJ oldPen = SelectObject(dc, dragPen);
            HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
            Rectangle(dc, tile.left + 4, tile.top + 4, tile.right - 4, tile.bottom - 4);
            SelectObject(dc, oldBrush); SelectObject(dc, oldPen); DeleteObject(dragPen);
        }
    }
    SelectObject(dc, oldFont);
    DeleteObject(font);
}

bool OverlayView::EndPointer(bool releaseCapture)
{
    const bool hadPointer = pointerKind_ != PointerKind::None;
    const bool wasDragging = dragging_;
    pointerKind_ = PointerKind::None;
    pointerSource_ = -1;
    pointerHover_ = -1;
    pointerSourceToken_.reset();
    dragging_ = false;
    if (releaseCapture && GetCapture() == hwnd_) ReleaseCapture();
    if (hadPointer && hwnd_) {
        if (wasDragging) InvalidateRect(hwnd_, nullptr, FALSE);
        else InvalidateHeader(HoveredIndex());
    }
    return hadPointer;
}

void OverlayView::EndMiddleClick(bool releaseCapture)
{
    const bool wasActive = middleClick_.Active();
    middleClick_.Cancel();
    if (wasActive && releaseCapture && GetCapture() == hwnd_) ReleaseCapture();
}

LRESULT CALLBACK OverlayView::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    OverlayView* self = reinterpret_cast<OverlayView*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<OverlayView*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        if (!self) return FALSE;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    if (message == WM_NCDESTROY) {
        const LRESULT result = DefWindowProcW(hwnd, message, wParam, lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return result;
    }
    return self ? self->HandleMessage(hwnd, message, wParam, lParam)
                : DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT OverlayView::HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    switch (message) {
    case WM_PAINT: Paint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        if (pointerKind_ != PointerKind::None || middleClick_.Active()) return 0;
        UpdateHover(point);
        pointerKind_ = message == WM_LBUTTONDOWN ? PointerKind::Left : PointerKind::Right;
        pointerSource_ = HitTest(point); pointerHover_ = pointerSource_; pointerStart_ = point; dragging_ = false;
        if (pointerSource_ >= 0) {
            pointerSourceToken_ = snapshot_.items[static_cast<std::size_t>(pointerSource_)].token;
            if (message == WM_LBUTTONDOWN && CloseButtonHovered(static_cast<std::size_t>(pointerSource_))) {
                pointerKind_ = PointerKind::Close;
                InvalidateHeader(pointerSource_);
            }
            SetCapture(hwnd_);
            if (sink_) sink_->OnOverlayPointerBegin();
        }
        else pointerKind_ = PointerKind::None;
        return 0;
    case WM_MOUSEMOVE:
        if (pointerKind_ == PointerKind::Left && pointerSource_ >= 0 && GetCapture() == hwnd_) {
            const int dx = std::abs(point.x - pointerStart_.x), dy = std::abs(point.y - pointerStart_.y);
            if (!dragging_ && (dx >= GetSystemMetrics(SM_CXDRAG) || dy >= GetSystemMetrics(SM_CYDRAG))) dragging_ = true;
            if (dragging_) { pointerHover_ = HitTest(point); InvalidateRect(hwnd_, nullptr, FALSE); }
        }
        UpdateHover(point);
        return 0;
    case WM_MOUSELEAVE:
        // Refreshing here can immediately rearm leave tracking outside the client
        // (including during capture), flooding the queue and starving WM_PAINT.
        // Resume tracking when the next mouse move or layout/show refresh arrives.
        UpdateHover(std::nullopt);
        return 0;
    case WM_LBUTTONUP: {
        if (pointerKind_ != PointerKind::Left && pointerKind_ != PointerKind::Close) return 0;
        UpdateHover(point);
        const bool closing = pointerKind_ == PointerKind::Close;
        const int target = HitTest(point); const bool dragged = dragging_;
        const auto sourceToken = pointerSourceToken_;
        const auto targetToken = target >= 0 ? std::optional(snapshot_.items[static_cast<std::size_t>(target)].token) : std::nullopt;
        const bool closeCompleted = closing && sourceToken && targetToken == sourceToken &&
            FingerprintsCompatible(*sourceToken, *targetToken) &&
            CloseButtonHovered(static_cast<std::size_t>(target));
        const bool completed = EndPointer();
        if (completed && sink_) {
            PointerCompletion completion;
            completion.source = sourceToken;
            completion.target = targetToken;
            if (closeCompleted)
                completion.kind = PointerCompletionKind::Close;
            else if (!closing && dragged && sourceToken && targetToken && *sourceToken != *targetToken)
                completion.kind = PointerCompletionKind::Reorder;
            else if (!closing && !dragged && sourceToken && targetToken == sourceToken)
                completion.kind = PointerCompletionKind::Click;
            sink_->OnOverlayPointerCompleted(completion);
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        if (pointerKind_ != PointerKind::Right) return 0;
        const int target = HitTest(point);
        const auto token = pointerSourceToken_;
        const auto targetToken = target >= 0 ? std::optional(snapshot_.items[static_cast<std::size_t>(target)].token) : std::nullopt;
        POINT screen = point; ClientToScreen(hwnd_, &screen);
        const bool completed = EndPointer();
        if (completed && sink_) {
            PointerCompletion completion;
            completion.source = token;
            completion.target = targetToken;
            completion.screenPoint = screen;
            if (token && targetToken == token) completion.kind = PointerCompletionKind::ContextMenu;
            sink_->OnOverlayPointerCompleted(completion);
        }
        return 0;
    }
    case WM_MBUTTONDOWN: {
        if (pointerKind_ != PointerKind::None || middleClick_.Active()) return 0;
        const int source = HitTest(point);
        if (source < 0) return 0;
        middleClick_.Begin(snapshot_.items[static_cast<std::size_t>(source)].token);
        SetCapture(hwnd_);
        return 0;
    }
    case WM_MBUTTONUP: {
        if (!middleClick_.Active()) return 0;
        const int targetIndex = HitTest(point);
        const auto target = targetIndex >= 0
            ? std::optional(snapshot_.items[static_cast<std::size_t>(targetIndex)].token)
            : std::nullopt;
        const auto closeTarget = middleClick_.Complete(target);
        if (GetCapture() == hwnd_) ReleaseCapture();
        if (closeTarget && sink_) sink_->OnOverlayClose(*closeTarget);
        return 0;
    }
    case WM_CAPTURECHANGED:
        EndMiddleClick(false);
        if (pointerKind_ != PointerKind::None) {
            PointerCompletion completion;
            completion.source = pointerSourceToken_;
            EndPointer(false);
            if (sink_) sink_->OnOverlayPointerCompleted(completion);
        }
        RefreshHoverFromCursor();
        return 0;
    case WM_TIMER:
        if (wParam == TIMER_FEEDBACK) {
            KillTimer(hwnd_, TIMER_FEEDBACK);
            const ULONGLONG now = GetTickCount64();
            for (auto item = feedback_.begin(); item != feedback_.end();) {
                if (item->second.second <= now) {
                    InvalidateFeedback(item->first);
                    item = feedback_.erase(item);
                } else ++item;
            }
            ScheduleFeedbackTimer();
        }
        else if (wParam == TIMER_THUMBNAIL_RETRY) {
            KillTimer(hwnd_, TIMER_THUMBNAIL_RETRY);
            RetryThumbnails();
        }
        return 0;
    case WM_DPICHANGED: {
        if (PointerActive()) { layoutValid_ = false; return 0; }
        const RECT& suggested = *reinterpret_cast<RECT*>(lParam);
        SetWindowPos(hwnd_, nullptr, suggested.left, suggested.top, suggested.right - suggested.left,
                     suggested.bottom - suggested.top, SWP_NOZORDER | SWP_NOACTIVATE);
        if (!snapshot_.items.empty()) {
            RebuildLayout(snapshot_.items[snapshot_.selected].token.hwnd);
            RebuildThumbnails();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    }
    case WM_SETTINGCHANGE:
        if (wParam == SPI_SETWORKAREA && visible_ && !snapshot_.items.empty()) {
            layoutValid_ = false;
            if (PointerActive()) return 0;
            RebuildLayout(snapshot_.items[snapshot_.selected].token.hwnd);
            RebuildThumbnails();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    case WM_DISPLAYCHANGE:
        if (visible_ && !snapshot_.items.empty()) {
            layoutValid_ = false;
            if (PointerActive()) return 0;
            RebuildLayout(snapshot_.items[snapshot_.selected].token.hwnd);
            RebuildThumbnails();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    default: return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}
}
