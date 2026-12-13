#include "WindowAudio.h"
#include "WindowCatalog.h"

#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace alttabc
{
namespace
{
using Microsoft::WRL::ComPtr;

void RememberError(HRESULT& first, HRESULT result)
{
    if (SUCCEEDED(first) && FAILED(result)) first = result;
}

std::wstring ProcessPath(HANDLE process)
{
    std::wstring path(32768, L'\0');
    DWORD length = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process, 0, path.data(), &length)) return {};
    path.resize(length);
    return path;
}

bool IsDescendant(DWORD pid, DWORD ancestor, const std::unordered_map<DWORD, DWORD>& parents)
{
    std::unordered_set<DWORD> visited;
    while (pid && visited.insert(pid).second) {
        const auto parent = parents.find(pid);
        if (parent == parents.end()) return false;
        if (parent->second == ancestor) return true;
        pid = parent->second;
    }
    return false;
}

std::unordered_set<DWORD> AudioProcessIds(DWORD target, std::vector<UniqueHandle>& processes)
{
    std::unordered_set<DWORD> ids{ target };
    UniqueHandle root(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, target));
    if (!root) return ids;
    const auto path = ProcessPath(root.get());
    FILETIME created{}, exited{}, kernel{}, user{};
    const bool hasCreationTime = GetProcessTimes(root.get(), &created, &exited, &kernel, &user) != FALSE;
    processes.push_back(std::move(root));
    if (path.empty()) return ids;

    UniqueHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot) return ids;
    PROCESSENTRY32W entry{ sizeof(entry) };
    std::unordered_map<DWORD, DWORD> parents;
    if (!Process32FirstW(snapshot.get(), &entry)) return ids;
    do { parents.emplace(entry.th32ProcessID, entry.th32ParentProcessID); }
    while (Process32NextW(snapshot.get(), &entry));

    for (const auto& [pid, parent] : parents) {
        (void)parent;
        if (pid == target || !IsDescendant(pid, target, parents)) continue;
        UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        if (!process) continue;
        const auto candidate = ProcessPath(process.get());
        if (candidate.empty() || CompareStringOrdinal(path.c_str(), -1, candidate.c_str(), -1, TRUE) != CSTR_EQUAL)
            continue;
        FILETIME childCreated{};
        if (hasCreationTime && (!GetProcessTimes(process.get(), &childCreated, &exited, &kernel, &user) ||
                                CompareFileTime(&childCreated, &created) < 0))
            continue;
        ids.insert(pid);
        processes.push_back(std::move(process));
    }
    return ids;
}
}

WindowAudio::WindowAudio(const WindowCatalog& catalog, const WindowToken& target)
    : catalog_(catalog), target_(target),
      apartmentResult_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))
{
    if (FAILED(apartmentResult_) && apartmentResult_ != RPC_E_CHANGED_MODE) {
        discoveryError_ = apartmentResult_;
        return;
    }
    if (!catalog_.ValidateIdentity(target_)) {
        discoveryError_ = E_HANDLE;
        return;
    }
    CollectSessions();
}

WindowAudio::~WindowAudio()
{
    sessions_.clear();
    if (SUCCEEDED(apartmentResult_)) CoUninitialize();
}

void WindowAudio::CollectSessions()
{
    const auto pids = AudioProcessIds(target_.processId, processes_);
    ComPtr<IMMDeviceEnumerator> devices;
    discoveryError_ = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&devices));
    if (FAILED(discoveryError_)) return;
    ComPtr<IMMDeviceCollection> outputs;
    discoveryError_ = devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &outputs);
    if (FAILED(discoveryError_)) return;
    UINT count{};
    discoveryError_ = outputs->GetCount(&count);
    if (FAILED(discoveryError_)) return;

    for (UINT index = 0; index < count; ++index) {
        ComPtr<IMMDevice> output;
        HRESULT hr = outputs->Item(index, &output);
        if (FAILED(hr)) { RememberError(discoveryError_, hr); continue; }
        ComPtr<IAudioSessionManager2> manager;
        hr = output->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void**>(manager.GetAddressOf()));
        if (FAILED(hr)) { RememberError(discoveryError_, hr); continue; }
        ComPtr<IAudioSessionEnumerator> enumerator;
        hr = manager->GetSessionEnumerator(&enumerator);
        if (FAILED(hr)) { RememberError(discoveryError_, hr); continue; }
        int sessionCount{};
        hr = enumerator->GetCount(&sessionCount);
        if (FAILED(hr)) { RememberError(discoveryError_, hr); continue; }

        for (int sessionIndex = 0; sessionIndex < sessionCount; ++sessionIndex) {
            ComPtr<IAudioSessionControl> control;
            if (FAILED(enumerator->GetSession(sessionIndex, &control))) continue;
            ComPtr<IAudioSessionControl2> control2;
            if (FAILED(control.As(&control2))) continue;
            DWORD pid{};
            // Cross-process shared sessions cannot be safely attributed to one app.
            if (control2->GetProcessId(&pid) != S_OK || !pids.contains(pid)) continue;
            AudioSessionState state{};
            hr = control->GetState(&state);
            if (FAILED(hr)) { RememberError(discoveryError_, hr); continue; }
            if (state == AudioSessionStateExpired) continue;
            ComPtr<ISimpleAudioVolume> volume;
            hr = control.As(&volume);
            if (FAILED(hr)) { RememberError(discoveryError_, hr); continue; }
            sessions_.push_back(std::move(volume));
        }
    }
}

WindowAudioState WindowAudio::ReadState() const
{
    WindowAudioState result;
    result.error = discoveryError_;
    if (!catalog_.ValidateIdentity(target_)) { result.error = E_HANDLE; return result; }
    float lowest = 1.0f, highest = 0.0f;
    bool allMuted = true;
    for (const auto& session : sessions_) {
        BOOL muted{};
        float level{};
        HRESULT hr = session->GetMute(&muted);
        if (SUCCEEDED(hr)) hr = session->GetMasterVolume(&level);
        if (FAILED(hr)) { RememberError(result.error, hr); continue; }
        ++result.sessionCount;
        allMuted = allMuted && muted != FALSE;
        lowest = (std::min)(lowest, level);
        highest = (std::max)(highest, level);
    }
    result.allMuted = result.sessionCount != 0 && allMuted;
    result.volumePercent = std::clamp(static_cast<int>(std::lround(highest * 100)), 0, 100);
    result.mixedVolume = result.sessionCount > 1 && highest - lowest > 0.005f;
    return result;
}

AudioChangeResult WindowAudio::SetVolume(int percent) const
{
    if (percent < 0 || percent > 100) return { 0, E_INVALIDARG };
    if (!catalog_.ValidateIdentity(target_)) return { 0, E_HANDLE };
    AudioChangeResult result{ 0, discoveryError_ };
    for (const auto& session : sessions_) {
        const HRESULT hr = session->SetMasterVolume(static_cast<float>(percent) / 100.0f, nullptr);
        if (SUCCEEDED(hr)) ++result.changed;
        else RememberError(result.error, hr);
    }
    return result;
}

AudioChangeResult WindowAudio::ToggleMute() const
{
    if (!catalog_.ValidateIdentity(target_)) return { 0, E_HANDLE };
    bool allMuted = true;
    for (const auto& session : sessions_) {
        BOOL muted{};
        const HRESULT hr = session->GetMute(&muted);
        if (FAILED(hr)) return { 0, hr };
        allMuted = allMuted && muted != FALSE;
    }
    AudioChangeResult result{ 0, discoveryError_ };
    for (const auto& session : sessions_) {
        const HRESULT hr = session->SetMute(allMuted ? FALSE : TRUE, nullptr);
        if (SUCCEEDED(hr)) ++result.changed;
        else RememberError(result.error, hr);
    }
    return result;
}
}
