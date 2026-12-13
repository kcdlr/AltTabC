#include "InputHook.h"
#include <cwchar>
#include <utility>

namespace alttabc
{
namespace
{
constexpr wchar_t kPopupMenuClass[] = L"#32768";

bool IsPopupMenuAt(POINT screenPoint, DWORD controllerThreadId)
{
    HWND window = WindowFromPoint(screenPoint);
    wchar_t className[32]{};
    while (window) {
        if (GetClassNameW(window, className, static_cast<int>(_countof(className))) > 0 &&
            std::wcscmp(className, kPopupMenuClass) == 0 &&
            GetWindowThreadProcessId(window, nullptr) == controllerThreadId)
            return true;
        window = GetParent(window);
    }
    return false;
}

bool IsOverlayAt(POINT screenPoint, HWND overlay)
{
    const HWND window = WindowFromPoint(screenPoint);
    return window && GetAncestor(window, GA_ROOT) == overlay;
}

unsigned MouseButtonMask(WPARAM message, const MSLLHOOKSTRUCT& mouse) noexcept
{
    switch (message) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP: return 1u << 0;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP: return 1u << 1;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP: return 1u << 2;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
        return HIWORD(mouse.mouseData) == XBUTTON1 ? 1u << 3 : 1u << 4;
    default: return 0;
    }
}

bool IsMouseButtonDown(WPARAM message) noexcept
{
    return message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN ||
           message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN;
}

bool IsMouseButtonUp(WPARAM message) noexcept
{
    return message == WM_LBUTTONUP || message == WM_RBUTTONUP ||
           message == WM_MBUTTONUP || message == WM_XBUTTONUP;
}
}

InputHook* InputHook::active_ = nullptr;

InputHook::InputHook(HWND controller, HWND overlay, std::atomic<bool>& inputReady,
                     std::atomic<bool>& inputEnabled,
                     std::atomic<bool>& overlayActive, std::atomic<bool>& menuActive,
                     std::atomic<bool>& modalDialogActive, std::atomic<bool>& pointerActive,
                     std::atomic<std::size_t>& candidateCount,
                     ActivationAdmissionView activationAdmission,
                     std::atomic<ULONGLONG>& heartbeat)
    : controller_(controller), overlay_(overlay),
      controllerThreadId_(GetWindowThreadProcessId(controller, nullptr)),
      inputReady_(inputReady), inputEnabled_(inputEnabled), overlayActive_(overlayActive),
      menuActive_(menuActive),
      modalDialogActive_(modalDialogActive), pointerActive_(pointerActive),
      candidateCount_(candidateCount), activationAdmission_(std::move(activationAdmission)),
      heartbeat_(heartbeat) {}

InputHook::~InputHook() { Stop(); }

bool InputHook::Start()
{
    if (thread_) return true;
    startedOk_.store(false, std::memory_order_release);
    mouseHookDesired_.store(false, std::memory_order_seq_cst);
    mouseHookInstalled_.store(false, std::memory_order_seq_cst);
    suppressedMouseButtons_ = {};
    suppressedArrows_ = {};
    readyEvent_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!readyEvent_) return false;
    mouseCommandEvent_.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    active_ = this;
    thread_.reset(CreateThread(nullptr, 0, ThreadMain, this, 0, &threadId_));
    if (!thread_) { active_ = nullptr; return false; }
    if (WaitForSingleObject(readyEvent_.get(), 3000) != WAIT_OBJECT_0 || !startedOk_.load(std::memory_order_acquire)) {
        Stop();
        return false;
    }
    inputReady_.store(true, std::memory_order_release);
    return true;
}

void InputHook::Stop()
{
    inputReady_.store(false, std::memory_order_release);
    mouseHookDesired_.store(false, std::memory_order_seq_cst);
    if (!thread_) return;
    PostThreadMessageW(threadId_, WM_APP_STOP_HOOK, 0, 0);
    WaitForSingleObject(thread_.get(), INFINITE);
    thread_.reset();
    readyEvent_.reset();
    mouseCommandEvent_.reset();
    if (active_ == this) active_ = nullptr;
    threadId_ = 0;
}

bool InputHook::StartMouseMonitoring()
{
    constexpr DWORD kCommandTimeoutMs = 50;
    if (MouseMonitoringActive()) return true;
    if (!thread_ || !mouseCommandEvent_) return false;

    if (!QueueMouseHookRequest(true) || !WaitForMouseMonitoring(kCommandTimeoutMs)) {
        StopMouseMonitoring();
        return false;
    }
    return true;
}

void InputHook::StopMouseMonitoring()
{
    if (thread_) (void)QueueMouseHookRequest(false);
    else mouseHookDesired_.store(false, std::memory_order_seq_cst);
}

bool InputHook::QueueMouseHookRequest(bool desired)
{
    mouseHookDesired_.store(desired, std::memory_order_seq_cst);
    return QueueMouseHookUpdate();
}

bool InputHook::QueueMouseHookUpdate()
{
    return thread_ && threadId_ &&
           PostThreadMessageW(threadId_, WM_APP_UPDATE_MOUSE_HOOK, 0, 0);
}

bool InputHook::WaitForMouseMonitoring(DWORD timeoutMs) const
{
    const ULONGLONG startedAt = GetTickCount64();
    const HANDLE handles[]{ mouseCommandEvent_.get(), thread_.get() };
    while (!MouseMonitoringActive()) {
        if (!mouseHookDesired_.load(std::memory_order_seq_cst)) return false;
        const ULONGLONG elapsed = GetTickCount64() - startedAt;
        if (elapsed >= timeoutMs) return false;
        const DWORD remaining = timeoutMs - static_cast<DWORD>(elapsed);
        // A wakeup can belong to any previous update. Only installed state is success.
        if (WaitForMultipleObjects(static_cast<DWORD>(_countof(handles)), handles,
                                   FALSE, remaining) != WAIT_OBJECT_0)
            return false;
    }
    return true;
}

bool InputHook::BeginMouseHookUpdate() noexcept
{
    // Withdraw readiness before choosing removal. Sequential consistency keeps
    // a concurrent enable from accepting the installation being removed.
    mouseHookInstalled_.store(false, std::memory_order_seq_cst);
    return mouseHookDesired_.load(std::memory_order_seq_cst);
}

void InputHook::ApplyMouseHookRequest()
{
    if (BeginMouseHookUpdate()) {
        if (!mouseHook_)
            mouseHook_ = SetWindowsHookExW(WH_MOUSE_LL, MouseHookProc,
                                           GetModuleHandleW(nullptr), 0);
    } else if (mouseHook_ && suppressedMouseButtons_.Empty() &&
               UnhookWindowsHookEx(mouseHook_)) {
        mouseHook_ = nullptr;
    }
    mouseHookInstalled_.store(mouseHook_ != nullptr, std::memory_order_seq_cst);
}

DWORD WINAPI InputHook::ThreadMain(void* context)
{
    auto& self = *static_cast<InputHook*>(context);
    MSG message{};
    PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    const HMODULE module = GetModuleHandleW(nullptr);
    self.keyboardHook_ = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardHookProc, module, 0);
    self.startedOk_.store(self.keyboardHook_ != nullptr, std::memory_order_release);
    SetEvent(self.readyEvent_.get());
    if (!self.keyboardHook_) {
        self.keyboardHook_ = nullptr;
        return 1;
    }
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_APP_STOP_HOOK) break;
        if (message.message == WM_APP_UPDATE_MOUSE_HOOK) {
            self.ApplyMouseHookRequest();
            if (self.mouseCommandEvent_) SetEvent(self.mouseCommandEvent_.get());
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    self.mouseHookDesired_.store(false, std::memory_order_seq_cst);
    if (self.mouseHook_) UnhookWindowsHookEx(self.mouseHook_);
    UnhookWindowsHookEx(self.keyboardHook_);
    self.mouseHook_ = nullptr;
    self.keyboardHook_ = nullptr;
    self.mouseHookInstalled_.store(false, std::memory_order_seq_cst);
    self.suppressedMouseButtons_ = {};
    return 0;
}

LRESULT CALLBACK InputHook::KeyboardHookProc(int code, WPARAM message, LPARAM data)
{
    if (code == HC_ACTION && active_ && data)
        return active_->OnKeyboard(message, *reinterpret_cast<const KBDLLHOOKSTRUCT*>(data));
    return CallNextHookEx(nullptr, code, message, data);
}

LRESULT CALLBACK InputHook::MouseHookProc(int code, WPARAM message, LPARAM data)
{
    if (code == HC_ACTION && active_ && data)
        return active_->OnMouse(message, *reinterpret_cast<const MSLLHOOKSTRUCT*>(data));
    return CallNextHookEx(nullptr, code, message, data);
}

bool InputHook::IsDownMessage(WPARAM message) noexcept { return message == WM_KEYDOWN || message == WM_SYSKEYDOWN; }
bool InputHook::IsUpMessage(WPARAM message) noexcept { return message == WM_KEYUP || message == WM_SYSKEYUP; }

bool InputHook::UiHealthy() const noexcept
{
    return IsUiHealthy(inputReady_.load(std::memory_order_acquire),
                       inputEnabled_.load(std::memory_order_acquire),
                       heartbeat_.load(std::memory_order_acquire), GetTickCount64());
}

LRESULT InputHook::OnKeyboard(WPARAM message, const KBDLLHOOKSTRUCT& key)
{
    if (key.flags & (LLKHF_INJECTED | LLKHF_LOWER_IL_INJECTED))
        return CallNextHookEx(nullptr, 0, message, reinterpret_cast<LPARAM>(&key));

    const bool down = IsDownMessage(message);
    const bool up = IsUpMessage(message);
    auto update = [&](std::atomic<unsigned>& ledger, unsigned bit) {
        unsigned value = ledger.load(std::memory_order_relaxed);
        ledger.store(down ? value | bit : value & ~bit, std::memory_order_release);
    };
    switch (key.vkCode) {
    case VK_LMENU: if (down || up) update(altMask_, 1); break;
    case VK_RMENU: if (down || up) update(altMask_, 2); break;
    case VK_LSHIFT: if (down || up) update(shiftMask_, 1); break;
    case VK_RSHIFT: if (down || up) update(shiftMask_, 2); break;
    case VK_LCONTROL: if (down || up) update(controlMask_, 1); break;
    case VK_RCONTROL: if (down || up) update(controlMask_, 2); break;
    case VK_LWIN: if (down || up) update(winMask_, 1); break;
    case VK_RWIN: if (down || up) update(winMask_, 2); break;
    default: break;
    }

    if ((key.vkCode == VK_LMENU || key.vkCode == VK_RMENU) && up) {
        const unsigned observedAltMask = altMask_.load(std::memory_order_acquire);
        const bool ownedChord = chord_.Owner() == ChordOwner::AltTabC;
        chord_.OnAltMask(observedAltMask);
        if (ownedChord)
            PostMessageW(controller_, WM_APP_INPUT, 0,
                         PackHookEvent(HookAction::AltStateChanged, observedAltMask, key.time,
                                       pointerActive_.load(std::memory_order_acquire)));
    }

    if (key.vkCode == VK_TAB) {
        if (up && suppressed_.ConsumeTabUp()) return 1;
        if (!down) return CallNextHookEx(nullptr, 0, message, reinterpret_cast<LPARAM>(&key));
        const ModifierLedger modifiers = ModifierLedger::FromMasks(
            altMask_.load(std::memory_order_acquire),
            shiftMask_.load(std::memory_order_acquire),
            controlMask_.load(std::memory_order_acquire),
            winMask_.load(std::memory_order_acquire));
        if (!modifiers.AnyAlt())
            return CallNextHookEx(nullptr, 0, message, reinterpret_cast<LPARAM>(&key));
        const bool startsNewChord = chord_.Owner() == ChordOwner::None;
        if (startsNewChord) {
            const ULONGLONG now = GetTickCount64();
            const NewChordFacts facts{
                candidateCount_.load(std::memory_order_acquire),
                inputReady_.load(std::memory_order_acquire),
                heartbeat_.load(std::memory_order_acquire),
                modifiers,
                activationAdmission_.Load(),
                now,
                inputEnabled_.load(std::memory_order_acquire)
            };
            (void)chord_.Begin(SelectNewChordOwner(facts));
        }
        if (chord_.Owner() != ChordOwner::AltTabC)
            return CallNextHookEx(nullptr, 0, message, reinterpret_cast<LPARAM>(&key));
        const bool reverse = modifiers.AnyShift();
        const auto action = reverse ? HookAction::CycleBackward : HookAction::CycleForward;
        if (!PostMessageW(controller_, WM_APP_INPUT, 0,
                          PackHookEvent(action, altMask_.load(std::memory_order_acquire), key.time))) {
            if (startsNewChord) {
                chord_.FallBackBeforeFirstSuppression();
                return CallNextHookEx(nullptr, 0, message, reinterpret_cast<LPARAM>(&key));
            }
            suppressed_.SuppressTabDown();
            return 1;
        }
        suppressed_.SuppressTabDown();
        return 1;
    }

    if (IsArrowVirtualKey(key.vkCode)) {
        if (up && suppressedArrows_.ConsumeUp(key.vkCode)) return 1;
        if (!down) return CallNextHookEx(nullptr, 0, message, reinterpret_cast<LPARAM>(&key));

        const bool alreadySuppressed = suppressedArrows_.Contains(key.vkCode);
        if (menuActive_.load(std::memory_order_acquire) &&
            controlMask_.load(std::memory_order_acquire) == 0 &&
            winMask_.load(std::memory_order_acquire) == 0 && UiHealthy()) {
            if (PostMessageW(controller_, WM_APP_MENU_KEY, key.vkCode, 0)) {
                suppressedArrows_.SuppressDown(key.vkCode);
                return 1;
            }
            return alreadySuppressed ? 1 : CallNextHookEx(nullptr, 0, message, reinterpret_cast<LPARAM>(&key));
        }
        const ChordOwner owner = chord_.Owner();
        const bool overlayActive = overlayActive_.load(std::memory_order_acquire);
        const bool capture = owner != ChordOwner::Windows &&
            overlayActive &&
            !menuActive_.load(std::memory_order_acquire) &&
            !modalDialogActive_.load(std::memory_order_acquire) &&
            controlMask_.load(std::memory_order_acquire) == 0 &&
            winMask_.load(std::memory_order_acquire) == 0 && UiHealthy();
        if (!capture) {
            if (alreadySuppressed) return 1;
            return CallNextHookEx(nullptr, 0, message, reinterpret_cast<LPARAM>(&key));
        }

        (void)PostMessageW(controller_, ArrowNavigationMessage(key.vkCode), 0,
                           PackArrowMessageContext(
                               pointerActive_.load(std::memory_order_acquire)));
        suppressedArrows_.SuppressDown(key.vkCode);
        return 1;
    }

    const auto menuCommand = MenuCommandFromVirtualKey(key.vkCode);
    if (IsNativeTileMenuKey(key.vkCode) || menuCommand) {
        const bool modifiersAllowed = controlMask_.load(std::memory_order_acquire) == 0 &&
                                      winMask_.load(std::memory_order_acquire) == 0;
        const auto disposition = suppressed_.ClassifyMenuKey(
            key.vkCode, down, up, menuActive_.load(std::memory_order_acquire),
            modifiersAllowed, UiHealthy());
        if (disposition == MenuKeyDisposition::Suppress) return 1;
        if (disposition == MenuKeyDisposition::Request) {
            const UINT request = menuCommand ? WM_APP_MENU_COMMAND : WM_APP_MENU_KEY;
            const LPARAM payload = menuCommand ? static_cast<LPARAM>(*menuCommand) : 0;
            if (PostMessageW(controller_, request, menuCommand ? 0 : key.vkCode, payload)) {
                suppressed_.SuppressMenuKeyDown(key.vkCode);
                return 1;
            }
        }
    }

    if (down && ShouldOwnOverlayCommand(overlayActive_.load(std::memory_order_acquire),
                                        menuActive_.load(std::memory_order_acquire),
                                        modalDialogActive_.load(std::memory_order_acquire), UiHealthy()) &&
        (key.vkCode == VK_ESCAPE || key.vkCode == VK_RETURN)) {
        const auto action = key.vkCode == VK_ESCAPE ? HookAction::Escape : HookAction::Enter;
        if (PostMessageW(controller_, WM_APP_INPUT, 0,
                         PackHookEvent(action, altMask_.load(std::memory_order_acquire), key.time))) return 1;
    }
    if (down && ShouldOwnOverlayCommand(overlayActive_.load(std::memory_order_acquire),
                                        menuActive_.load(std::memory_order_acquire),
                                        modalDialogActive_.load(std::memory_order_acquire), UiHealthy()) &&
        ((key.vkCode >= 'A' && key.vkCode <= 'Z') || (key.vkCode >= '0' && key.vkCode <= '9'))) {
        if (PostMessageW(controller_, WM_APP_CHAR_JUMP, 0,
                         static_cast<LPARAM>(key.vkCode))) return 1;
    }
    return CallNextHookEx(nullptr, 0, message, reinterpret_cast<LPARAM>(&key));
}

LRESULT InputHook::OnMouse(WPARAM message, const MSLLHOOKSTRUCT& mouse)
{
    if (mouse.flags & (LLMHF_INJECTED | LLMHF_LOWER_IL_INJECTED))
        return CallNextHookEx(nullptr, 0, message, reinterpret_cast<LPARAM>(&mouse));
    const unsigned button = MouseButtonMask(message, mouse);
    if (button && IsMouseButtonUp(message) && suppressedMouseButtons_.Consume(button)) {
        if (suppressedMouseButtons_.Empty() &&
            !mouseHookDesired_.load(std::memory_order_acquire))
            (void)QueueMouseHookUpdate();
        return 1;
    }

    const bool buttonDown = IsMouseButtonDown(message);
    if (!buttonDown || !mouseHookDesired_.load(std::memory_order_acquire))
        return CallNextHookEx(nullptr, 0, message, reinterpret_cast<LPARAM>(&mouse));

    PointerDismissalFacts facts{};
    facts.buttonDown = true;
    facts.healthy = UiHealthy();
    facts.modalDialogActive = modalDialogActive_.load(std::memory_order_acquire);
    facts.pointerActive = pointerActive_.load(std::memory_order_acquire);
    facts.menuActive = menuActive_.load(std::memory_order_acquire);
    facts.overlayActive = overlayActive_.load(std::memory_order_acquire);
    if (facts.menuActive) facts.overMenu = IsPopupMenuAt(mouse.pt, controllerThreadId_);
    else if (facts.overlayActive) facts.overOverlay = IsOverlayAt(mouse.pt, overlay_);

    switch (SelectPointerDismissalTarget(facts)) {
    case PointerDismissalTarget::Menu: {
        if (PostMessageW(controller_, WM_APP_MENU_POINTER,
                         PackMenuPointerX(mouse.pt.x),
                         PackMenuPointerY(mouse.pt.y))) {
            suppressedMouseButtons_.Suppress(button);
            return 1;
        }
        break;
    }
    case PointerDismissalTarget::Overlay:
        if (PostMessageW(controller_, WM_APP_OVERLAY_POINTER, 0, 0)) {
            suppressedMouseButtons_.Suppress(button);
            return 1;
        }
        break;
    default: break;
    }
    return CallNextHookEx(nullptr, 0, message, reinterpret_cast<LPARAM>(&mouse));
}
}
