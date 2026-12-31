// Adapted from Atrium Desktop 8fda9ca, native/core/shell/drop_target.cpp.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors
// MIT, see third-party/atrium-dock/LICENSE.
#include "drop.h"
#include "identity.h"
#include "log.h"
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace atrium::drop_target {
namespace {

struct WindowDropTarget : winrt::implements<WindowDropTarget, IDropTarget> {
    Callbacks cb;
    bool hasFiles = false;

    explicit WindowDropTarget(Callbacks callbacks) : cb(std::move(callbacks)) {}

    DWORD ResolveEffect(POINTL pt, DWORD offered, bool checkEnter) const
    {
        if (!hasFiles)
            return DROPEFFECT_NONE;
        const DWORD allowed = AllowedDropEffect(offered);
        if (allowed == DROPEFFECT_NONE)
            return DROPEFFECT_NONE;
        const POINT screenPt{pt.x, pt.y};
        if (checkEnter) {
            if (cb.onEnter && !cb.onEnter(screenPt))
                return DROPEFFECT_NONE;
        } else if (cb.onOver && !cb.onOver(screenPt)) {
            return DROPEFFECT_NONE;
        }
        return allowed;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD /*keyState*/, POINTL pt, DWORD* effect) noexcept override
    {
        if (!effect)
            return E_INVALIDARG;
        hasFiles = HasFileDropData(data);
        *effect = ResolveEffect(pt, *effect, true);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD /*keyState*/, POINTL pt, DWORD* effect) noexcept override
    {
        if (!effect)
            return E_INVALIDARG;
        *effect = ResolveEffect(pt, *effect, false);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() noexcept override
    {
        hasFiles = false;
        if (cb.onLeave)
            cb.onLeave();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD /*keyState*/, POINTL pt, DWORD* effect) noexcept override
    {
        if (!effect)
            return E_INVALIDARG;
        // Check the live destination before requesting cross-process data.
        // onDrop checks it again in case GetData pumped window messages.
        const DWORD allowed = ResolveEffect(pt, *effect, false);
        hasFiles = false;
        if (cb.onLeave)
            cb.onLeave();
        if (allowed == DROPEFFECT_NONE || !data) {
            *effect = DROPEFFECT_NONE;
            return S_OK;
        }
        *effect = DROPEFFECT_NONE;
        try {
            const auto paths = ExtractPathsFromDataObject(data);
            if (!paths.empty() && cb.onDrop && cb.onDrop(POINT{pt.x, pt.y}, paths)) *effect = allowed;
        } catch (...) {
            return E_FAIL;
        }
        return S_OK;
    }
};

} // namespace

DWORD AllowedDropEffect(DWORD offeredEffects)
{
    if ((offeredEffects & DROPEFFECT_LINK) != 0)
        return DROPEFFECT_LINK;
    if ((offeredEffects & DROPEFFECT_COPY) != 0)
        return DROPEFFECT_COPY;
    return DROPEFFECT_NONE;
}

bool HasFileDropData(IDataObject* data)
{
    FORMATETC files{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return data && data->QueryGetData(&files) == S_OK;
}

std::vector<std::wstring> ExtractPathsFromDataObject(IDataObject* data)
{
    // Explorer supplies a UTF-16, double-NUL-terminated DROPFILES block.
    // Accept one path only, and check bounds before looking at its contents.
    // Never resolve virtual shell objects, URLs or streams during a drop.
    FORMATETC files{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium{};
    if (!data || FAILED(data->GetData(&files, &medium))) return {};
    struct Release {
        STGMEDIUM& medium;
        ~Release() { ReleaseStgMedium(&medium); }
    } release{medium};
    if (medium.tymed != TYMED_HGLOBAL || !medium.hGlobal) return {};
    const auto size = GlobalSize(medium.hGlobal);
    if (size < sizeof(DROPFILES) + 6 || size > 65536) return {};
    const auto* base = static_cast<const BYTE*>(GlobalLock(medium.hGlobal));
    if (!base) return {};
    struct Unlock {
        HGLOBAL memory;
        ~Unlock() { GlobalUnlock(memory); }
    } unlock{medium.hGlobal};
    DROPFILES header{};
    std::memcpy(&header, base, sizeof(header));
    if (!header.fWide || header.pFiles < sizeof(header) || header.pFiles > size - 6 ||
        header.pFiles % alignof(wchar_t)) return {};
    const auto* path = reinterpret_cast<const wchar_t*>(base + header.pFiles);
    const auto capacity = (size - header.pFiles) / sizeof(wchar_t);
    const auto len = wcsnlen_s(path, std::min<size_t>(capacity, 1024));
    if (!len || len >= 1024 || len + 1 >= capacity || path[len + 1]) return {};
    return {std::wstring(path, len)};
}

winrt::com_ptr<IDropTarget> makeTarget(Callbacks callbacks)
{
    return winrt::make<WindowDropTarget>(std::move(callbacks));
}

DropTarget::DropTarget(HWND hwnd, Callbacks callbacks) : hwnd_(hwnd)
{
    if (!hwnd_ || !IsWindow(hwnd_))
        return;
    target_ = makeTarget(std::move(callbacks));
    const HRESULT hr = RegisterDragDrop(hwnd_, target_.get());
    if (SUCCEEDED(hr)) {
        registered_ = true;
    } else {
        Log(L"drop_target: RegisterDragDrop failed (0x%08lX)", static_cast<unsigned long>(hr));
        target_ = nullptr;
    }
}

DropTarget::~DropTarget()
{
    if (registered_ && hwnd_ && IsWindow(hwnd_))
        RevokeDragDrop(hwnd_);
    registered_ = false;
    target_ = nullptr;
}

} // namespace atrium::drop_target

namespace vitra::dock {

struct PinDrop::Inbox {
    HWND owner{};
    std::optional<std::wstring> path;

    bool accepts(POINT point) const
    {
        RECT bounds{};
        return owner && !path && IsWindowVisible(owner) && IsWindowEnabled(owner) &&
               !IsIconic(owner) && GetWindowRect(owner, &bounds) && PtInRect(&bounds, point);
    }
};

atrium::drop_target::Callbacks PinDrop::callbacks() const
{
    const std::weak_ptr<Inbox> weak = inbox;
    auto accepts = [weak](POINT point) {
        const auto state = weak.lock();
        return state && state->accepts(point);
    };
    return {accepts, accepts, {}, [weak](POINT point, const std::vector<std::wstring>& paths) {
        const auto state = weak.lock();
        if (!state || !state->accepts(point) || paths.size() != 1) return false;
        const auto& path = paths.front();
        const bool drive = path.size() > 7 && path[1] == L':' && path[2] == L'\\' &&
            ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z'));
        const auto suffix = std::wstring_view(path).substr(path.size() > 4 ? path.size() - 4 : 0);
        const bool allowed = drive && (identity::same(suffix, L".exe") || identity::same(suffix, L".lnk"));
        // An empty result requests a short explanation, never a file action.
        state->path = allowed ? path : std::wstring{};
        if (!PostMessageW(state->owner, ready, 0, 0)) {
            state->path.reset();
            return false;
        }
        return allowed;
    }};
}

bool PinDrop::start(HWND owner, HWND overlay)
{
    if (ole || !IsWindow(owner) || FAILED(OleInitialize(nullptr))) return false;
    ole = true;
    try {
        inbox = std::make_shared<Inbox>();
        inbox->owner = owner;
        target = std::make_unique<atrium::drop_target::DropTarget>(owner, callbacks());
        if (target->Registered()) {
            if (overlay && overlay != owner)
                art = std::make_unique<atrium::drop_target::DropTarget>(overlay, callbacks());
            return true;
        }
    } catch (...) {
        // File picker and running-window pins remain available without OLE.
    }
    stop();
    return false;
}

void PinDrop::cancel()
{
    if (inbox) inbox->path.reset();
}

std::optional<std::wstring> PinDrop::take()
{
    if (!inbox) return {};
    return std::exchange(inbox->path, std::nullopt);
}

void PinDrop::stop()
{
    inbox.reset();
    art.reset();
    target.reset();
    if (std::exchange(ole, false)) OleUninitialize();
}

PinDrop::~PinDrop() { stop(); }

} // namespace vitra::dock
