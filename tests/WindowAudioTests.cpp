#include "WindowAudioTests.h"
#include "../src/ContextMenuPresenter.h"
#include "../src/VolumeDialog.h"
#include "../src/WindowCatalog.h"
#include <commctrl.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <atomic>
#include <cmath>
#include <format>
#include <iostream>
#include <stdexcept>

namespace alttabc
{
struct WindowAudioTestAccess
{
    static void UseSessions(WindowAudio& audio,
        std::initializer_list<Microsoft::WRL::ComPtr<ISimpleAudioVolume>> sessions)
    {
        audio.sessions_ = sessions;
        audio.discoveryError_ = S_OK;
    }
};
}

namespace
{
using namespace alttabc;
using Microsoft::WRL::ComPtr;
void Check(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

class TestVolume final : public ISimpleAudioVolume
{
public:
    float level{ 1.0f };
    BOOL muted{};
    HRESULT writeError{ S_OK };
    unsigned volumeWrites{}, muteWrites{};
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** value) override
    {
        if (!value) return E_POINTER;
        *value = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(ISimpleAudioVolume)) return E_NOINTERFACE;
        *value = static_cast<ISimpleAudioVolume*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG left = --references_;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE SetMasterVolume(float value, LPCGUID) override
    {
        ++volumeWrites;
        if (FAILED(writeError)) return writeError;
        level = value;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMasterVolume(float* value) override { *value = level; return S_OK; }
    HRESULT STDMETHODCALLTYPE SetMute(BOOL value, LPCGUID) override
    {
        ++muteWrites;
        if (FAILED(writeError)) return writeError;
        muted = value;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMute(BOOL* value) override { *value = muted; return S_OK; }
private:
    std::atomic<ULONG> references_{ 1 };
};

struct AudioFixture
{
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"AltTabC Audio Test",
        WS_POPUP | WS_VISIBLE, -32000, -32000, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    WindowCatalog catalog;
    AudioFixture() { Check(hwnd != nullptr, "audio test owner created"); catalog.Synchronize(); }
    ~AudioFixture() { if (IsWindow(hwnd)) DestroyWindow(hwnd); }
    WindowToken Target() const
    {
        const auto* item = catalog.Find(hwnd);
        Check(item != nullptr, "audio target catalogued");
        return item->token;
    }
};

struct MenuDrive
{
    int phase{};
    bool escapeFirst{};
    bool timedOut{};
    ULONGLONG started{ GetTickCount64() };
};

LRESULT CALLBACK MenuOwnerProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* drive = reinterpret_cast<MenuDrive*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        drive = static_cast<MenuDrive*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(drive));
    }
    if (drive) {
        if (message == WM_TIMER) {
            if (GetTickCount64() - drive->started > 2000) { drive->timedOut = true; EndMenu(); }
            else if (drive->phase == 0) { PostMessageW(hwnd, WM_KEYDOWN, 'V', 1); ++drive->phase; }
            else if (drive->phase == 1) {
                PostMessageW(hwnd, WM_KEYDOWN, drive->escapeFirst ? VK_ESCAPE : VK_RETURN, 1);
                ++drive->phase;
            } else if (drive->phase == 2 && drive->escapeFirst) {
                PostMessageW(hwnd, WM_KEYDOWN, 'C', 1);
                ++drive->phase;
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void NativeSubmenuTest(bool escapeFirst)
{
    ContextMenuPresenter presenter;
    const WindowAudioState state{ 2, 50, false, false, S_OK };
    auto menu = presenter.CreateTileMenu({}, false, state);
    MenuDrive drive;
    drive.escapeFirst = escapeFirst;
    WNDCLASSW wc{};
    wc.lpfnWndProc = MenuOwnerProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"AltTabC.AudioMenuTest";
    RegisterClassW(&wc);
    HWND owner = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"Audio menu test",
        WS_POPUP, -32000, -32000, 1, 1, nullptr, nullptr, wc.hInstance, &drive);
    Check(owner != nullptr, "menu test owner created");
    SetTimer(owner, 1, 50, nullptr);
    const HWND foreground = GetForegroundWindow();
    const UINT selected = TrackPopupMenuEx(menu.get(), TPM_RETURNCMD | TPM_NONOTIFY,
        -32000, -32000, owner, nullptr);
    const bool keptForeground = GetForegroundWindow() == foreground;
    KillTimer(owner, 1);
    DestroyWindow(owner);
    if (drive.timedOut)
        throw std::runtime_error("native menu key forwarding timed out");
    Check(selected == static_cast<UINT>(escapeFirst ? WindowAction::Close : WindowAction::VolumeSlider),
        "native submenu selects its first item or returns one level with Escape");
    Check(keptForeground, "submenu keyboard navigation preserves the working application's activation");
}

struct DialogDrive
{
    TestVolume* first{};
    TestVolume* second{};
    int phase{};
    bool operated{}, keyboardWorked{}, ownerDisabled{}, timedOut{};
    ULONGLONG started{ GetTickCount64() };
};
DialogDrive* activeDialogDrive{};

void CALLBACK DriveVolumeDialog(HWND, UINT, UINT_PTR, DWORD)
{
    // A timer on this test's UI thread operates only its own modal dialog.
    HWND dialog{};
    EnumThreadWindows(GetCurrentThreadId(), [](HWND candidate, LPARAM raw) -> BOOL {
        wchar_t name[64]{};
        GetClassNameW(candidate, name, 64);
        if (std::wstring_view(name) != L"AltTabC.VolumeDialog") return TRUE;
        *reinterpret_cast<HWND*>(raw) = candidate;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&dialog));
    if (!dialog) return;
    auto* drive = activeDialogDrive;
    if (!drive) return;
    if (GetTickCount64() - drive->started > 2000) {
        drive->timedOut = true;
        PostMessageW(dialog, WM_CLOSE, 0, 0);
        return;
    }
    const HWND slider = GetDlgItem(dialog, 1001);
    if (drive->phase++ == 0) {
        drive->ownerDisabled = !IsWindowEnabled(GetWindow(dialog, GW_OWNER));
        SendMessageW(slider, TBM_SETPOS, TRUE, 37);
        SendMessageW(dialog, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, 37), reinterpret_cast<LPARAM>(slider));
        drive->operated = drive->first->level == 0.37f && drive->second->level == 0.37f;
        PostMessageW(slider, WM_KEYDOWN, VK_RIGHT, 1);
    } else {
        drive->keyboardWorked = drive->first->level == 0.38f && drive->second->level == 0.38f;
        PostMessageW(dialog, WM_KEYDOWN, VK_ESCAPE, 1);
    }
}

void AllOutputSessionsTest()
{
    // These are silent, non-persistent sessions belonging only to this test process.
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Check(SUCCEEDED(initialized), "test COM apartment initialized");
    struct ApartmentExit { ~ApartmentExit() { CoUninitialize(); } } apartmentExit;
    ComPtr<IMMDeviceEnumerator> devices;
    Check(SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&devices))), "test audio enumerator created");
    ComPtr<IMMDeviceCollection> outputs;
    Check(SUCCEEDED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &outputs)), "test outputs enumerated");
    UINT count{};
    outputs->GetCount(&count);
    std::vector<ComPtr<IAudioClient>> clients;
    std::vector<ComPtr<ISimpleAudioVolume>> volumes;
    for (UINT index = 0; index < count; ++index) {
        ComPtr<IMMDevice> device;
        ComPtr<IAudioClient> client;
        if (FAILED(outputs->Item(index, &device)) || FAILED(device->Activate(__uuidof(IAudioClient),
            CLSCTX_ALL, nullptr, reinterpret_cast<void**>(client.GetAddressOf())))) continue;
        WAVEFORMATEX* format{};
        if (FAILED(client->GetMixFormat(&format))) continue;
        GUID sessionId{};
        CoCreateGuid(&sessionId);
        const HRESULT hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_NOPERSIST,
            1000000, 0, format, &sessionId);
        CoTaskMemFree(format);
        if (FAILED(hr)) continue;
        ComPtr<ISimpleAudioVolume> volume;
        if (FAILED(client->GetService(IID_PPV_ARGS(&volume)))) continue;
        clients.push_back(std::move(client));
        volumes.push_back(std::move(volume));
    }
    if (volumes.empty()) {
        std::cout << "Audio output integration: skipped (no usable output).\n";
        return;
    }
    AudioFixture fixture;
    WindowAudio audio(fixture.catalog, fixture.Target());
    Check(audio.ReadState().sessionCount >= volumes.size(), "sessions found on every usable output");
    const auto result = audio.SetVolume(37);
    Check(SUCCEEDED(result.error) && result.changed >= volumes.size(), "all-output volume command succeeded");
    for (const auto& volume : volumes) {
        float level{};
        Check(SUCCEEDED(volume->GetMasterVolume(&level)) && std::abs(level - 0.37f) < 0.001f,
            "volume reached each real output session");
    }
    Check(SUCCEEDED(audio.ToggleMute().error), "real sessions muted");
    for (const auto& volume : volumes) {
        BOOL muted{};
        Check(SUCCEEDED(volume->GetMute(&muted)) && muted, "mute reached each real output session");
    }
    std::cout << "Audio output integration: " << volumes.size() << " output(s) passed.\n";
}
}

void RunWindowAudioTests()
{
    AudioFixture fixture;
    WindowAudio audio(fixture.catalog, fixture.Target());
    ComPtr<TestVolume> first, second;
    first.Attach(new TestVolume);
    second.Attach(new TestVolume);
    first->level = 0.25f;
    first->muted = TRUE;
    second->level = 0.75f;
    WindowAudioTestAccess::UseSessions(audio, { first, second });
    auto state = audio.ReadState();
    Check(state.sessionCount == 2 && state.volumePercent == 75 && state.mixedVolume && !state.allMuted,
        "sessions across outputs aggregate maximum volume and mixed mute state");
    auto result = audio.ToggleMute();
    Check(result.changed == 2 && first->muted && second->muted,
        "mixed mute state mutes every matching session");
    result = audio.ToggleMute();
    Check(result.changed == 2 && !first->muted && !second->muted,
        "all-muted state unmutes every matching session");
    first->muted = TRUE;
    result = audio.SetVolume(50);
    Check(result.changed == 2 && first->level == 0.5f && second->level == 0.5f &&
        first->muted && !second->muted, "volume adjustment preserves each session's mute flag");
    const unsigned writes = first->volumeWrites;
    Check(audio.SetVolume(101).error == E_INVALIDARG && first->volumeWrites == writes,
        "out-of-range volume does not write any session");
    first->writeError = E_FAIL;
    result = audio.SetVolume(25);
    Check(result.changed == 1 && FAILED(result.error) && second->level == 0.25f,
        "a failed session does not prevent other outputs from being updated and is reported");
    fixture.catalog.Invalidate(fixture.hwnd);
    const unsigned remainingWrites = second->volumeWrites;
    Check(audio.SetVolume(75).error == E_HANDLE && second->volumeWrites == remainingWrites,
        "invalidated window identity prevents all audio writes");

    ContextMenuPresenter presenter;
    auto menu = presenter.CreateTileMenu({}, false, { 2, 50, true, false, S_OK });
    const HMENU submenu = GetSubMenu(menu.get(), 7);
    Check(submenu && GetMenuItemID(submenu, 0) == static_cast<UINT>(WindowAction::VolumeSlider) &&
        GetMenuItemCount(submenu) == 7, "volume submenu begins with the slider, then five presets");
    Check((GetMenuState(submenu, static_cast<UINT>(WindowAction::Volume50), MF_BYCOMMAND) & MF_CHECKED) != 0,
        "matching uniform volume preset is checked");
    wchar_t label[64]{};
    GetMenuStringW(menu.get(), static_cast<UINT>(WindowAction::ToggleMute), label, 64, MF_BYCOMMAND);
    Check(std::wstring_view(label) == L"ミュート解除(&M)", "all-muted menu offers unmute");
    auto noAudio = presenter.CreateTileMenu({}, false, {});
    Check((GetMenuState(noAudio.get(), static_cast<UINT>(WindowAction::ToggleMute), MF_BYCOMMAND) & MF_GRAYED) != 0,
        "missing audio sessions disable mute");
}

void RunVisibleAudioTests()
{
    NativeSubmenuTest(false);
    NativeSubmenuTest(true);
    AudioFixture fixture;
    WindowAudio audio(fixture.catalog, fixture.Target());
    ComPtr<TestVolume> first, second;
    first.Attach(new TestVolume);
    second.Attach(new TestVolume);
    first->muted = TRUE;
    WindowAudioTestAccess::UseSessions(audio, { first, second });
    DialogDrive drive{ first.Get(), second.Get() };
    activeDialogDrive = &drive;
    const UINT_PTR timer = SetTimer(nullptr, 0, 50, DriveVolumeDialog);
    const bool shown = ShowVolumeDialog(fixture.hwnd, L"AltTabC 音量テスト", audio);
    KillTimer(nullptr, timer);
    activeDialogDrive = nullptr;
    Check(shown && !drive.timedOut && drive.operated && drive.keyboardWorked && drive.ownerDisabled &&
        IsWindowEnabled(fixture.hwnd) && first->muted && !second->muted,
        "modal slider applies drag and arrow changes, retains mute, and restores its owner after Escape");
    AllOutputSessionsTest();
    std::cout << "Audio menu and slider tests passed.\n";
}
