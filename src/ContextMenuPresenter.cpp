#include "ContextMenuPresenter.h"
#include "UniqueHandles.h"

#include <algorithm>
#include <cwctype>
#include <utility>

namespace alttabc
{
namespace
{
constexpr wchar_t kRenamePromptClass[] = L"AltTabC.RenamePrompt";
constexpr wchar_t kEditFrameClass[] = L"AltTabC.EditFrame";
constexpr int kEditId = 1001;
constexpr int kCloseId = 1002;
constexpr int kEditFrameId = 1003;

struct PromptPalette
{
    COLORREF background{};
    COLORREF input{};
    COLORREF text{};
    COLORREF mutedText{};
    COLORREF border{};
    COLORREF secondary{};
    COLORREF secondaryPressed{};
    COLORREF disabled{};
    COLORREF disabledText{};
    COLORREF accent{};
    COLORREF accentPressed{};
    COLORREF accentText{};
};

struct RenamePromptState
{
    HWND edit{};
    HWND editFrame{};
    HWND submit{};
    HWND description{};
    HWND hint{};
    HBRUSH backgroundBrush{};
    HBRUSH inputBrush{};
    HFONT font{};
    HFONT mediumFont{};
    HFONT headingFont{};
    PromptPalette palette{};
    UINT dpi{ 96 };
    std::optional<std::wstring> result;
    bool done{};

    ~RenamePromptState()
    {
        if (headingFont) DeleteObject(headingFont);
        if (mediumFont) DeleteObject(mediumFont);
        if (font) DeleteObject(font);
        if (inputBrush) DeleteObject(inputBrush);
        if (backgroundBrush) DeleteObject(backgroundBrush);
    }
};

bool IsHighContrastEnabled()
{
    HIGHCONTRASTW highContrast{ sizeof(highContrast) };
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(highContrast), &highContrast, 0) &&
           (highContrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

bool UsesDarkAppTheme()
{
    DWORD lightTheme = 1;
    DWORD size = sizeof(lightTheme);
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &lightTheme, &size);
    return status == ERROR_SUCCESS && lightTheme == 0;
}

PromptPalette MakePromptPalette(bool dark)
{
    const COLORREF accent = GetSysColor(COLOR_HIGHLIGHT);
    const COLORREF accentPressed = GetSysColor(COLOR_HOTLIGHT);
    const COLORREF accentText = GetSysColor(COLOR_HIGHLIGHTTEXT);
    if (IsHighContrastEnabled()) {
        return {
            GetSysColor(COLOR_WINDOW), GetSysColor(COLOR_WINDOW), GetSysColor(COLOR_WINDOWTEXT),
            GetSysColor(COLOR_WINDOWTEXT), GetSysColor(COLOR_WINDOWFRAME), GetSysColor(COLOR_BTNFACE),
            GetSysColor(COLOR_3DLIGHT), GetSysColor(COLOR_3DFACE), GetSysColor(COLOR_GRAYTEXT),
            accent, accentPressed, accentText
        };
    }
    if (dark) {
        return {
            RGB(32, 36, 45), RGB(23, 26, 33), RGB(245, 247, 251), RGB(174, 181, 194),
            RGB(59, 65, 77), RGB(32, 36, 45), RGB(43, 48, 58), RGB(43, 48, 58),
            RGB(109, 116, 128), accent, accentPressed, accentText
        };
    }
    return {
        RGB(255, 255, 255), RGB(255, 255, 255), RGB(23, 26, 32), RGB(96, 103, 116),
        RGB(216, 220, 228), RGB(255, 255, 255), RGB(241, 243, 247), RGB(235, 237, 241),
        RGB(142, 148, 158), accent, accentPressed, accentText
    };
}

std::wstring ReadControlText(HWND control)
{
    const int length = GetWindowTextLengthW(control);
    std::wstring value(static_cast<std::size_t>((std::max)(0, length)) + 1, L'\0');
    const int copied = GetWindowTextW(control, value.data(), length + 1);
    value.resize(copied > 0 ? static_cast<std::size_t>(copied) : 0);
    return value;
}

void TrimName(std::wstring& value)
{
    std::size_t first = 0;
    while (first < value.size() && std::iswspace(value[first])) ++first;
    std::size_t last = value.size();
    while (last > first && std::iswspace(value[last - 1])) --last;
    value = value.substr(first, last - first);
}

bool HasUsableName(HWND edit)
{
    auto name = ReadControlText(edit);
    TrimName(name);
    return !name.empty();
}

void RefreshSubmitState(const RenamePromptState& state)
{
    if (state.submit) EnableWindow(state.submit, HasUsableName(state.edit));
}

COLORREF ButtonFillColor(const DRAWITEMSTRUCT& draw, bool primary, bool close,
                         const PromptPalette& palette)
{
    if (draw.itemState & ODS_DISABLED) return palette.disabled;
    if (primary) return draw.itemState & ODS_SELECTED ? palette.accentPressed : palette.accent;
    if (close && !(draw.itemState & ODS_SELECTED)) return palette.background;
    return draw.itemState & ODS_SELECTED ? palette.secondaryPressed : palette.secondary;
}

void DrawPromptButton(const DRAWITEMSTRUCT& draw, const RenamePromptState& state)
{
    const int savedDc = SaveDC(draw.hDC);
    const bool primary = GetDlgCtrlID(draw.hwndItem) == IDOK;
    const bool close = GetDlgCtrlID(draw.hwndItem) == kCloseId;
    const COLORREF fill = ButtonFillColor(draw, primary, close, state.palette);
    const COLORREF border = primary || close ? fill : state.palette.border;
    const COLORREF text = draw.itemState & ODS_DISABLED
        ? state.palette.disabledText
        : (primary ? state.palette.accentText : state.palette.text);

    RECT bounds = draw.rcItem;
    FillRect(draw.hDC, &bounds, state.backgroundBrush);
    InflateRect(&bounds, -1, -1);
    const int cornerDiameter = MulDiv(close ? 16 : 20, static_cast<int>(state.dpi), 96);
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ previousBrush = SelectObject(draw.hDC, brush);
    HGDIOBJ previousPen = SelectObject(draw.hDC, pen);
    RoundRect(draw.hDC, bounds.left, bounds.top, bounds.right, bounds.bottom,
              cornerDiameter, cornerDiameter);
    SelectObject(draw.hDC, previousPen);
    SelectObject(draw.hDC, previousBrush);
    DeleteObject(pen);
    DeleteObject(brush);

    wchar_t textBuffer[64]{};
    GetWindowTextW(draw.hwndItem, textBuffer, static_cast<int>(std::size(textBuffer)));
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(draw.hwndItem, WM_GETFONT, 0, 0));
    HGDIOBJ previousFont = font ? SelectObject(draw.hDC, font) : nullptr;
    SetBkMode(draw.hDC, TRANSPARENT);
    SetTextColor(draw.hDC, text);
    DrawTextW(draw.hDC, textBuffer, -1, &bounds, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (previousFont) SelectObject(draw.hDC, previousFont);

    if (GetFocus() == draw.hwndItem) {
        InflateRect(&bounds, -MulDiv(3, static_cast<int>(state.dpi), 96),
                    -MulDiv(3, static_cast<int>(state.dpi), 96));
        const COLORREF focusColor = primary ? state.palette.accentText : state.palette.accent;
        HPEN focusPen = CreatePen(PS_SOLID, 1, focusColor);
        HGDIOBJ oldPen = SelectObject(draw.hDC, focusPen);
        HGDIOBJ oldBrush = SelectObject(draw.hDC, GetStockObject(NULL_BRUSH));
        RoundRect(draw.hDC, bounds.left, bounds.top, bounds.right, bounds.bottom,
                  cornerDiameter, cornerDiameter);
        SelectObject(draw.hDC, oldBrush);
        SelectObject(draw.hDC, oldPen);
        DeleteObject(focusPen);
    }
    RestoreDC(draw.hDC, savedDc);
}

void PaintEditFrame(HWND hwnd, const RenamePromptState& state)
{
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(hwnd, &paint);
    const int savedDc = SaveDC(dc);
    const bool focused = GetFocus() == state.edit;
    const COLORREF border = focused ? state.palette.accent : state.palette.border;
    const int penWidth = focused ? MulDiv(2, static_cast<int>(state.dpi), 96) : 1;
    const int cornerDiameter = MulDiv(20, static_cast<int>(state.dpi), 96);

    HBRUSH brush = CreateSolidBrush(state.palette.input);
    HPEN pen = CreatePen(PS_SOLID, (std::max)(1, penWidth), border);
    HGDIOBJ previousBrush = SelectObject(dc, brush);
    HGDIOBJ previousPen = SelectObject(dc, pen);
    RECT bounds{};
    GetClientRect(hwnd, &bounds);
    InflateRect(&bounds, -1, -1);
    RoundRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom,
              cornerDiameter, cornerDiameter);
    SelectObject(dc, previousPen);
    SelectObject(dc, previousBrush);
    DeleteObject(pen);
    DeleteObject(brush);
    RestoreDC(dc, savedDc);
    EndPaint(hwnd, &paint);
}

LRESULT CALLBACK EditFrameProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* state = reinterpret_cast<RenamePromptState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        state = static_cast<RenamePromptState*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        if (!state) return FALSE;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return TRUE;
    }

    switch (message) {
    case WM_PAINT:
        if (state) {
            PaintEditFrame(hwnd, *state);
            return 0;
        }
        break;
    case WM_ERASEBKGND:
        return TRUE;
    case WM_LBUTTONDOWN:
        if (state && state->edit) SetFocus(state->edit);
        return 0;
    case WM_COMMAND:
        return SendMessageW(GetParent(hwnd), message, wParam, lParam);
    case WM_CTLCOLOREDIT:
        if (state && state->inputBrush) {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetBkColor(dc, state->palette.input);
            SetTextColor(dc, state->palette.text);
            return reinterpret_cast<LRESULT>(state->inputBrush);
        }
        break;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK RenamePromptProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* state = reinterpret_cast<RenamePromptState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        state = static_cast<RenamePromptState*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        if (!state) return FALSE;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return TRUE;
    }

    switch (message) {
    case WM_COMMAND:
        if (!state) return 0;
        if (LOWORD(wParam) == kEditId) {
            const UINT notification = HIWORD(wParam);
            const bool focusChanged = notification == EN_SETFOCUS || notification == EN_KILLFOCUS;
            if (notification == EN_CHANGE) RefreshSubmitState(*state);
            if (focusChanged && state->editFrame) {
                InvalidateRect(state->editFrame, nullptr, TRUE);
            }
            if (notification == EN_CHANGE || focusChanged) return 0;
        }
        if (LOWORD(wParam) == IDOK) {
            auto name = ReadControlText(state->edit);
            TrimName(name);
            if (name.empty()) {
                MessageBeep(MB_ICONWARNING);
                SetFocus(state->edit);
                return 0;
            }
            state->result = std::move(name);
            state->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == IDCANCEL) {
            state->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == kCloseId) {
            state->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_DRAWITEM:
        if (state && lParam) {
            const auto& draw = *reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            DrawPromptButton(draw, *state);
            return TRUE;
        }
        break;
    case WM_ERASEBKGND:
        if (state && state->backgroundBrush) {
            RECT bounds{};
            GetClientRect(hwnd, &bounds);
            FillRect(reinterpret_cast<HDC>(wParam), &bounds, state->backgroundBrush);
            return TRUE;
        }
        break;
    case WM_CTLCOLORSTATIC:
        if (state && state->backgroundBrush) {
            HDC dc = reinterpret_cast<HDC>(wParam);
            HWND control = reinterpret_cast<HWND>(lParam);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, control == state->description || control == state->hint
                                 ? state->palette.mutedText
                                 : state->palette.text);
            return reinterpret_cast<LRESULT>(state->backgroundBrush);
        }
        break;
    case WM_CLOSE:
        if (state) state->done = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_NCDESTROY:
        if (state) state->done = true;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool EnsureRenamePromptClasses(HINSTANCE instance)
{
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = RenamePromptProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kRenamePromptClass;
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;

    WNDCLASSEXW editFrameClass{ sizeof(editFrameClass) };
    editFrameClass.lpfnWndProc = EditFrameProc;
    editFrameClass.hInstance = instance;
    editFrameClass.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    editFrameClass.lpszClassName = kEditFrameClass;
    return RegisterClassExW(&editFrameClass) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

HWND CreateModalBackdrop(HWND owner, const RECT& ownerRect, bool dark)
{
    if (!owner || IsHighContrastEnabled()) return nullptr;

    HWND backdrop = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                    L"STATIC", nullptr, WS_POPUP | SS_BLACKRECT,
                                    ownerRect.left, ownerRect.top,
                                    ownerRect.right - ownerRect.left, ownerRect.bottom - ownerRect.top,
                                    owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!backdrop) return nullptr;
    if (!SetLayeredWindowAttributes(backdrop, 0, dark ? 92 : 72, LWA_ALPHA)) {
        DestroyWindow(backdrop);
        return nullptr;
    }
    ShowWindow(backdrop, SW_SHOWNOACTIVATE);
    return backdrop;
}
}

UniqueMenu ContextMenuPresenter::CreateTileMenu(const WindowItem& item, bool hasAlias,
                                                const WindowAudioState& audio) const
{
    UniqueMenu menu(CreatePopupMenu());
    UniqueMenu volume(CreatePopupMenu());
    if (!menu.get() || !volume.get()) return UniqueMenu{};
    AppendMenuW(menu.get(), MF_STRING, static_cast<UINT>(WindowAction::Rename), L"名前を変更(&R)...");
    AppendMenuW(menu.get(), MF_STRING | (hasAlias ? MF_ENABLED : MF_GRAYED),
                static_cast<UINT>(WindowAction::ResetName), L"名前を元に戻す(&B)");
    AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu.get(), MF_STRING, static_cast<UINT>(WindowAction::Defer), L"後回し(&D)");
    AppendMenuW(menu.get(), MF_STRING, static_cast<UINT>(WindowAction::StoreToTray), L"トレイにしまう(&S)");
    AppendMenuW(menu.get(), MF_STRING, static_cast<UINT>(WindowAction::ToggleTopMost),
                item.topMost ? L"最前面固定を解除(&T)" : L"最前面に固定(&T)");
    AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    AppendMenuW(volume.get(), MF_STRING, static_cast<UINT>(WindowAction::VolumeSlider), L"スライダーを開く(&V)...");
    AppendMenuW(volume.get(), MF_SEPARATOR, 0, nullptr);
    for (const auto& [action, label] : {
        std::pair{ WindowAction::Volume0, L"&0%" },
        std::pair{ WindowAction::Volume25, L"&25%" },
        std::pair{ WindowAction::Volume50, L"&50%" },
        std::pair{ WindowAction::Volume75, L"&75%" },
        std::pair{ WindowAction::Volume100, L"&100%" } }) {
        const UINT checked = audio.sessionCount && !audio.mixedVolume &&
            audio.volumePercent == VolumePercentFromAction(action) ? MF_CHECKED : MF_UNCHECKED;
        AppendMenuW(volume.get(), MF_STRING | checked, static_cast<UINT>(action), label);
    }
    const UINT audioEnabled = audio.sessionCount ? MF_ENABLED : MF_GRAYED;
    if (!AppendMenuW(menu.get(), MF_POPUP | audioEnabled,
                     reinterpret_cast<UINT_PTR>(volume.get()), L"音量調整(&V)"))
        return UniqueMenu{};
    (void)volume.release(); // The parent menu now owns the submenu.
    AppendMenuW(menu.get(), MF_STRING | audioEnabled, static_cast<UINT>(WindowAction::ToggleMute),
                audio.allMuted ? L"ミュート解除(&M)" : L"ミュート(&M)");
    if (!audio.sessionCount)
        AppendMenuW(menu.get(), MF_STRING | MF_GRAYED, 0,
                    FAILED(audio.error) ? L"音声を取得できません" : L"音声セッションがありません");
    AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu.get(), MF_STRING, static_cast<UINT>(WindowAction::Close), L"ウィンドウを閉じる(&C)");
    return menu;
}

WindowAction ContextMenuPresenter::ShowTileMenu(HWND owner, POINT screenPoint, const WindowItem& item,
                                                bool hasAlias, const WindowAudioState& audio) const
{
    auto menu = CreateTileMenu(item, hasAlias, audio);
    if (!menu.get()) return WindowAction::None;
    const UINT command = TrackPopupMenuEx(menu.get(), TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                           screenPoint.x, screenPoint.y, owner, nullptr);
    return command ? static_cast<WindowAction>(command) : WindowAction::None;
}

std::optional<std::wstring> ContextMenuPresenter::PromptForName(HWND owner,
                                                                 const std::wstring& currentName) const
{
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!EnsureRenamePromptClasses(instance)) return std::nullopt;

    UINT dpi = 96;
    if (const HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        if (const auto getDpi = reinterpret_cast<UINT(WINAPI*)(HWND)>(GetProcAddress(user32, "GetDpiForWindow"))) {
            if (const UINT currentDpi = getDpi(owner)) dpi = currentDpi;
        }
    }
    const auto scaled = [dpi](int value) { return MulDiv(value, static_cast<int>(dpi), 96); };

    const int width = scaled(500);
    const int height = scaled(260);
    RECT ownerRect{};
    if (!owner || !GetWindowRect(owner, &ownerRect)) {
        ownerRect = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    }
    const int centeredX = ownerRect.left + ((ownerRect.right - ownerRect.left) - width) / 2;
    const int centeredY = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - height) / 2;
    MONITORINFO monitorInfo{ sizeof(monitorInfo) };
    GetMonitorInfoW(MonitorFromRect(&ownerRect, MONITOR_DEFAULTTONEAREST), &monitorInfo);
    const int workLeft = static_cast<int>(monitorInfo.rcWork.left);
    const int workTop = static_cast<int>(monitorInfo.rcWork.top);
    const int workRight = static_cast<int>(monitorInfo.rcWork.right);
    const int workBottom = static_cast<int>(monitorInfo.rcWork.bottom);
    const int x = std::clamp(centeredX, workLeft, (std::max)(workLeft, workRight - width));
    const int y = std::clamp(centeredY, workTop, (std::max)(workTop, workBottom - height));

    RenamePromptState state;
    state.dpi = dpi;
    const bool dark = UsesDarkAppTheme();
    state.palette = MakePromptPalette(dark);
    state.backgroundBrush = CreateSolidBrush(state.palette.background);
    state.inputBrush = CreateSolidBrush(state.palette.input);
    if (!state.backgroundBrush || !state.inputBrush) return std::nullopt;

    HWND backdrop = CreateModalBackdrop(owner, ownerRect, dark);
    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT | WS_EX_TOOLWINDOW,
                                  kRenamePromptClass, L"表示名を変更", WS_POPUP,
                                  x, y, width, height, owner, nullptr, instance, &state);
    if (!window) {
        if (backdrop) DestroyWindow(backdrop);
        return std::nullopt;
    }
    const DWORD cornerPreference = 2;
    DwmSetWindowAttribute(window, 33, &cornerPreference, sizeof(cornerPreference));
    const BOOL immersiveDarkMode = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(window, 20, &immersiveDarkMode, sizeof(immersiveDarkMode));
    HRGN roundedRegion = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                            scaled(32), scaled(32));
    if (roundedRegion && SetWindowRgn(window, roundedRegion, TRUE) == 0)
        DeleteObject(roundedRegion);

    RECT client{};
    GetClientRect(window, &client);
    const int margin = scaled(28);
    const int headingH = scaled(28);
    const int descriptionH = scaled(22);
    const int labelH = scaled(20);
    const int editH = scaled(36);
    const int hintH = scaled(18);
    const int buttonW = scaled(104);
    const int buttonH = scaled(40);
    const int gap = scaled(10);
    const int descriptionGap = scaled(4);
    const int fieldGap = scaled(8);

    HWND heading = CreateWindowExW(WS_EX_TRANSPARENT, L"STATIC", L"表示名を変更",
                                   WS_CHILD | WS_VISIBLE | SS_NOPREFIX,
                                   margin, scaled(24), client.right - margin * 2 - scaled(36), headingH,
                                   window, nullptr, instance, nullptr);
    HWND close = CreateWindowExW(0, L"BUTTON", L"×",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                 client.right - margin - scaled(36), scaled(20), scaled(36), scaled(36),
                                 window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCloseId)), instance, nullptr);
    const int descriptionY = scaled(24) + headingH + descriptionGap;
    state.description = CreateWindowExW(WS_EX_TRANSPARENT, L"STATIC",
                                        L"Alt+Tabのオーバーレイに表示する名前を入力してください。",
                                        WS_CHILD | WS_VISIBLE | SS_NOPREFIX,
                                        margin, descriptionY, client.right - margin * 2, descriptionH,
                                        window, nullptr, instance, nullptr);
    const int labelY = descriptionY + descriptionH + scaled(14);
    HWND label = CreateWindowExW(WS_EX_TRANSPARENT, L"STATIC", L"表示名",
                                 WS_CHILD | WS_VISIBLE | SS_NOPREFIX,
                                 margin, labelY, client.right - margin * 2, labelH,
                                 window, nullptr, instance, nullptr);
    const int editY = labelY + labelH + fieldGap;
    state.editFrame = CreateWindowExW(WS_EX_CONTROLPARENT, kEditFrameClass, nullptr,
                                      WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                                      margin, editY, client.right - margin * 2, editH,
                                      window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kEditFrameId)),
                                      instance, &state);
    state.edit = CreateWindowExW(0, L"EDIT", currentName.c_str(),
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                 scaled(2), scaled(6),
                                 client.right - margin * 2 - scaled(4), editH - scaled(12),
                                 state.editFrame, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kEditId)),
                                 instance, nullptr);
    state.hint = CreateWindowExW(WS_EX_TRANSPARENT, L"STATIC", L"Enterで保存、Escでキャンセル",
                                 WS_CHILD | WS_VISIBLE | SS_NOPREFIX,
                                 margin, editY + editH + scaled(6), client.right - margin * 2, hintH,
                                 window, nullptr, instance, nullptr);
    HWND cancel = CreateWindowExW(0, L"BUTTON", L"キャンセル",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                  client.right - margin - buttonW * 2 - gap, client.bottom - margin - buttonH,
                                  buttonW, buttonH, window,
                                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), instance, nullptr);
    state.submit = CreateWindowExW(0, L"BUTTON", L"保存",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                   client.right - margin - buttonW, client.bottom - margin - buttonH,
                                   buttonW, buttonH, window,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)), instance, nullptr);
    if (!heading || !close || !state.description || !label || !state.editFrame || !state.edit ||
        !state.hint || !cancel || !state.submit) {
        DestroyWindow(window);
        if (backdrop) DestroyWindow(backdrop);
        return std::nullopt;
    }

    state.font = CreateFontW(-scaled(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Yu Gothic UI");
    state.mediumFont = CreateFontW(-scaled(14), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Yu Gothic UI");
    state.headingFont = CreateFontW(-scaled(20), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Yu Gothic UI");
    HFONT effectiveFont = state.font
        ? state.font
        : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    HFONT effectiveMediumFont = state.mediumFont ? state.mediumFont : effectiveFont;
    for (HWND control : { state.description, state.edit, state.hint })
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(effectiveFont), TRUE);
    for (HWND control : { label, cancel, state.submit })
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(effectiveMediumFont), TRUE);
    SendMessageW(heading, WM_SETFONT,
                 reinterpret_cast<WPARAM>(state.headingFont ? state.headingFont : effectiveFont), TRUE);
    SendMessageW(close, WM_SETFONT,
                 reinterpret_cast<WPARAM>(state.headingFont ? state.headingFont : effectiveMediumFont), TRUE);

    TEXTMETRICW textMetrics{};
    HDC editDc = GetDC(state.edit);
    if (editDc) {
        HGDIOBJ previousFont = SelectObject(editDc, effectiveFont);
        GetTextMetricsW(editDc, &textMetrics);
        SelectObject(editDc, previousFont);
        ReleaseDC(state.edit, editDc);
    }
    RECT editFrameBounds{};
    GetClientRect(state.editFrame, &editFrameBounds);
    const int measuredTextHeight = textMetrics.tmHeight > 0
        ? static_cast<int>(textMetrics.tmHeight)
        : scaled(14);
    const int editFrameHeight = static_cast<int>(editFrameBounds.bottom);
    const int editFrameWidth = static_cast<int>(editFrameBounds.right);
    const int editControlHeight = (std::min)(editFrameHeight - scaled(4),
                                              measuredTextHeight + scaled(4));
    const int editControlY = (editFrameHeight - editControlHeight) / 2;
    SetWindowPos(state.edit, nullptr, scaled(2), editControlY,
                 editFrameWidth - scaled(4), editControlHeight,
                 SWP_NOACTIVATE | SWP_NOZORDER);
    SendMessageW(state.edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                 MAKELPARAM(scaled(10), scaled(10)));
    RefreshSubmitState(state);

    const bool ownerWasEnabled = owner && IsWindowEnabled(owner);
    if (ownerWasEnabled) EnableWindow(owner, FALSE);
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(state.edit);
    SendMessageW(state.edit, EM_SETSEL, 0, -1);
    InvalidateRect(close, nullptr, TRUE);

    bool repostQuit = false;
    int quitCode = 0;
    MSG message{};
    while (!state.done) {
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result <= 0) {
            if (result == 0) {
                repostQuit = true;
                quitCode = static_cast<int>(message.wParam);
            }
            break;
        }
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

    if (IsWindow(window)) DestroyWindow(window);
    if (backdrop && IsWindow(backdrop)) DestroyWindow(backdrop);
    if (ownerWasEnabled && owner && IsWindow(owner)) EnableWindow(owner, TRUE);
    if (repostQuit) PostQuitMessage(quitCode);
    return state.result;
}
}
