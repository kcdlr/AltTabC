#pragma once
#include "CoreTypes.h"
#include <algorithm>
#include <unordered_map>

namespace alttabc
{
class MetadataLedger
{
public:
    bool Begin(const WindowToken& token)
    {
        if (const auto found = records_.find(token.hwnd);
            found != records_.end() && found->second == token &&
            FingerprintsCompatible(found->second, token)) return false;
        records_.insert_or_assign(token.hwnd, token);
        return true;
    }

    bool Accept(const WindowToken& token) const
    {
        const auto found = records_.find(token.hwnd);
        return found != records_.end() && found->second == token &&
            FingerprintsCompatible(found->second, token);
    }

    void Invalidate(HWND hwnd) { records_.erase(hwnd); }
    void Retain(const std::vector<WindowToken>& tokens)
    {
        std::erase_if(records_, [&](const auto& pair) {
            return std::none_of(tokens.begin(), tokens.end(), [&](const WindowToken& token) {
                return token == pair.second && FingerprintsCompatible(token, pair.second);
            });
        });
    }

private:
    std::unordered_map<HWND, WindowToken> records_;
};
}
