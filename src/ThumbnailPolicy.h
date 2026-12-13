#pragma once

#include <array>
#include <windows.h>

namespace alttabc
{
constexpr std::array<UINT, 3> kThumbnailRetryDelaysMs{ 50, 100, 200 };

enum class ThumbnailFailureStage { Register, Query, Update };
enum class ThumbnailSourceMode { FullWindow, Cropped };

struct ThumbnailRetryDecision
{
    bool schedule{};
    UINT delayMs{};
    unsigned retryNumber{};
    bool exhausted{};
};

[[nodiscard]] constexpr ThumbnailRetryDecision SelectThumbnailRetry(
    unsigned retriesScheduled) noexcept
{
    if (retriesScheduled >= kThumbnailRetryDelaysMs.size())
        return { false, 0, 0, true };
    return { true, kThumbnailRetryDelaysMs[retriesScheduled], retriesScheduled + 1, false };
}

class ThumbnailRetryPolicy
{
public:
    [[nodiscard]] constexpr unsigned AttemptNumber() const noexcept
    {
        return retriesScheduled_ + 1;
    }

    [[nodiscard]] constexpr ThumbnailRetryDecision OnFailure() noexcept
    {
        const auto decision = SelectThumbnailRetry(retriesScheduled_);
        pending_ = decision.schedule;
        exhausted_ = decision.exhausted;
        if (decision.schedule) retriesScheduled_ = decision.retryNumber;
        return decision;
    }

    constexpr void BeginRetry() noexcept { pending_ = false; }
    constexpr void Reset() noexcept
    {
        retriesScheduled_ = 0;
        pending_ = false;
        exhausted_ = false;
    }
    constexpr void Succeed() noexcept { Reset(); }

    [[nodiscard]] constexpr bool Pending() const noexcept { return pending_; }
    [[nodiscard]] constexpr bool Exhausted() const noexcept { return exhausted_; }

private:
    unsigned retriesScheduled_{};
    bool pending_{};
    bool exhausted_{};
};

[[nodiscard]] constexpr ThumbnailSourceMode SelectThumbnailSourceMode(
    HRESULT queryResult, SIZE source) noexcept
{
    return queryResult >= 0 && source.cx > 0 && source.cy > 0
        ? ThumbnailSourceMode::Cropped : ThumbnailSourceMode::FullWindow;
}
}
