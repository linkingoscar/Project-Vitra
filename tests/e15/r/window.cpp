#include "fixture.h"

namespace {
using namespace vitra::e15;
using namespace vitra::e15::r;
using namespace vitra::e15::r::test;
using W = EditorWindow;

void painted(HWND hwnd, RECT tile)
{
    RECT r{};
    GetClientRect(hwnd, &r);
    const auto dc = CreateCompatibleDC(nullptr);
    const auto image = CreateBitmap(r.right, r.bottom, 1, 32, nullptr);
    check(dc && image && !IsRectEmpty(&tile), "canvas target");
    const auto prior = SelectObject(dc, image);
    SendMessageW(hwnd, WM_PRINTCLIENT, WPARAM(dc), PRF_CLIENT);
    const auto color = GetPixel(dc, tile.left + 2, tile.top + (tile.bottom - tile.top) / 2);
    SelectObject(dc, prior);
    DeleteObject(image);
    DeleteDC(dc);
    check(color == GetSysColor(COLOR_HIGHLIGHT), "selection pixels vs hit rectangle");
}

void controls()
{
    Writer writer;
    Editor e(std::ref(writer));
    check(e.load(initial, topology(), {}) == Result::Accepted, "start");
    uint64_t id{};
    int preview = -1, stops{};
    W view(e, {[&] { return ++id; },
               [&](Context, std::optional<Items> items) { preview = items ? int(items->size()) : -1; },
               [&] { ++stops; }});
    const auto owner = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP,
                                        0, 0, 20, 20, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    check(owner != nullptr, "owner");
    ShowWindow(owner, SW_SHOW);
    SetFocus(owner);
    const auto hwnd = view.create(owner);
    check(hwnd && !IsWindowVisible(hwnd), "exclusion before show");
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    const auto click = [&](int idc) {
        const auto button = GetDlgItem(hwnd, idc);
        check(button && IsWindowVisible(button) && IsWindowEnabled(button) &&
              GetWindowTextLengthW(button) > 0, "missing named action");
        SendMessageW(button, BM_CLICK, 0, 0);
    };
    click(W::Clock);
    check(preview == 1 && e.find(1) && !writer.calls, "create");
    click(W::Remove);
    check(preview == -1 && !e.dirty(), "empty draft matches empty baseline");
    click(W::Clock);
    click(W::Apply);
    click(W::Remove);
    check(preview == 0 && e.dirty(), "preview removal of last item");
    click(W::Apply);
    click(W::Undo);
    check(preview == -1 && e.find(2) && writer.revision == 3, "undo remove");
    const auto tile = view.tile(2);
    painted(hwnd, tile);
    const auto x = (tile.left + tile.right) / 2, y = (tile.top + tile.bottom) / 2;
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
    SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x + 40, y + 20));
    check(e.dragging() && e.dirty() && GetCapture() == hwnd, "pointer preview");
    ReleaseCapture();
    check(!e.dragging() && !e.dirty(), "capture cancellation");
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(tile.right - 1, tile.bottom - 1));
    SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(tile.right + 20, tile.bottom + 12));
    check(e.find(2)->width > 312 && GetCapture() != hwnd, "resize grip");
    click(W::Reset);
    click(W::Copy);
    click(W::Calendar);
    check(e.draft().size() == 3 && e.find(3)->kind == Surface::Clock &&
          e.find(4)->kind == Surface::Calendar, "multi-instance");
    click(W::Visibility);
    check(!e.find(4)->visible, "hide");
    click(W::Visibility);
    click(W::Transfer);
    click(W::Material);
    click(W::Lock);
    check(!IsWindowEnabled(GetDlgItem(hwnd, W::Remove)) && e.find(4)->screen == 22 &&
          e.find(4)->style == Style::Solid && e.find(4)->locked, "selected instance");
    click(W::Lock);
    const auto list = GetDlgItem(hwnd, W::List);
    SetFocus(list);
    MSG move{list, WM_KEYDOWN, VK_RIGHT};
    const float before = e.find(4)->x;
    check(view.translate(move) && e.find(4)->x > before, "keyboard from native list");
    MSG plus{list, WM_KEYDOWN, VK_ADD};
    check(view.translate(plus) && e.find(4)->width > 320, "keyboard scale");
    click(W::Apply);
    check(writer.saved.size() == 3 && writer.revision == 4 && !e.dirty(), "apply");
    click(W::Remove);
    MSG escape{list, WM_KEYDOWN, VK_ESCAPE};
    check(view.translate(escape) && !IsWindow(hwnd) && !e.dirty() && e.find(4) &&
          GetFocus() == owner && preview == -1 && writer.calls == 4 && writer.valid, "Esc and focus");
    const auto again = view.create(owner);
    check(again != nullptr, "reopen");
    SendMessageW(again, WM_KEYDOWN, VK_LEFT, 0);
    SendMessageW(again, WM_KEYDOWN, VK_F4, 0);
    check(stops == 1 && !e.active() && !IsWindow(again) && !e.dirty() && preview == -1, "F4");
    DestroyWindow(owner);
}
} // namespace

int main()
{
    controls();
    std::puts("R1 owned Win32 controls: painted selection, mouse, keyboard, apply, undo, Esc, F4");
}
