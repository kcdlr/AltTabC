#pragma once
#include "CoreTypes.h"
#include "PointerPolicy.h"
#include "ThumbnailPolicy.h"
#include "UniqueHandles.h"
#include "../third_party/powertoys/AltWindowCycleLogic.h"
#include <unordered_map>

namespace alttabc
{
enum class PointerCompletionKind { Cancel, Click, Reorder, ContextMenu, Close };

struct PointerCompletion
{
    PointerCompletionKind kind{ PointerCompletionKind::Cancel };
    std::optional<WindowToken> source;
    std::optional<WindowToken> target;
    POINT screenPoint{};
};

class OverlaySink
{
public:
    virtual ~OverlaySink() = default;
    virtual void OnOverlayClose(const WindowToken& token) = 0;
    virtual void OnOverlayPointerBegin() = 0;
    virtual void OnOverlayPointerCompleted(const PointerCompletion& completion) = 0;
};

class OverlayView
{
public:
    OverlayView() = default;
    ~OverlayView();
    OverlayView(const OverlayView&) = delete;
    OverlayView& operator=(const OverlayView&) = delete;
    bool Initialize(HINSTANCE instance, OverlaySink& sink);
    void Shutdown();
    bool Show(const OverlaySnapshot& snapshot, HWND anchor);
    void Update(const OverlaySnapshot& snapshot);
    void Hide();
    void ApplyMetadata(const WindowToken& token, UniqueIcon icon);
    void RetainMetadata(const std::vector<WindowToken>& tokens);
    void ShowFeedback(const WindowToken& token, std::wstring text, DWORD durationMs);
    [[nodiscard]] bool Visible() const noexcept { return visible_; }
    [[nodiscard]] std::size_t Columns() const noexcept
    {
        return layout_.cols > 0 ? static_cast<std::size_t>(layout_.cols) : 1;
    }
    [[nodiscard]] bool PointerActive() const noexcept { return pointerKind_ != PointerKind::None; }
    [[nodiscard]] HWND Hwnd() const noexcept { return hwnd_; }
    [[nodiscard]] std::vector<WindowToken> VisibleTokens() const;
    void SetSelected(std::size_t selected);
    void RefreshThumbnail(HWND source);

private:
    friend struct OverlayMetadataTestAccess;
    friend struct OverlayInteractionTestAccess;
    enum class PointerKind { None, Left, Right, Close };
    struct IconEntry { WindowToken token; UniqueIcon icon; };
    struct ThumbnailFailure {
        ThumbnailFailureStage stage;
        HRESULT error;
    };
    struct ThumbnailEntry {
        WindowToken token;
        UniqueThumbnail thumbnail;
        RECT destination{};
        RECT source{};
        SIZE sourceSize{};
        bool configured{};
        bool hasAppliedCrop{};
        ThumbnailRetryPolicy retry;
        ULONGLONG nextRetryAt{};
        std::optional<ThumbnailFailure> lastFailure;

        void ResetForRefresh() noexcept
        {
            retry.Reset();
            nextRetryAt = 0;
            lastFailure.reset();
            configured = false;
        }
    };
    struct ThumbnailAttemptStats {
        std::size_t added{};
        std::size_t updated{};
        std::size_t failed{};
    };
    static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(HWND, UINT, WPARAM, LPARAM);
    bool RebuildLayout(HWND anchor);
    void RebuildThumbnails();
    ThumbnailAttemptStats AttemptThumbnail(ThumbnailEntry& entry, const RECT& destination,
                                           ULONGLONG now);
    void RecordThumbnailFailure(ThumbnailEntry& entry, ThumbnailFailureStage stage,
                                HRESULT result, SIZE source, ULONGLONG now);
    void ClearThumbnailFailure(ThumbnailEntry& entry);
    void ScheduleThumbnailRetryTimer();
    void RetryThumbnails();
    void PruneTransientState();
    void ScheduleFeedbackTimer();
    void InvalidateFeedback(HWND target);
    void Paint();
    void PaintSurface(HDC dc);
    int HitTest(POINT clientPoint) const;
    int HoveredIndex() const;
    bool CloseButtonHovered(std::size_t index) const;
    void InvalidateHeader(int index);
    void UpdateHover(std::optional<POINT> point);
    void RefreshHoverFromCursor();
    RECT TileRectForIndex(std::size_t absoluteIndex) const;
    RECT CloseButtonRectForIndex(std::size_t absoluteIndex) const;
    RECT TitleRectForIndex(std::size_t absoluteIndex) const;
    RECT FeedbackRectForIndex(std::size_t absoluteIndex) const;
    bool EndPointer(bool releaseCapture = true);
    void EndMiddleClick(bool releaseCapture = true);

    HINSTANCE instance_{};
    HWND hwnd_{};
    OverlaySink* sink_{};
    OverlaySnapshot snapshot_;
    AltWindowCycleLogic::OverlayLayout layout_;
    HMONITOR monitor_{};
    RECT workArea_{};
    bool layoutValid_{};
    UINT dpi_{};
    std::size_t layoutItemCount_{};
    std::size_t pageStart_{};
    std::unordered_map<HWND, ThumbnailEntry> thumbnails_;
    std::unordered_map<HWND, IconEntry> icons_;
    std::unordered_map<HWND, std::pair<std::wstring, ULONGLONG>> feedback_;
    PointerKind pointerKind_{ PointerKind::None };
    int pointerSource_{ -1 };
    int pointerHover_{ -1 };
    std::optional<WindowToken> pointerSourceToken_;
    std::optional<POINT> hoverPoint_;
    POINT pointerStart_{};
    bool dragging_{};
    MiddleClickGesture middleClick_;
    bool visible_{};
};
}
