#include "RuntimeOrder.h"
#include <algorithm>
#include <iterator>

namespace alttabc
{
void RuntimeOrder::RecordActivation(const WindowToken& token)
{
    const auto found = std::find(order_.begin(), order_.end(), token);
    if (found == order_.end()) {
        order_.insert(order_.begin(), token);
        return;
    }
    std::rotate(order_.begin(), found, std::next(found));
}

void RuntimeOrder::Synchronize(const std::vector<WindowToken>& candidates)
{
    std::erase_if(order_, [&](const WindowToken& token) {
        return std::find(candidates.begin(), candidates.end(), token) == candidates.end();
    });
    for (const auto& candidate : candidates)
        if (std::find(order_.begin(), order_.end(), candidate) == order_.end())
            order_.push_back(candidate);
}

void RuntimeOrder::Restore(const std::vector<WindowToken>& preferred,
                           const std::vector<WindowToken>& candidates)
{
    std::vector<WindowToken> restored;
    restored.reserve(candidates.size());
    for (const auto& token : preferred) {
        if (std::find(candidates.begin(), candidates.end(), token) != candidates.end() &&
            std::find(restored.begin(), restored.end(), token) == restored.end())
            restored.push_back(token);
    }
    for (const auto& token : candidates)
        if (std::find(restored.begin(), restored.end(), token) == restored.end())
            restored.push_back(token);
    order_.swap(restored);
}

bool RuntimeOrder::MoveRelativeTo(const WindowToken& source, const WindowToken& target)
{
    if (source == target) return false;
    const auto sourceIt = std::find(order_.begin(), order_.end(), source);
    const auto targetIt = std::find(order_.begin(), order_.end(), target);
    if (sourceIt == order_.end() || targetIt == order_.end()) return false;

    // Only shift the tiles between the source and its destination.
    if (sourceIt < targetIt)
        std::rotate(sourceIt, std::next(sourceIt), std::next(targetIt));
    else
        std::rotate(targetIt, sourceIt, std::next(sourceIt));
    return true;
}

bool RuntimeOrder::Defer(const WindowToken& token)
{
    const auto found = std::find(order_.begin(), order_.end(), token);
    if (found == order_.end() || std::next(found) == order_.end()) return false;
    std::rotate(found, std::next(found), order_.end());
    return true;
}
}
