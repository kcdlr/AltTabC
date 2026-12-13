#include "OverlayViewTests.h"
#include "../src/GdiPlusSession.h"
#include "../src/OverlayView.h"
#include "../third_party/powertoys/AltWindowCycleLogic.h"
#include <iostream>
#include <stdexcept>
#include <utility>

namespace alttabc
{
struct OverlayInteractionTestAccess
{
    static bool Configure(OverlayView& overlay, OverlaySnapshot snapshot, double scale = 1.0)
    {
        overlay.snapshot_ = std::move(snapshot);
        overlay.layout_ = AltWindowCycleLogic::ComputeOverlayLayout(
            RECT{ 0, 0, 3840, 2160 }, static_cast<int>(overlay.snapshot_.items.size()), scale);
        overlay.pageStart_ = 0;
        overlay.visible_ = true;
        overlay.UpdateHover(std::nullopt);
        return SetWindowPos(overlay.hwnd_, nullptr, 0, 0,
                            overlay.layout_.panelW, overlay.layout_.panelH,
                            SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
    }
    static RECT Tile(const OverlayView& overlay, std::size_t index)
    {
        return overlay.TileRectForIndex(index);
    }
    static RECT Title(const OverlayView& overlay, std::size_t index)
    {
        return overlay.TitleRectForIndex(index);
    }
    static RECT CloseButton(const OverlayView& overlay, std::size_t index)
    {
        return overlay.CloseButtonRectForIndex(index);
    }
    static const AltWindowCycleLogic::OverlayLayout& Layout(const OverlayView& overlay)
    {
        return overlay.layout_;
    }
    static void Hover(OverlayView& overlay, std::optional<POINT> point)
    {
        overlay.UpdateHover(point);
    }
    static int Hovered(const OverlayView& overlay) { return overlay.HoveredIndex(); }
    static bool CloseHovered(const OverlayView& overlay, std::size_t index)
    {
        return overlay.CloseButtonHovered(index);
    }
    static bool Dragging(const OverlayView& overlay) { return overlay.dragging_; }
    static std::size_t Selected(const OverlayView& overlay) { return overlay.snapshot_.selected; }
    static void ReplaceToken(OverlayView& overlay, std::size_t index, WindowToken token)
    {
        overlay.snapshot_.items[index].token = token;
    }
    static void Paint(OverlayView& overlay, HDC dc) { overlay.PaintSurface(dc); }
    static void RefreshHover(OverlayView& overlay) { overlay.RefreshHoverFromCursor(); }
    static std::size_t ThumbnailCount(const OverlayView& overlay) { return overlay.thumbnails_.size(); }
};
}

using namespace alttabc;
namespace
{
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
WindowToken Token(std::uintptr_t hwnd, std::uint64_t incarnation = 1)
{
    return { reinterpret_cast<HWND>(hwnd), incarnation, static_cast<DWORD>(hwnd), static_cast<DWORD>(hwnd + 10), std::nullopt };
}
WindowItem Item(const WindowToken& token) { return { token, L"window", false }; }

POINT Center(const RECT& rect)
{
    return { (rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2 };
}

struct RecordingOverlaySink : OverlaySink
{
    unsigned pointerBegins{};
    std::vector<PointerCompletion> completions;
    std::vector<WindowToken> closes;
    void OnOverlayClose(const WindowToken& token) override { closes.push_back(token); }
    void OnOverlayPointerBegin() override { ++pointerBegins; }
    void OnOverlayPointerCompleted(const PointerCompletion& completion) override
    {
        completions.push_back(completion);
    }
};

class OverlayInteractionFixture
{
public:
    OverlayInteractionFixture()
    {
        Check(overlay.Initialize(GetModuleHandleW(nullptr), sink),
              "overlay interaction test window could not be created");
        Configure();
    }
    void Configure(double scale = 1.0)
    {
        Check(OverlayInteractionTestAccess::Configure(overlay,
                  { { Item(Token(1)), Item(Token(2)) }, 1 }, scale),
              "overlay interaction test layout could not be sized");
    }
    void Mouse(UINT message, POINT point, WPARAM buttons = 0)
    {
        SendMessageW(overlay.Hwnd(), message, buttons,
                     MAKELPARAM(static_cast<WORD>(point.x), static_cast<WORD>(point.y)));
    }
    POINT ClosePoint(std::size_t index = 0) const
    {
        return Center(OverlayInteractionTestAccess::CloseButton(overlay, index));
    }
    POINT PreviewPoint(std::size_t index = 0) const
    {
        return Center(AltWindowCycleLogic::PreviewRect(
            OverlayInteractionTestAccess::Layout(overlay),
            OverlayInteractionTestAccess::Tile(overlay, index)));
    }
    RecordingOverlaySink sink;
    OverlayView overlay;
};

class OverlayPaintBuffer
{
public:
    OverlayPaintBuffer(int width, int height) : width_(width), height_(height)
    {
        dc_ = CreateCompatibleDC(nullptr);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        if (dc_)
            bitmap_ = CreateDIBSection(dc_, &info, DIB_RGB_COLORS,
                                      reinterpret_cast<void**>(&pixels_), nullptr, 0);
        if (bitmap_) previous_ = SelectObject(dc_, bitmap_);
        if (!previous_ || previous_ == HGDI_ERROR) {
            previous_ = nullptr;
            Release();
            throw std::runtime_error("overlay paint test surface could not be created");
        }
    }
    ~OverlayPaintBuffer() { Release(); }
    OverlayPaintBuffer(const OverlayPaintBuffer&) = delete;
    OverlayPaintBuffer& operator=(const OverlayPaintBuffer&) = delete;
    std::vector<DWORD> Render(OverlayView& overlay)
    {
        OverlayInteractionTestAccess::Paint(overlay, dc_);
        GdiFlush();
        std::vector<DWORD> result(pixels_, pixels_ + static_cast<std::size_t>(width_) * height_);
        for (auto& pixel : result) pixel &= 0x00ffffffu;
        return result;
    }
    std::size_t CountColor(const std::vector<DWORD>& pixels, const RECT& rect,
                           bool white) const
    {
        std::size_t count{};
        for (LONG y = rect.top; y < rect.bottom; ++y) {
            for (LONG x = rect.left; x < rect.right; ++x) {
                const DWORD pixel = pixels[static_cast<std::size_t>(y) * width_ + x];
                const DWORD red = (pixel >> 16) & 0xffu;
                const DWORD green = (pixel >> 8) & 0xffu;
                const DWORD blue = pixel & 0xffu;
                if (white ? red > 225 && green > 225 && blue > 225
                          : red > 200 && green < 60 && blue < 60)
                    ++count;
            }
        }
        return count;
    }
private:
    void Release()
    {
        if (previous_) SelectObject(dc_, previous_);
        if (bitmap_) DeleteObject(bitmap_);
        if (dc_) DeleteDC(dc_);
        previous_ = nullptr;
        bitmap_ = nullptr;
        dc_ = nullptr;
    }
    int width_{};
    int height_{};
    HDC dc_{};
    HBITMAP bitmap_{};
    HGDIOBJ previous_{};
    DWORD* pixels_{};
};

void OverlayCloseHoverTests()
{
    GdiPlusSession graphics;
    Check(graphics.Start(), "overlay paint tests could not initialize GDI+");
    OverlayInteractionFixture fixture;
    for (double scale : { 1.0, 1.5, 2.0 }) {
        fixture.Configure(scale);
        const auto& layout = OverlayInteractionTestAccess::Layout(fixture.overlay);
        const RECT tile = OverlayInteractionTestAccess::Tile(fixture.overlay, 0);
        const RECT header = AltWindowCycleLogic::HeaderRect(layout, tile);
        const RECT button = OverlayInteractionTestAccess::CloseButton(fixture.overlay, 0);
        const int buttonSize = AltWindowCycleLogic::ScaledValue(scale, 28);
        Check(button.left == header.right - buttonSize && button.right == tile.right &&
                  button.top == tile.top &&
                  button.bottom == tile.top + (layout.headerH - buttonSize) / 2 + buttonSize,
              "close-button region reaches the tile's top and right without changing title space");
        RECT title = OverlayInteractionTestAccess::Title(fixture.overlay, 0);
        Check(EqualRect(&title, &header) &&
                  OverlayInteractionTestAccess::Hovered(fixture.overlay) == -1,
              "unhovered tile keeps the original title width and hides its close button");

        OverlayPaintBuffer paint(layout.panelW, layout.panelH);
        const auto original = paint.Render(fixture.overlay);
        fixture.Mouse(WM_MOUSEMOVE, fixture.PreviewPoint());
        title = OverlayInteractionTestAccess::Title(fixture.overlay, 0);
        const RECT otherHeader = AltWindowCycleLogic::HeaderRect(
            layout, OverlayInteractionTestAccess::Tile(fixture.overlay, 1));
        RECT otherTitle = OverlayInteractionTestAccess::Title(fixture.overlay, 1);
        Check(OverlayInteractionTestAccess::Hovered(fixture.overlay) == 0 &&
                  !OverlayInteractionTestAccess::CloseHovered(fixture.overlay, 0) &&
                  title.left == header.left && title.top == header.top &&
                  title.bottom == header.bottom &&
                  title.right == button.left - AltWindowCycleLogic::ScaledValue(scale, 8) &&
                  EqualRect(&otherTitle, &otherHeader),
              "preview hover reserves title space only for that tile's close button");
        const auto tileHover = paint.Render(fixture.overlay);
        Check(tileHover != original && paint.CountColor(tileHover, button, false) == 0,
              "tile hover draws the close glyph without a red button background");

        fixture.Mouse(WM_MOUSEMOVE, fixture.ClosePoint());
        const auto buttonHover = paint.Render(fixture.overlay);
        Check(OverlayInteractionTestAccess::CloseHovered(fixture.overlay, 0) &&
                  paint.CountColor(buttonHover, button, false) > 0 &&
                  paint.CountColor(buttonHover, button, true) > 0,
              "close-button hover paints a red background and white close glyph");
        const int inset = AltWindowCycleLogic::ScaledValue(scale, 2);
        const RECT topEdge{ button.left + inset, tile.top + inset,
                            button.left + inset + 1, tile.top + inset + 1 };
        const RECT rightEdge{ tile.right - inset, button.bottom - inset,
                              tile.right - inset + 1, button.bottom - inset + 1 };
        const RECT outsideCorner{ tile.right - 1, tile.top + 1, tile.right, tile.top + 2 };
        Check(paint.CountColor(buttonHover, topEdge, false) == 1 &&
                  paint.CountColor(buttonHover, rightEdge, false) == 1 &&
                  paint.CountColor(buttonHover, outsideCorner, false) == 0,
              "red background must reach both edges while respecting the rounded corner");
        for (const POINT edge : { POINT{ topEdge.left, topEdge.top },
                                  POINT{ rightEdge.left, rightEdge.top } }) {
            fixture.Mouse(WM_MOUSEMOVE, edge);
            Check(OverlayInteractionTestAccess::CloseHovered(fixture.overlay, 0),
                  "expanded red edges must also belong to the close-button hit region");
            fixture.Mouse(WM_LBUTTONDOWN, edge, MK_LBUTTON);
            fixture.Mouse(WM_LBUTTONUP, edge);
            Check(fixture.sink.completions.back().kind == PointerCompletionKind::Close &&
                      fixture.sink.completions.back().source == Token(1) &&
                      OverlayInteractionTestAccess::Selected(fixture.overlay) == 1,
                  "pressing and releasing at an expanded edge must close only its source");
        }
        fixture.Mouse(WM_MOUSEMOVE, POINT{ outsideCorner.left, outsideCorner.top });
        Check(!OverlayInteractionTestAccess::CloseHovered(fixture.overlay, 0),
              "the unpainted area outside the rounded corner must not hover the close button");
        fixture.Mouse(WM_LBUTTONDOWN, fixture.ClosePoint(), MK_LBUTTON);
        fixture.Mouse(WM_LBUTTONUP, POINT{ outsideCorner.left, outsideCorner.top });
        Check(fixture.sink.completions.back().kind == PointerCompletionKind::Cancel &&
                  OverlayInteractionTestAccess::Selected(fixture.overlay) == 1,
              "releasing outside the rounded corner must cancel a close without selecting its tile");
        OverlayInteractionTestAccess::Hover(fixture.overlay, std::nullopt);
        Check(paint.Render(fixture.overlay) == original,
              "leaving hover restores the entire original overlay rendering");

        fixture.Mouse(WM_MOUSEMOVE, POINT{ tile.right + layout.gap / 2, tile.top + 10 });
        Check(OverlayInteractionTestAccess::Hovered(fixture.overlay) == -1,
              "hovering the gap between cards shows no close button");
        fixture.Mouse(WM_MOUSEMOVE, fixture.ClosePoint());
        SendMessageW(fixture.overlay.Hwnd(), WM_MOUSELEAVE, 0, 0);
        Check(OverlayInteractionTestAccess::Hovered(fixture.overlay) == -1,
              "mouse-leave clears close hover on the hidden test overlay");
    }
    fixture.Mouse(WM_MOUSEMOVE, fixture.ClosePoint());
    fixture.overlay.Hide();
    Check(OverlayInteractionTestAccess::Hovered(fixture.overlay) == -1,
          "hiding the overlay clears its close-button hover");
}

void OverlayClosePointerTests()
{
    OverlayInteractionFixture fixture;
    const auto a = Token(1), b = Token(2);
    const POINT close = fixture.ClosePoint();
    fixture.Mouse(WM_MOUSEMOVE, close);
    fixture.Mouse(WM_LBUTTONDOWN, close, MK_LBUTTON);
    Check(fixture.overlay.PointerActive() && fixture.sink.pointerBegins == 1 &&
              fixture.sink.completions.empty() && fixture.sink.closes.empty() &&
              OverlayInteractionTestAccess::Selected(fixture.overlay) == 1,
          "pressing close begins a pointer gesture without closing or selecting its tile");
    fixture.Mouse(WM_LBUTTONUP, close);
    Check(!fixture.overlay.PointerActive() && fixture.sink.completions.size() == 1 &&
              fixture.sink.completions.back().kind == PointerCompletionKind::Close &&
              fixture.sink.completions.back().source == a &&
              fixture.sink.completions.back().target == a &&
              fixture.sink.closes.empty() &&
              OverlayInteractionTestAccess::Selected(fixture.overlay) == 1,
          "releasing on the same close button completes its token without changing selection");
    fixture.Mouse(WM_LBUTTONUP, close);
    Check(fixture.sink.completions.size() == 1,
          "a second left release cannot close the target twice");

    fixture.Mouse(WM_LBUTTONDOWN, close, MK_LBUTTON);
    fixture.Mouse(WM_MOUSEMOVE, fixture.PreviewPoint(), MK_LBUTTON);
    fixture.Mouse(WM_LBUTTONUP, fixture.PreviewPoint());
    Check(fixture.sink.completions.back().kind == PointerCompletionKind::Cancel,
          "releasing close over the same tile's preview cancels it");

    fixture.Mouse(WM_LBUTTONDOWN, close, MK_LBUTTON);
    fixture.Mouse(WM_MOUSEMOVE, fixture.ClosePoint(1), MK_LBUTTON);
    Check(!OverlayInteractionTestAccess::Dragging(fixture.overlay),
          "moving a close-button press across tiles cannot start a reorder");
    fixture.Mouse(WM_LBUTTONUP, fixture.ClosePoint(1));
    Check(fixture.sink.completions.back().kind == PointerCompletionKind::Cancel &&
              fixture.sink.completions.back().source == a &&
              fixture.sink.completions.back().target == b,
          "releasing close on another tile's button cancels the original close");

    fixture.Mouse(WM_LBUTTONDOWN, close, MK_LBUTTON);
    fixture.Mouse(WM_MOUSEMOVE, POINT{ -10, -10 }, MK_LBUTTON);
    fixture.Mouse(WM_LBUTTONUP, POINT{ -10, -10 });
    Check(fixture.sink.completions.back().kind == PointerCompletionKind::Cancel,
          "releasing close outside the overlay cancels it");

    fixture.Mouse(WM_LBUTTONDOWN, close, MK_LBUTTON);
    fixture.Mouse(WM_MOUSEMOVE, fixture.PreviewPoint(1), MK_LBUTTON);
    fixture.Mouse(WM_MOUSEMOVE, close, MK_LBUTTON);
    fixture.Mouse(WM_LBUTTONUP, close);
    Check(fixture.sink.completions.back().kind == PointerCompletionKind::Close,
          "a close press can leave and return to its own button before release");

    fixture.Mouse(WM_LBUTTONDOWN, close, MK_LBUTTON);
    Check(GetCapture() == fixture.overlay.Hwnd(), "test close press owns mouse capture");
    ReleaseCapture();
    const auto afterCaptureLoss = fixture.sink.completions.size();
    Check(!fixture.overlay.PointerActive() &&
              fixture.sink.completions.back().kind == PointerCompletionKind::Cancel,
          "capture loss cancels a close-button press");
    fixture.Mouse(WM_LBUTTONUP, close);
    Check(fixture.sink.completions.size() == afterCaptureLoss,
          "release after capture loss cannot complete the cancelled close");

    fixture.Mouse(WM_LBUTTONDOWN, close, MK_LBUTTON);
    const auto replacement = Token(1, 2);
    OverlayInteractionTestAccess::ReplaceToken(fixture.overlay, 0, replacement);
    fixture.Mouse(WM_LBUTTONUP, close);
    Check(fixture.sink.completions.back().kind == PointerCompletionKind::Cancel &&
              fixture.sink.completions.back().source == a &&
              fixture.sink.completions.back().target == replacement,
          "a replacement token at the pressed index cannot receive its close");

    auto originalProcess = a, replacementProcess = a;
    originalProcess.processCreationTime = FILETIME{ 1, 0 };
    replacementProcess.processCreationTime = FILETIME{ 2, 0 };
    OverlayInteractionTestAccess::ReplaceToken(fixture.overlay, 0, originalProcess);
    fixture.Mouse(WM_LBUTTONDOWN, close, MK_LBUTTON);
    OverlayInteractionTestAccess::ReplaceToken(fixture.overlay, 0, replacementProcess);
    fixture.Mouse(WM_LBUTTONUP, close);
    Check(fixture.sink.completions.back().kind == PointerCompletionKind::Cancel,
          "an incompatible process fingerprint cancels close at the same handle");

    OverlayInteractionTestAccess::ReplaceToken(fixture.overlay, 0, a);
    fixture.Mouse(WM_LBUTTONDOWN, fixture.PreviewPoint(), MK_LBUTTON);
    fixture.Mouse(WM_LBUTTONUP, fixture.PreviewPoint());
    Check(fixture.sink.completions.back().kind == PointerCompletionKind::Click,
          "ordinary tile clicks remain selection gestures");
    fixture.Mouse(WM_LBUTTONDOWN, fixture.PreviewPoint(), MK_LBUTTON);
    fixture.Mouse(WM_MOUSEMOVE, fixture.PreviewPoint(1), MK_LBUTTON);
    fixture.Mouse(WM_LBUTTONUP, fixture.PreviewPoint(1));
    Check(fixture.sink.completions.back().kind == PointerCompletionKind::Reorder,
          "ordinary tile drags remain reorder gestures");
    fixture.Mouse(WM_RBUTTONDOWN, close, MK_RBUTTON);
    fixture.Mouse(WM_RBUTTONUP, close);
    Check(fixture.sink.completions.back().kind == PointerCompletionKind::ContextMenu,
          "right-clicking the close area retains the tile context menu");
    fixture.Mouse(WM_MBUTTONDOWN, close, MK_MBUTTON);
    fixture.Mouse(WM_MBUTTONUP, close);
    Check(fixture.sink.closes == std::vector<WindowToken>{ a },
          "middle-clicking the close area retains middle-click close behavior");
}

void OverlayVisibleLifecycleTests()
{
    GdiPlusSession graphics;
    Check(graphics.Start(), "visible overlay could not initialize GDI+");
    RecordingOverlaySink sink;
    OverlayView overlay;
    Check(overlay.Initialize(GetModuleHandleW(nullptr), sink), "visible overlay initialization failed");
    struct Sources {
        std::vector<HWND> windows;
        ~Sources() { for (HWND hwnd : windows) DestroyWindow(hwnd); }
    } sources;
    OverlaySnapshot snapshot;
    for (unsigned index = 0; index < 64; ++index) {
        const HWND source = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            L"STATIC", L"Overlay lifecycle source", WS_POPUP | WS_VISIBLE,
            -32000, -32000, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(source != nullptr, "visible thumbnail source could not be created");
        sources.windows.push_back(source);
        DWORD processId{};
        const DWORD threadId = GetWindowThreadProcessId(source, &processId);
        snapshot.items.push_back({ { source, 1, processId, threadId, std::nullopt },
                                   L"Visible lifecycle title", false });
    }
    const auto pumpAndCheckPaint = [&] {
        const ULONGLONG deadline = GetTickCount64() + 250;
        unsigned leaves{};
        do {
            MSG message{};
            if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_MOUSELEAVE) ++leaves;
                TranslateMessage(&message);
                DispatchMessageW(&message);
                if (message.hwnd == overlay.Hwnd() && message.message == WM_MOUSELEAVE)
                    Check(OverlayInteractionTestAccess::Hovered(overlay) == -1,
                          "visible mouse-leave must clear hover without rearming itself");
            } else Sleep(1);
            Check(leaves < 100, "visible overlay repeatedly posts mouse-leave without mouse movement");
        } while (GetTickCount64() < deadline);
        RECT pending{};
        Check(!GetUpdateRect(overlay.Hwnd(), &pending, FALSE), "visible overlay must finish painting");
        const HDC dc = GetDC(overlay.Hwnd());
        const COLORREF pixel = GetPixel(dc, 10, 10);
        ReleaseDC(overlay.Hwnd(), dc);
        Check(pixel == RGB(42, 42, 42) || pixel == RGB(243, 243, 243),
              "visible overlay must paint its opaque background");
    };
    for (unsigned cycle = 0; cycle < 3; ++cycle) {
        snapshot.selected = 0;
        Check(overlay.Show(snapshot, sources.windows.front()), "visible overlay show failed");
        pumpAndCheckPaint();
        Check(OverlayInteractionTestAccess::ThumbnailCount(overlay) > 0,
              "visible overlay must register actual DWM thumbnails");
        RECT button = OverlayInteractionTestAccess::CloseButton(overlay, 0);
        const POINT point = Center(button);
        SendMessageW(overlay.Hwnd(), WM_MOUSELEAVE, 0, 0);
        ValidateRect(overlay.Hwnd(), nullptr);
        SendMessageW(overlay.Hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(point.x, point.y));
        RECT dirty{};
        Check(GetUpdateRect(overlay.Hwnd(), &dirty, FALSE) &&
                  dirty.top <= button.top && dirty.right >= button.right,
              "visible hover invalidation must include the button at the tile boundary");
        pumpAndCheckPaint();
        PostMessageW(overlay.Hwnd(), WM_MOUSELEAVE, 0, 0);
        pumpAndCheckPaint();
        const int pageSize = OverlayInteractionTestAccess::Layout(overlay).pageSize;
        Check(static_cast<std::size_t>(pageSize) < snapshot.items.size(),
              "visible lifecycle fixture must exercise more than one page");
        overlay.SetSelected(snapshot.items.size() - 1);
        pumpAndCheckPaint();
        Check(overlay.VisibleTokens().front() != snapshot.items.front().token,
              "visible overlay must switch thumbnail pages");
        overlay.Update(snapshot);
        pumpAndCheckPaint();
        overlay.Hide();
        Check(!IsWindowVisible(overlay.Hwnd()) && !overlay.Visible() &&
                  OverlayInteractionTestAccess::ThumbnailCount(overlay) == 0,
              "visible overlay hide must release every thumbnail and hide the native window");
    }
    std::cout << "Visible overlay paint, hover, page, and hide checks passed.\n";
}

void OverlayMouseLeaveQueueTests()
{
    OverlayInteractionFixture fixture;
    Check(SetWindowPos(fixture.overlay.Hwnd(), nullptr, -32000, -32000, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE, "move test overlay outside cursor");
    SetCapture(fixture.overlay.Hwnd());
    Check(GetCapture() == fixture.overlay.Hwnd(), "mouse-leave test must own capture");
    OverlayInteractionTestAccess::RefreshHover(fixture.overlay);
    unsigned leaves{};
    MSG message{};
    while (leaves < 100 && PeekMessageW(&message, fixture.overlay.Hwnd(), WM_MOUSELEAVE,
                                      WM_MOUSELEAVE, PM_REMOVE)) {
        ++leaves;
        DispatchMessageW(&message);
    }
    fixture.overlay.Hide();
    Check(leaves > 0 && leaves < 100,
          "mouse-leave must not rearm itself while capture keeps the cursor outside the client");
    Check(!fixture.overlay.PointerActive() && GetCapture() != fixture.overlay.Hwnd(),
          "hide must release mouse capture after mouse-leave");
}
}

void RunOverlayViewTests()
{
    OverlayCloseHoverTests();
    OverlayClosePointerTests();
    OverlayMouseLeaveQueueTests();
}

void RunVisibleOverlayViewTests()
{
    OverlayVisibleLifecycleTests();
}
