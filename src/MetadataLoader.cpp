#include "MetadataLoader.h"
#include "ProcessIdentity.h"
#include "Diagnostics.h"
#include <algorithm>
#include <format>
#include <memory>

namespace alttabc
{
MetadataLoader::MetadataLoader(HWND destination, HICON (*loadIcon)(HWND))
    : destination_(destination), loadIcon_(loadIcon) {}
MetadataLoader::~MetadataLoader() { Stop(); }

bool MetadataLoader::Start()
{
    try { worker_ = std::thread(&MetadataLoader::Run, this); return true; }
    catch (...) { return false; }
}

void MetadataLoader::Stop()
{
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        queue_.clear();
    }
    wake_.notify_one();
    if (worker_.joinable()) worker_.join();
}

void MetadataLoader::Request(const WindowToken& token)
{
    bool coalesced{};
    std::size_t pending{};
    {
        std::lock_guard lock(mutex_);
        if (stopping_) return;
        const auto existing = std::find_if(queue_.begin(), queue_.end(),
            [&](const WindowToken& queued) {
                return queued == token && FingerprintsCompatible(queued, token);
            });
        coalesced = existing != queue_.end();
        if (!coalesced) queue_.push_back(token);
        pending = queue_.size();
    }
    Diagnostics::Log(L"metadata-request", std::format(L"pending={} coalesced={}", pending, coalesced));
    wake_.notify_one();
}

void MetadataLoader::Invalidate(HWND hwnd)
{
    std::lock_guard lock(mutex_);
    std::erase_if(queue_, [=](const WindowToken& token) { return token.hwnd == hwnd; });
}

void MetadataLoader::Retain(const std::vector<WindowToken>& tokens)
{
    std::lock_guard lock(mutex_);
    std::erase_if(queue_, [&](const WindowToken& queued) {
        return std::none_of(tokens.begin(), tokens.end(), [&](const WindowToken& token) {
            return token == queued && FingerprintsCompatible(token, queued);
        });
    });
}

HICON MetadataLoader::LoadIcon(HWND hwnd)
{
    DWORD_PTR result{};
    HICON borrowed{};
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, 100, &result) && result)
        borrowed = reinterpret_cast<HICON>(result);
    if (!borrowed && SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 100, &result) && result)
        borrowed = reinterpret_cast<HICON>(result);
    if (!borrowed) borrowed = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
    return borrowed ? CopyIcon(borrowed) : nullptr;
}

void MetadataLoader::Run()
{
    for (;;) {
        WindowToken token;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
            if (stopping_) break;
            token = queue_.front();
            queue_.pop_front();
        }
        auto result = std::make_unique<MetadataResult>();
        result->token = token;
        result->creationTime = QueryProcessCreationTime(token.processId);
        result->icon.reset(loadIcon_(token.hwnd));
        if (PostMessageW(destination_, WM_APP_METADATA, 0, reinterpret_cast<LPARAM>(result.get())))
            result.release();
    }
}
}
