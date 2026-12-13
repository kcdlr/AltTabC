#pragma once
#include "CoreTypes.h"

namespace alttabc
{
class RuntimeOrder
{
public:
    void RecordActivation(const WindowToken& token);
    void Synchronize(const std::vector<WindowToken>& candidates);
    void Restore(const std::vector<WindowToken>& preferred,
                 const std::vector<WindowToken>& candidates);
    // Moves source before a target to its left, or after a target to its right.
    bool MoveRelativeTo(const WindowToken& source, const WindowToken& target);
    bool Defer(const WindowToken& token);
    [[nodiscard]] const std::vector<WindowToken>& Items() const noexcept { return order_; }

private:
    std::vector<WindowToken> order_;
};
}
