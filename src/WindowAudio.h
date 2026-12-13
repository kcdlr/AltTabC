#pragma once
#include "CoreTypes.h"
#include "UniqueHandles.h"
#include <audiopolicy.h>
#include <wrl/client.h>

namespace alttabc
{
class WindowCatalog;
struct WindowAudioTestAccess;

struct WindowAudioState
{
    std::size_t sessionCount{};
    int volumePercent{};
    bool allMuted{};
    bool mixedVolume{};
    HRESULT error{ S_OK };
};

struct AudioChangeResult
{
    std::size_t changed{};
    HRESULT error{ S_OK };
};

// A short-lived view of an application's existing sessions on all active outputs.
// Session references stay on the COM apartment that opened this object.
class WindowAudio
{
public:
    WindowAudio(const WindowCatalog& catalog, const WindowToken& target);
    ~WindowAudio();
    WindowAudio(const WindowAudio&) = delete;
    WindowAudio& operator=(const WindowAudio&) = delete;
    [[nodiscard]] WindowAudioState ReadState() const;
    AudioChangeResult SetVolume(int percent) const;
    AudioChangeResult ToggleMute() const;
private:
    friend struct WindowAudioTestAccess;
    void CollectSessions();
    const WindowCatalog& catalog_;
    WindowToken target_;
    HRESULT apartmentResult_{};
    HRESULT discoveryError_{ S_OK };
    std::vector<UniqueHandle> processes_;
    std::vector<Microsoft::WRL::ComPtr<ISimpleAudioVolume>> sessions_;
};
}
