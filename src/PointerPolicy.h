#pragma once
#include "CoreTypes.h"

#include <optional>
#include <utility>

namespace alttabc
{
class MiddleClickGesture
{
public:
    void Begin(WindowToken source) { source_ = std::move(source); }

    [[nodiscard]] std::optional<WindowToken> Complete(
        const std::optional<WindowToken>& target) noexcept
    {
        auto source = std::exchange(source_, std::nullopt);
        if (!source || !target || *source != *target ||
            !FingerprintsCompatible(*source, *target))
            return std::nullopt;
        return source;
    }

    void Cancel() noexcept { source_.reset(); }
    [[nodiscard]] bool Active() const noexcept { return source_.has_value(); }

private:
    std::optional<WindowToken> source_;
};
}
