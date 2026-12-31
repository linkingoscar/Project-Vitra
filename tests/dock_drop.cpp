// OLE registration on controlled windows. No pointer injection, file actions,
// shell prompts or clipboard changes are needed for the drag sequence.
#include "drop.h"
#include <shlobj.h>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
using vitra::dock::PinDrop;

void require(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}

struct Files : winrt::implements<Files, IDataObject> {
    std::vector<std::wstring> names;
    bool badOffset{};
    unsigned reads{};
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* f) noexcept override
    {
        return f && f->cfFormat == CF_HDROP && (f->tymed & TYMED_HGLOBAL) ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* f, STGMEDIUM* result) noexcept override
    {
        ++reads;
        if (!result || FAILED(QueryGetData(f))) return DV_E_FORMATETC;
        size_t units = 1;
        for (const auto& s : names) units += s.size() + 1;
        const auto memory = GlobalAlloc(GHND, sizeof(DROPFILES) + units * sizeof(wchar_t));
        if (!memory) return E_OUTOFMEMORY;
        auto* header = static_cast<DROPFILES*>(GlobalLock(memory));
        if (!header) { GlobalFree(memory); return E_OUTOFMEMORY; }
        header->fWide = TRUE;
        header->pFiles = badOffset ? 0xffffffff : sizeof(DROPFILES);
        auto* dest = reinterpret_cast<wchar_t*>(header + 1);
        for (const auto& s : names) {
            std::memcpy(dest, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
            dest += s.size() + 1;
        }
        GlobalUnlock(memory);
        result->tymed = TYMED_HGLOBAL;
        result->hGlobal = memory;
        result->pUnkForRelease = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) noexcept override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC*) noexcept override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) noexcept override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD, IEnumFORMATETC**) noexcept override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) noexcept override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) noexcept override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) noexcept override { return OLE_E_ADVISENOTSUPPORTED; }
};

void exercise()
{
    struct Window {
        HWND handle = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"",
            WS_POPUP | WS_VISIBLE, 20, 20, 320, 70, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ~Window() { if (handle) DestroyWindow(handle); }
    } owner, overlay;
    PinDrop receiver;
    require(owner.handle && overlay.handle && receiver.start(owner.handle, overlay.handle), "OLE registration");
    auto target = atrium::drop_target::makeTarget(receiver.callbacks());
    for (const auto window : {owner.handle, overlay.handle})
        require(RegisterDragDrop(window, target.get()) == DRAGDROP_E_ALREADYREGISTERED, "missing drop target");
    auto data = winrt::make_self<Files>();
    auto* source = static_cast<IDataObject*>(data.get());
    const POINTL here{50, 50};
    const auto drop = [&](DWORD offered) {
        DWORD action = offered;
        require(SUCCEEDED(target->DragEnter(source, MK_LBUTTON, here, &action)), "enter");
        require(!(action & DROPEFFECT_MOVE), "source move allowed");
        action = offered;
        require(SUCCEEDED(target->Drop(source, 0, here, &action)), "drop");
        return action;
    };
    const auto take = [&] {
        MSG msg{};
        require(PeekMessageW(&msg, owner.handle, PinDrop::ready, PinDrop::ready, PM_REMOVE) &&
                !msg.wParam && !msg.lParam, "missing or unsafe posted message");
        return receiver.take().value_or(L"");
    };
    data->names = {L"C:\\示例 1.LNK"};
    require(drop(DROPEFFECT_MOVE) == DROPEFFECT_NONE && !receiver.take(), "move-only drag accepted");
    require(drop(DROPEFFECT_COPY | DROPEFFECT_LINK | DROPEFFECT_MOVE) == DROPEFFECT_LINK, "link preferred");
    require(!drop(DROPEFFECT_COPY) && take() == data->names.front() && !receiver.take(), "pending path overwritten");
    require(data->reads == 1, "move-only or pending drop requested source data");
    data->names = {L"C:\\Test.exe"};
    require(drop(DROPEFFECT_COPY) == DROPEFFECT_COPY && take() == data->names.front(), "executable");
    DWORD over = DROPEFFECT_COPY;
    target->DragEnter(source, MK_LBUTTON, here, &over);
    target->DragOver(MK_LBUTTON, {490, 80}, &over);
    require(!over && SUCCEEDED(target->DragLeave()) && !receiver.take(), "outside or cancelled drag");
    over = DROPEFFECT_COPY;
    target->DragEnter(source, MK_LBUTTON, here, &over);
    require(SUCCEEDED(target->Drop(source, 0, {490, 80}, &over)) && !over && data->reads == 2,
            "outside drop requested source data");
    data->badOffset = true;
    require(!drop(DROPEFFECT_LINK) && !receiver.take(), "malformed structure accepted");
    data->badOffset = false;
    data->names.push_back(L"C:\\Other.exe");
    require(!drop(DROPEFFECT_LINK) && !receiver.take(), "multi-file drop partially accepted");
    data->names = {std::wstring(1024, L'a')};
    require(!drop(DROPEFFECT_LINK) && !receiver.take(), "overlong path");
    for (const auto* file : {L"\\\\server\\share\\X.exe", L"C:\\link.url", L"C:\\setup.cmd", L"relative.exe"}) {
        data->names = {file};
        require(!drop(DROPEFFECT_COPY) && take().empty(), "unsupported file type");
    }
    data->names = {L"C:\\Test.exe"};
    require(drop(DROPEFFECT_COPY) != 0, "pending test");
    receiver.cancel();
    require(take().empty(), "hidden Dock retained a queued pin");
    receiver.stop();
    const auto reads = data->reads;
    require(!drop(DROPEFFECT_COPY) && !receiver.take(), "revoked callback still accepted a drop");
    require(data->reads == reads, "revoked target requested source data");
    for (const auto window : {owner.handle, overlay.handle}) {
        require(RegisterDragDrop(window, target.get()) == S_OK, "drop registration leaked");
        require(RevokeDragDrop(window) == S_OK, "probe registration not released");
    }
    require(receiver.start(owner.handle, overlay.handle), "OLE registration not released");
    receiver.stop();
}
} // namespace

int main()
{
    if (FAILED(OleInitialize(nullptr))) return 1;
    int code = 0;
    try {
        exercise();
        std::puts("Dock drop: OLE registration, copy/link, single local path, cancellation and cleanup passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Dock drop: %s\n", error.what());
        code = 1;
    }
    OleUninitialize();
    return code;
}
