#include "WindowCommandsTests.h"
#include "../src/WindowCatalog.h"
#include "../src/WindowCommands.h"
#include "../src/ZOrderPolicy.h"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace
{
using namespace alttabc;

void Check(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

WindowToken Token(std::uintptr_t hwnd)
{
    return { reinterpret_cast<HWND>(hwnd), 1, static_cast<DWORD>(hwnd),
             static_cast<DWORD>(hwnd + 10), std::nullopt };
}

void ZOrderPolicyTests()
{
    const auto a = Token(1), b = Token(2), c = Token(3), d = Token(4);
    const auto topMostA = Token(11), topMostB = Token(12), missing = Token(99);

    auto plan = PlanNormalZOrderPlacement(a, std::vector<ZOrderEntry>{
        { b, false }, { c, false }, { a, false }, { d, false }
    });
    Check(plan.kind == ZOrderPlacementKind::AfterWindow && plan.insertAfter == c,
          "a middle normal window uses its preceding normal anchor");

    plan = PlanNormalZOrderPlacement(d, std::vector<ZOrderEntry>{
        { d, false }, { a, false }, { b, false }, { c, false }
    });
    Check(plan.kind == ZOrderPlacementKind::NormalBandFront,
          "the first normal window uses the normal band front");

    plan = PlanNormalZOrderPlacement(d, std::vector<ZOrderEntry>{
        { a, false }, { b, false }, { c, false }, { d, false }
    });
    Check(plan.kind == ZOrderPlacementKind::AfterWindow && plan.insertAfter == c,
          "the last normal window uses the preceding normal anchor");

    plan = PlanNormalZOrderPlacement(c, std::vector<ZOrderEntry>{
        { topMostA, true }, { c, false }, { topMostB, true }, { a, false }, { b, false }
    });
    Check(plan.kind == ZOrderPlacementKind::NormalBandFront,
          "topmost windows are omitted before selecting the normal front");

    plan = PlanNormalZOrderPlacement(c, std::vector<ZOrderEntry>{
        { a, false }, { topMostA, true }, { topMostB, true }, { c, false }, { b, false }
    });
    Check(plan.kind == ZOrderPlacementKind::AfterWindow && plan.insertAfter == a,
          "multiple topmost windows are skipped when selecting an anchor");

    plan = PlanNormalZOrderPlacement(topMostA, std::vector<ZOrderEntry>{
        { a, false }, { topMostA, true }, { b, false }
    });
    Check(plan.kind == ZOrderPlacementKind::NoOp,
          "a topmost source never produces a placement command");

    plan = PlanNormalZOrderPlacement(c, std::vector<ZOrderEntry>{
        { topMostA, true }, { c, false }, { topMostB, true }
    });
    Check(plan.kind == ZOrderPlacementKind::NoOp,
          "a single normal window needs no relative placement");
    Check(PlanNormalZOrderPlacement(missing, std::vector<ZOrderEntry>{
              { a, false }, { b, false }
          }).kind == ZOrderPlacementKind::NoOp,
          "a missing source cannot produce a placement command");
}

struct TestWindows
{
    std::vector<HWND> handles;

    ~TestWindows()
    {
        for (const HWND hwnd : handles)
            if (IsWindow(hwnd)) DestroyWindow(hwnd);
    }

    HWND Create(const wchar_t* title)
    {
        const HWND hwnd = CreateWindowExW(
            WS_EX_APPWINDOW | WS_EX_NOACTIVATE, L"STATIC", title,
            WS_POPUP | WS_VISIBLE, -32000, -32000, 1, 1,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hwnd) throw std::runtime_error("failed to create a Z-order test window");
        handles.push_back(hwnd);
        return hwnd;
    }
};

constexpr UINT kPositionFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                                SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS;
constexpr UINT kTopMostFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                               SWP_ASYNCWINDOWPOS;

void Position(HWND hwnd, HWND insertAfter)
{
    if (!SetWindowPos(hwnd, insertAfter, 0, 0, 0, 0,
                      SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER))
        throw std::runtime_error("failed to arrange Z-order test windows");
}

bool IsTopMost(HWND hwnd)
{
    return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

std::vector<HWND> FilteredZOrder(const std::vector<HWND>& expected)
{
    struct Context
    {
        const std::vector<HWND>* expected;
        std::vector<HWND>* result;
    };
    std::vector<HWND> result;
    Context context{ &expected, &result };
    EnumWindows([](HWND hwnd, LPARAM raw) -> BOOL {
        auto& context = *reinterpret_cast<Context*>(raw);
        if (std::find(context.expected->begin(), context.expected->end(), hwnd) !=
            context.expected->end())
            context.result->push_back(hwnd);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&context));
    return result;
}

unsigned capturedCalls{};
HWND capturedSource{};
HWND capturedInsertAfter{};
UINT capturedFlags{};
unsigned capturedTitleCalls{};
HWND capturedTitleWindow{};
UINT capturedTitleMessage{};
UINT capturedTitleFlags{};
UINT capturedTitleTimeout{};
std::wstring capturedTitle;

BOOL WINAPI CapturePosition(HWND hwnd, HWND insertAfter, int, int, int, int, UINT flags)
{
    ++capturedCalls;
    capturedSource = hwnd;
    capturedInsertAfter = insertAfter;
    capturedFlags = flags;
    return TRUE;
}

BOOL WINAPI FailPosition(HWND hwnd, HWND insertAfter, int, int, int, int, UINT flags)
{
    CapturePosition(hwnd, insertAfter, 0, 0, 0, 0, flags);
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

void ResetCapture()
{
    capturedCalls = 0;
    capturedSource = nullptr;
    capturedInsertAfter = nullptr;
    capturedFlags = 0;
    capturedTitleCalls = 0;
    capturedTitleWindow = nullptr;
    capturedTitleMessage = 0;
    capturedTitleFlags = 0;
    capturedTitleTimeout = 0;
    capturedTitle.clear();
}

LRESULT WINAPI CaptureTitle(HWND hwnd, UINT message, WPARAM, LPARAM payload,
                            UINT flags, UINT timeout, PDWORD_PTR result)
{
    ++capturedTitleCalls;
    capturedTitleWindow = hwnd;
    capturedTitleMessage = message;
    capturedTitleFlags = flags;
    capturedTitleTimeout = timeout;
    capturedTitle = reinterpret_cast<const wchar_t*>(payload);
    if (result) *result = TRUE;
    return TRUE;
}

LRESULT WINAPI RejectTitle(HWND hwnd, UINT message, WPARAM wParam, LPARAM payload,
                           UINT flags, UINT timeout, PDWORD_PTR result)
{
    CaptureTitle(hwnd, message, wParam, payload, flags, timeout, result);
    if (result) *result = FALSE;
    return TRUE;
}

LRESULT WINAPI FailTitle(HWND hwnd, UINT message, WPARAM wParam, LPARAM payload,
                         UINT flags, UINT timeout, PDWORD_PTR result)
{
    CaptureTitle(hwnd, message, wParam, payload, flags, timeout, result);
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

LRESULT WINAPI TimeoutTitle(HWND hwnd, UINT message, WPARAM wParam, LPARAM payload,
                            UINT flags, UINT timeout, PDWORD_PTR result)
{
    CaptureTitle(hwnd, message, wParam, payload, flags, timeout, result);
    SetLastError(ERROR_SUCCESS);
    return FALSE;
}

WindowToken CatalogToken(WindowCatalog& catalog, HWND hwnd)
{
    const WindowItem* item = catalog.Find(hwnd);
    if (!item) throw std::runtime_error("Z-order test window was not cataloged");
    return item->token;
}

void WindowCommandTests()
{
    TestWindows windows;
    const HWND topMost = windows.Create(L"AltTabC Z-order topmost");
    const HWND a = windows.Create(L"AltTabC Z-order A");
    const HWND b = windows.Create(L"AltTabC Z-order B");
    const HWND c = windows.Create(L"AltTabC Z-order C");

    Position(topMost, HWND_TOPMOST);
    Position(c, HWND_TOP);
    Position(b, HWND_TOP);
    Position(a, HWND_TOP);
    Check(FilteredZOrder(windows.handles) == std::vector<HWND>({ topMost, a, b, c }),
          "test windows start in the expected Z order");

    WindowCatalog catalog;
    catalog.Synchronize();
    const WindowToken topMostToken = CatalogToken(catalog, topMost);
    const WindowToken aToken = CatalogToken(catalog, a);
    const WindowToken bToken = CatalogToken(catalog, b);
    const WindowToken cToken = CatalogToken(catalog, c);
    WindowCommands commands(catalog);

    ResetCapture();
    auto commandResult = commands.ToggleTopMost(aToken, &CapturePosition);
    Check(commandResult == CommandResult::Pending &&
          capturedCalls == 1 && capturedSource == a &&
          capturedInsertAfter == HWND_TOPMOST && capturedFlags == kTopMostFlags,
          "topmost enable is queued with asynchronous non-activating flags");

    ResetCapture();
    commandResult = commands.ToggleTopMost(
        topMostToken, &CapturePosition);
    Check(commandResult == CommandResult::Pending &&
          capturedCalls == 1 && capturedSource == topMost &&
          capturedInsertAfter == HWND_NOTOPMOST && capturedFlags == kTopMostFlags,
          "topmost disable is queued without synchronously reading back state");

    ResetCapture();
    commandResult = commands.ToggleTopMost(aToken, &FailPosition);
    Check(commandResult == CommandResult::Failed && capturedCalls == 1,
          "a failed topmost queue request is reported immediately");

    ResetCapture();
    auto titleResult = commands.SetTitle(aToken, L"AltTabC renamed", &CaptureTitle);
    Check(titleResult.status == TitleCommandStatus::Success && capturedTitleCalls == 1 &&
          capturedTitleWindow == a && capturedTitleMessage == WM_SETTEXT &&
          capturedTitleFlags == (SMTO_ABORTIFHUNG | SMTO_BLOCK) &&
          capturedTitleTimeout == 250 && capturedTitle == L"AltTabC renamed",
          "native title writes use bounded synchronous WM_SETTEXT");

    ResetCapture();
    titleResult = commands.SetTitle(aToken, L"rejected", &RejectTitle);
    Check(titleResult.status == TitleCommandStatus::Failed &&
          titleResult.error == ERROR_GEN_FAILURE && capturedTitleCalls == 1,
          "a delivered but rejected WM_SETTEXT is reported as failed");

    ResetCapture();
    titleResult = commands.SetTitle(aToken, L"failed", &FailTitle);
    Check(titleResult.status == TitleCommandStatus::Failed &&
          titleResult.error == ERROR_ACCESS_DENIED && capturedTitleCalls == 1,
          "a WM_SETTEXT API failure preserves its error");

    ResetCapture();
    titleResult = commands.SetTitle(aToken, L"timeout", &TimeoutTitle);
    Check(titleResult.status == TitleCommandStatus::TimedOut &&
          titleResult.error == ERROR_TIMEOUT && capturedTitleCalls == 1,
          "a WM_SETTEXT timeout is classified separately");

    titleResult = commands.SetTitle(aToken, L"Actual title");
    const auto actualTitle = commands.ReadTitle(aToken);
    Check(titleResult.status == TitleCommandStatus::Success &&
          actualTitle == std::optional<std::wstring>(L"Actual title"),
          "the native title command changes the window title");

    const std::vector<WindowToken> frontOrder{ cToken, topMostToken, aToken, bToken };
    ResetCapture();
    auto result = commands.MatchRuntimeZOrder(cToken, frontOrder, &CapturePosition);
    Check(result.status == ZOrderSyncStatus::QueuedUnverified && capturedCalls == 1 &&
          capturedSource == c && capturedInsertAfter == HWND_TOP &&
          capturedFlags == kPositionFlags,
          "the first normal window uses HWND_TOP with non-activating safe flags");

    result = commands.MatchRuntimeZOrder(cToken, frontOrder);
    Check(result.status == ZOrderSyncStatus::QueuedUnverified && result.insertAfter == HWND_TOP,
          "a normal-front Z-order request is accepted");
    Check(FilteredZOrder(windows.handles) == std::vector<HWND>({ topMost, c, a, b }),
          "a normal window moves to the front without crossing the topmost band");
    Check(IsTopMost(topMost) && !IsTopMost(a) && !IsTopMost(b) && !IsTopMost(c),
          "normal-front placement preserves every topmost attribute");

    const std::vector<WindowToken> middleOrder{ topMostToken, aToken, cToken, bToken };
    result = commands.MatchRuntimeZOrder(cToken, middleOrder);
    Check(result.status == ZOrderSyncStatus::QueuedUnverified && result.insertAfter == a,
          "a middle normal window uses the preceding normal HWND");
    Check(FilteredZOrder(windows.handles) == std::vector<HWND>({ topMost, a, c, b }),
          "a normal window moves behind another normal window");
    Check(IsTopMost(topMost) && !IsTopMost(c),
          "normal-to-normal placement preserves topmost attributes");

    ResetCapture();
    result = commands.MatchRuntimeZOrder(
        topMostToken, std::vector<WindowToken>{ aToken, topMostToken, cToken, bToken },
        &CapturePosition);
    Check(result.status == ZOrderSyncStatus::NoOp && capturedCalls == 0 &&
          IsTopMost(topMost),
          "a topmost source never reaches SetWindowPos");

    ResetCapture();
    const std::vector<WindowToken> failedOrder{ topMostToken, aToken, bToken, cToken };
    result = commands.MatchRuntimeZOrder(cToken, failedOrder, &FailPosition);
    Check(result.status == ZOrderSyncStatus::Failed && result.error == ERROR_ACCESS_DENIED &&
          capturedCalls == 1 && failedOrder.back() == cToken,
          "an API failure leaves the desired runtime order untouched");

    DestroyWindow(b);
    ResetCapture();
    result = commands.MatchRuntimeZOrder(cToken, failedOrder, &CapturePosition);
    Check(result.status == ZOrderSyncStatus::InvalidTarget && capturedCalls == 0,
          "a destroyed anchor suppresses the Z-order command");
    Check(IsTopMost(topMost) && !IsTopMost(a) && !IsTopMost(c),
          "a destroyed anchor leaves topmost attributes unchanged");

    DestroyWindow(c);
    result = commands.MatchRuntimeZOrder(cToken, failedOrder);
    Check(result.status == ZOrderSyncStatus::InvalidTarget,
          "a destroyed source fails closed");

    ResetCapture();
    titleResult = commands.SetTitle(cToken, L"stale", &CaptureTitle);
    Check(titleResult.status == TitleCommandStatus::InvalidTarget && capturedTitleCalls == 0,
          "an invalid title target never reaches WM_SETTEXT");
}
}

void RunWindowCommandsTests()
{
    ZOrderPolicyTests();
    WindowCommandTests();
}
