#pragma once

namespace alttabc
{
class InteractionGate
{
public:
    void BeginPointer() noexcept { pointerActive_ = true; }
    void EndPointer() noexcept { pointerActive_ = false; }
    void SetMenuActive(bool active) noexcept { menuActive_ = active; }
    [[nodiscard]] bool PointerActive() const noexcept { return pointerActive_; }
    [[nodiscard]] bool DefersModelUpdates() const noexcept { return pointerActive_ || menuActive_; }
    void DeferSynchronization() noexcept { syncPending_ = true; }
    [[nodiscard]] bool SynchronizationPending() const noexcept { return syncPending_; }
    void AppliedSynchronization() noexcept { syncPending_ = false; }

private:
    bool pointerActive_{};
    bool menuActive_{};
    bool syncPending_{};
};
}
