#pragma once
#include "CoreTypes.h"

#include <algorithm>
#include <span>
#include <vector>

namespace alttabc
{
struct ZOrderEntry
{
    WindowToken token;
    bool topMost{};
};

enum class ZOrderPlacementKind { NoOp, NormalBandFront, AfterWindow };

struct ZOrderPlacement
{
    ZOrderPlacementKind kind{ ZOrderPlacementKind::NoOp };
    WindowToken insertAfter;
};

[[nodiscard]] inline ZOrderPlacement PlanNormalZOrderPlacement(
    const WindowToken& source, std::span<const ZOrderEntry> desiredOrder)
{
    std::vector<WindowToken> normalOrder;
    normalOrder.reserve(desiredOrder.size());
    for (const auto& entry : desiredOrder)
        if (!entry.topMost) normalOrder.push_back(entry.token);

    const auto sourceIt = std::find(normalOrder.begin(), normalOrder.end(), source);
    if (sourceIt == normalOrder.end() || normalOrder.size() < 2) return {};
    if (sourceIt == normalOrder.begin())
        return { ZOrderPlacementKind::NormalBandFront, {} };
    return { ZOrderPlacementKind::AfterWindow, *(sourceIt - 1) };
}
}
