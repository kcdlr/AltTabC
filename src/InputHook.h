#pragma once
#include "ArrowNavigationPolicy.h"
#include "CoreTypes.h"
#include "InputPolicy.h"
#include "UniqueHandles.h"
#include <atomic>

namespace alttabc
{
struct InputHookTestAccess;

class InputHook
{
public:
    InputHook(HWND controller, HWND overlay, std::atomic<bool>& inputReady,
              std::atomic<bool>& inputEnabled,
              std::atomic<bool>& overlayActive, std::atomic<bool>& menuActive,
              std::atomic<bool>& modalDialogActive, std::atomic<bool>& pointerActive,
              std::atomic<std::size_t>& candidateCount,
              ActivationAdmissionView activationAdmission,
              std::atomic<ULONGLONG>& heartbeat);
    ~InputHook();
    InputHook(const InputHook&) = delete;
    InputHook& operator=(const InputHook&) = delete;
    bool Start();
    void Stop();
    bool StartMouseMonitoring();
    void StopMouseMonitoring();
    [[nodiscard]] bool MouseMonitoringActive() const noexcept
    {
        return mouseHookDesired_.load(std::memory_order_seq_cst) &&
               mouseHookInstalled_.load(std::memory_order_seq_cst);
    }
    [[nodiscard]] unsigned AltMask() const noexcept { return altMask_.load(std::memory_order_acquire); }
    [[nodiscard]] unsigned ShiftMask() const noexcept { return shiftMask_.load(std::memory_order_acquire); }

private:
    static DWORD WINAPI ThreadMain(void* context);
    static LRESULT CALLBACK KeyboardHookProc(int code, WPARAM message, LPARAM data);
    static LRESULT CALLBACK MouseHookProc(int code, WPARAM message, LPARAM data);
    LRESULT OnKeyboard(WPARAM message, const KBDLLHOOKSTRUCT& key);
    LRESULT OnMouse(WPARAM message, const MSLLHOOKSTRUCT& mouse);
    bool BeginMouseHookUpdate() noexcept;
    void ApplyMouseHookRequest();
    bool QueueMouseHookRequest(bool desired);
    bool QueueMouseHookUpdate();
    bool WaitForMouseMonitoring(DWORD timeoutMs) const;
    bool UiHealthy() const noexcept;
    static bool IsDownMessage(WPARAM message) noexcept;
    static bool IsUpMessage(WPARAM message) noexcept;

    HWND controller_{};
    HWND overlay_{};
    DWORD controllerThreadId_{};
    std::atomic<bool>& inputReady_;
    std::atomic<bool>& inputEnabled_;
    std::atomic<bool>& overlayActive_;
    std::atomic<bool>& menuActive_;
    std::atomic<bool>& modalDialogActive_;
    std::atomic<bool>& pointerActive_;
    std::atomic<std::size_t>& candidateCount_;
    ActivationAdmissionView activationAdmission_;
    std::atomic<ULONGLONG>& heartbeat_;
    std::atomic<unsigned> altMask_{};
    std::atomic<unsigned> shiftMask_{};
    std::atomic<unsigned> controlMask_{};
    std::atomic<unsigned> winMask_{};
    UniqueHandle thread_;
    UniqueHandle readyEvent_;
    UniqueHandle mouseCommandEvent_;
    DWORD threadId_{};
    HHOOK keyboardHook_{};
    HHOOK mouseHook_{};
    std::atomic<bool> mouseHookDesired_{};
    std::atomic<bool> mouseHookInstalled_{};
    SuppressedMouseButtonLedger suppressedMouseButtons_;
    ChordLedger chord_;
    SuppressedKeyLedger suppressed_;
    SuppressedArrowKeyLedger suppressedArrows_;
    std::atomic<bool> startedOk_{};
    friend struct InputHookTestAccess;
    static InputHook* active_;
};
}
