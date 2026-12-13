#pragma once
#include "CoreTypes.h"
#include "IdentityRegistry.h"

namespace alttabc
{
struct PersistentWindowIdentity;

class WindowCatalog
{
public:
    WindowCatalog();
    void Synchronize();
    void Invalidate(HWND hwnd);
    [[nodiscard]] const std::vector<WindowItem>& Items() const noexcept { return items_; }
    [[nodiscard]] std::vector<WindowToken> Tokens() const;
    [[nodiscard]] const WindowItem* Resolve(const WindowToken& token) const;
    [[nodiscard]] bool ValidateIdentity(const WindowToken& token) const;
    [[nodiscard]] std::optional<WindowToken> Reidentify(
        const PersistentWindowIdentity& identity);
    [[nodiscard]] const WindowItem* Find(HWND hwnd) const;
    [[nodiscard]] const WindowItem* FindForeground(HWND hwnd) const;
    bool ApplyProcessCreationTime(const WindowToken& token, FILETIME creationTime);
private:
    WindowToken MakeToken(HWND hwnd);
    static bool IsEligible(HWND hwnd);
    static std::wstring ReadTitle(HWND hwnd);
    std::vector<WindowItem> items_;
    IdentityRegistry identities_;
};
}
