#pragma once
#include "ActivationWorker.h"
#include "CoreTypes.h"
#include <cstddef>
#include <cstdint>
#include <optional>

namespace alttabc
{
[[nodiscard]] constexpr bool ShouldOwnOverlayCommand(bool overlayActive, bool menuActive,
                                                      bool modalDialogActive, bool healthy)
{
    return overlayActive && !menuActive && !modalDialogActive && healthy;
}

enum class PointerDismissalTarget { None, Menu, Overlay };

struct PointerDismissalFacts
{
    bool buttonDown{};
    bool healthy{};
    bool modalDialogActive{};
    bool pointerActive{};
    bool menuActive{};
    bool overlayActive{};
    bool overMenu{};
    bool overOverlay{};
};

[[nodiscard]] constexpr PointerDismissalTarget SelectPointerDismissalTarget(
    const PointerDismissalFacts& facts)
{
    if (!facts.buttonDown || !facts.healthy || facts.modalDialogActive || facts.pointerActive)
        return PointerDismissalTarget::None;
    if (facts.menuActive)
        return facts.overMenu ? PointerDismissalTarget::None : PointerDismissalTarget::Menu;
    if (facts.overlayActive)
        return facts.overOverlay ? PointerDismissalTarget::None : PointerDismissalTarget::Overlay;
    return PointerDismissalTarget::None;
}

struct SuppressedMouseButtonLedger
{
    unsigned buttons{};

    constexpr void Suppress(unsigned button) { buttons |= button; }
    [[nodiscard]] constexpr bool Consume(unsigned button)
    {
        const bool suppressed = (buttons & button) != 0;
        buttons &= ~button;
        return suppressed;
    }
    [[nodiscard]] constexpr bool Empty() const { return buttons == 0; }
};

struct ModifierLedger
{
    unsigned leftAlt : 1 {};
    unsigned rightAlt : 1 {};
    unsigned leftShift : 1 {};
    unsigned rightShift : 1 {};
    unsigned leftCtrl : 1 {};
    unsigned rightCtrl : 1 {};
    unsigned leftWin : 1 {};
    unsigned rightWin : 1 {};
    [[nodiscard]] constexpr bool AnyAlt() const { return leftAlt || rightAlt; }
    [[nodiscard]] constexpr bool AnyShift() const { return leftShift || rightShift; }
    [[nodiscard]] constexpr bool AnyCtrl() const { return leftCtrl || rightCtrl; }
    [[nodiscard]] constexpr bool AnyWin() const { return leftWin || rightWin; }
    [[nodiscard]] constexpr bool IsAltGr() const { return rightAlt && AnyCtrl(); }
    [[nodiscard]] constexpr bool IsAltTabChord() const
    {
        return AnyAlt() && !AnyCtrl() && !AnyWin() && !IsAltGr();
    }
    [[nodiscard]] static constexpr ModifierLedger FromMasks(unsigned alt, unsigned shift,
                                                              unsigned control, unsigned win)
    {
        ModifierLedger result{};
        result.leftAlt = (alt & 1) != 0;
        result.rightAlt = (alt & 2) != 0;
        result.leftShift = (shift & 1) != 0;
        result.rightShift = (shift & 2) != 0;
        result.leftCtrl = (control & 1) != 0;
        result.rightCtrl = (control & 2) != 0;
        result.leftWin = (win & 1) != 0;
        result.rightWin = (win & 2) != 0;
        return result;
    }
};

enum class ChordOwner : std::uint8_t { None, AltTabC, Windows };

constexpr ULONGLONG kUiHeartbeatStaleAfterMs = 750;

struct NewChordFacts
{
    std::size_t candidateCount{};
    bool inputReady{};
    ULONGLONG heartbeat{};
    ModifierLedger modifiers{};
    ActivationAdmissionSnapshot worker{};
    ULONGLONG now{};
    bool inputEnabled{ true };
};

[[nodiscard]] constexpr bool IsUiHealthy(bool inputReady, bool inputEnabled,
                                          ULONGLONG heartbeat, ULONGLONG now)
{
    return inputReady && inputEnabled && heartbeat != 0 &&
           now - heartbeat < kUiHeartbeatStaleAfterMs;
}

[[nodiscard]] constexpr ChordOwner SelectNewChordOwner(const NewChordFacts& facts)
{
    if (!facts.modifiers.AnyAlt()) return ChordOwner::None;
    if (!facts.modifiers.IsAltTabChord() ||
        !IsUiHealthy(facts.inputReady, facts.inputEnabled, facts.heartbeat, facts.now) ||
        facts.candidateCount < 2) return ChordOwner::Windows;

    switch (facts.worker.state) {
    case ActivationAdmissionState::Idle:
        return ChordOwner::AltTabC;
    case ActivationAdmissionState::Busy:
        return facts.now - facts.worker.startedAt < kActivationDeadlineMs
                   ? ChordOwner::AltTabC
                   : ChordOwner::Windows;
    case ActivationAdmissionState::Terminal:
        return ChordOwner::Windows;
    }
    return ChordOwner::Windows;
}

struct ChordLedger
{
    ChordOwner owner{ ChordOwner::None };

    [[nodiscard]] constexpr ChordOwner Owner() const { return owner; }
    constexpr ChordOwner Begin(ChordOwner selectedOwner)
    {
        if (owner != ChordOwner::None) return owner;
        owner = selectedOwner;
        return owner;
    }
    constexpr bool OnAltMask(unsigned mask)
    {
        const bool completedOwnedCycle = owner == ChordOwner::AltTabC && !mask;
        if (!mask) owner = ChordOwner::None;
        return completedOwnedCycle;
    }
    constexpr void FallBackBeforeFirstSuppression()
    {
        if (owner == ChordOwner::AltTabC) owner = ChordOwner::Windows;
    }
};

[[nodiscard]] constexpr std::optional<MenuCommand> MenuCommandFromVirtualKey(DWORD virtualKey)
{
    switch (virtualKey) {
    case 'R': return MenuCommand::Rename;
    case 'B': return MenuCommand::ResetName;
    case 'D': return MenuCommand::Defer;
    case 'S': return MenuCommand::StoreToTray;
    case 'T': return MenuCommand::ToggleTopMost;
    case 'C': return MenuCommand::Close;
    case 'M': return MenuCommand::ToggleMute;
    default: return std::nullopt;
    }
}

[[nodiscard]] constexpr bool IsNativeTileMenuKey(DWORD key)
{
    return key == VK_ESCAPE || key == VK_RETURN || key == 'V' ||
           (key >= '0' && key <= '9') ||
           key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN;
}

[[nodiscard]] constexpr bool IsMenuCommandEnabled(MenuCommand command, bool hasAlias,
                                                  bool hasAudio = false)
{
    if (command == MenuCommand::ToggleMute) return hasAudio;
    return command != MenuCommand::ResetName || hasAlias;
}

enum class MenuKeyDisposition { PassThrough, Request, Suppress };

struct SuppressedKeyLedger
{
    bool tab{};
    DWORD menuKey{};
    constexpr void SuppressTabDown() { tab = true; }
    constexpr bool ConsumeTabUp()
    {
        const bool suppress = tab;
        tab = false;
        return suppress;
    }
    constexpr MenuKeyDisposition ClassifyMenuKey(DWORD virtualKey, bool down, bool up,
                                                  bool menuActive, bool modifiersAllowed,
                                                  bool healthy)
    {
        if (up) {
            const bool suppress = menuKey == virtualKey;
            if (suppress) menuKey = 0;
            return suppress ? MenuKeyDisposition::Suppress
                            : MenuKeyDisposition::PassThrough;
        }
        if (!down) return MenuKeyDisposition::PassThrough;
        if (menuKey == virtualKey) return MenuKeyDisposition::Suppress;
        if (menuKey != 0) return MenuKeyDisposition::PassThrough;
        return menuActive && modifiersAllowed && healthy ? MenuKeyDisposition::Request
                                                         : MenuKeyDisposition::PassThrough;
    }
    constexpr void SuppressMenuKeyDown(DWORD virtualKey) { menuKey = virtualKey; }
};
}
