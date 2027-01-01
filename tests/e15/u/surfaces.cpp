#include "fixture.h"
#include "theme.h"

namespace {
// Drive the real owner-draw path into a private DIB. No screen DC, desktop
// pixels or capture permission. Check both background and foreground ink.
void verifyButton(HWND child, COLORREF background)
{
    DRAWITEMSTRUCT d{};
    d.CtlType = ODT_BUTTON;
    d.CtlID = GetDlgCtrlID(child);
    d.hwndItem = child;
    REQUIRE(GetClientRect(child, &d.rcItem));
    const int width = d.rcItem.right, height = d.rcItem.bottom;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
    void* pixels{};
    d.hDC = CreateCompatibleDC(nullptr);
    auto bmp = CreateDIBSection(d.hDC, &bi, DIB_RGB_COLORS, &pixels, nullptr, 0);
    REQUIRE(d.hDC && bmp && pixels);
    auto old = SelectObject(d.hDC, bmp);
    REQUIRE(SendMessageW(GetParent(child), WM_DRAWITEM, d.CtlID, LPARAM(&d)));
    GdiFlush();
    unsigned face{}, ink{};
    for (int y = height / 4; y < height * 3 / 4; ++y) {
        for (int x = 8; x < width - 8; ++x) {
            const auto& p = static_cast<RGBQUAD*>(pixels)[y * width + x];
            if (RGB(p.rgbRed, p.rgbGreen, p.rgbBlue) == background) ++face;
            else ++ink;
        }
    }
    REQUIRE(face > 40 && ink > 10);
    SelectObject(d.hDC, old);
    DeleteObject(bmp);
    DeleteDC(d.hDC);
}

void verify(HWND hwnd, RECT work)
{
    RECT outer{}, clipped{};
    REQUIRE(GetWindowRect(hwnd, &outer));
    REQUIRE(IntersectRect(&clipped, &outer, &work) && EqualRect(&outer, &clipped));
    std::vector<RECT> boxes;
    for (auto child = GetWindow(hwnd, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        RECT box{};
        REQUIRE(GetWindowRect(child, &box) && !caption(child).empty());
        REQUIRE(IntersectRect(&clipped, &box, &outer) && EqualRect(&clipped, &box));
        for (const auto& old : boxes) REQUIRE(!IntersectRect(&clipped, &old, &box));
        boxes.push_back(box);
    }
    REQUIRE(boxes.size() >= 3);
    REQUIRE(RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW));
}
} // namespace

int main()
{
    HWND bar{}, panel{};
    {
        Fixture f;
        bar = f.bar;
        panel = f.panel;
        auto& s = f.state;
        s.app = std::wstring(140, L'界');
        s.network = L"网络受限";
        s.power = L"正在充电";
        s.sound = L"静音";
        for (unsigned dpi : {96u, 120u, 144u, 192u}) {
            s.dpi = dpi;
            for (int width : {180, 420, 1120}) {
                s.work = {-2600, -1740, -2600 + MulDiv(width, dpi, 96), -100};
                f.ui.update(s);
                verify(bar, s.work);
                auto region = CreateRectRgn(0, 0, 0, 0);
                REQUIRE(region && GetWindowRgn(bar, region) == COMPLEXREGION);
                RECT menu{};
                REQUIRE(GetWindowRect(find(bar, Item::Menu), &menu));
                MapWindowPoints(nullptr, bar, reinterpret_cast<POINT*>(&menu), 2);
                REQUIRE(PtInRegion(region, menu.right / 2, menu.bottom / 2));
                REQUIRE(!PtInRegion(region, menu.right + 1, menu.bottom / 2));
                DeleteObject(region);
                REQUIRE(find(bar, Item::Calendar, L"09:41") && find(bar, Item::Center));
                verifyButton(f.ui.timeButton(), vitra::theme::colors().card);
                click(bar, Item::Menu);
                verify(panel, s.work);
                REQUIRE(find(panel, Item::Tray) && find(panel, Item::Exit));
                f.ui.dismiss();
            }
        }
        s.work = {0, 0, 960, 680};
        s.dpi = 96;
        s.fresh = false;
        s.system = {};
        f.ui.update(s);
        REQUIRE(!IsWindowVisible(bar));
        REQUIRE(f.ui.openCenter());
        click(panel, Item::ToggleBar);
        REQUIRE(f.last(Action::AddTopBar).target == 0);
        s.committed = {{1, 1, Surface::TopBar, 0, 0, 920, 40}};
        for (int i = 2; i <= 64; ++i)
            s.committed.push_back({Id(i), 1, Surface::Clock, 0, 0, 96, 48});
        vitra::theme::current = vitra::theme::resolve(1, true);
        vitra::theme::current.contrast = true;
        vitra::theme::current.selection = GetSysColor(COLOR_HIGHLIGHT);
        f.ui.update(s);
        click(panel, Item::Widgets);
        REQUIRE(!IsWindowEnabled(find(panel, Item::Clock)));
        press(GetFocus(), VK_NEXT);
        verify(panel, s.work);
        press(GetFocus(), VK_PRIOR);
        REQUIRE(find(panel, Item::Clock));
        verify(bar, s.work);
        REQUIRE(f.ui.focusBar());
        verifyButton(GetFocus(), vitra::theme::colors().selection);
        click(bar, Item::Center);
        ++s.here.context.topology;
        f.ui.update(s);
        REQUIRE(!IsWindowVisible(panel));
        for (int i = 0; i < 100; ++i) {
            s.suspended = true;
            f.ui.update(s);
            REQUIRE(!IsWindowVisible(bar) && !f.ui.focusBar());
            s.suspended = false;
            f.ui.update(s);
            REQUIRE(IsWindowVisible(bar) && f.ui.openCenter());
        }
    }
    REQUIRE(!IsWindow(bar) && !IsWindow(panel));
}
