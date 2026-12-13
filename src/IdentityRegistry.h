#pragma once
#include "CoreTypes.h"
#include <algorithm>
#include <unordered_map>

namespace alttabc
{
class IdentityRegistry
{
public:
    WindowToken Observe(HWND hwnd, DWORD pid, DWORD tid, std::optional<FILETIME> creationTime)
    {
        auto found = entries_.find(hwnd);
        const bool creationChanged = found != entries_.end() && found->second.creationTime && creationTime &&
            CompareFileTime(&*found->second.creationTime, &*creationTime) != 0;
        if (found == entries_.end() || found->second.pid != pid || found->second.tid != tid || creationChanged)
            found = entries_.insert_or_assign(hwnd,
                Entry{ pid, tid, nextIncarnation_++, creationTime }).first;
        else if (!found->second.creationTime && creationTime)
            found->second.creationTime = creationTime;
        return { hwnd, found->second.incarnation, pid, tid, found->second.creationTime };
    }

    bool Validate(const WindowToken& token, DWORD pid, DWORD tid,
                  std::optional<FILETIME> liveCreationTime = std::nullopt) const
    {
        const auto found = entries_.find(token.hwnd);
        if (found == entries_.end() || found->second.pid != pid || found->second.tid != tid ||
            found->second.incarnation != token.incarnation) return false;
        const WindowToken current{ token.hwnd, found->second.incarnation, pid, tid, found->second.creationTime };
        if (!FingerprintsCompatible(current, token)) return false;
        if (found->second.creationTime && liveCreationTime &&
            CompareFileTime(&*found->second.creationTime, &*liveCreationTime) != 0) return false;
        if (!token.processCreationTime) return true;
        if (!liveCreationTime) return false;
        return CompareFileTime(&*token.processCreationTime, &*liveCreationTime) == 0;
    }

    bool AddCreationTime(const WindowToken& token, FILETIME creationTime)
    {
        auto found = entries_.find(token.hwnd);
        if (found == entries_.end() || found->second.pid != token.processId ||
            found->second.tid != token.threadId || found->second.incarnation != token.incarnation) return false;
        if (found->second.creationTime && CompareFileTime(&*found->second.creationTime, &creationTime) != 0)
            return false;
        found->second.creationTime = creationTime;
        return true;
    }

    void Invalidate(HWND hwnd) { entries_.erase(hwnd); }
    void PruneDestroyed(const std::vector<HWND>& aliveHandles)
    {
        std::erase_if(entries_, [&](const auto& pair) {
            return std::find(aliveHandles.begin(), aliveHandles.end(), pair.first) == aliveHandles.end() &&
                   !IsWindow(pair.first);
        });
    }

private:
    struct Entry {
        DWORD pid{};
        DWORD tid{};
        std::uint64_t incarnation{};
        std::optional<FILETIME> creationTime;
    };
    std::unordered_map<HWND, Entry> entries_;
    std::uint64_t nextIncarnation_{ 1 };
};
}
