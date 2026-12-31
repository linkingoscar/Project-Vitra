#include "clock.h"
#include "zen_metrics.h"
#include <shellscalingapi.h>
#include <windowsx.h>

namespace vitra::clock_sample {
namespace {
constexpr int minScale = 75, maxScale = 300;
constexpr auto className = L"VitraClockSample";

POINT middle(RECT r) { return {r.left + (r.right - r.left) / 2, r.top + (r.bottom - r.top) / 2}; }

RECT clampTo(RECT r, RECT work)
{
    const LONG width = std::min(r.right - r.left, work.right - work.left);
    const LONG height = std::min(r.bottom - r.top, work.bottom - work.top);
    const auto x = std::clamp(r.left, work.left, work.right - width);
    const auto y = std::clamp(r.top, work.top, work.bottom - height);
    return {x, y, x + width, y + height};
}

Area areaOf(HMONITOR monitor)
{
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return {};
    UINT dx{}, dy{};
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dx, &dy)) || !dx) dx = 96;
    return {monitor, info.rcWork, dx};
}

HMONITOR findMonitor(PCWSTR device)
{
    struct Search { PCWSTR name; HMONITOR found{}; } search{device};
    if (*device) EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
        auto& query = *reinterpret_cast<Search*>(data);
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info) || wcscmp(info.szDevice, query.name)) return TRUE;
        query.found = monitor;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found ? search.found : MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY);
}
} // namespace

RECT fit(POINT center, int percent, const Area& area)
{
    if (IsRectEmpty(&area.work)) return {};
    const int scale = std::clamp(percent, minScale, maxScale) * int(area.dpi ? area.dpi : 96);
    const LONG width = MulDiv(312, scale, 9600), height = MulDiv(192, scale, 9600);
    const LONG x = center.x - width / 2, y = center.y - height / 2;
    return clampTo({x, y, x + width, y + height}, area.work);
}

RECT Placement::move(RECT proposed, const Area& area)
{
    if (IsRectEmpty(&area.work)) return proposed;
    if (monitor != area.monitor) reset();
    monitor = area.monitor;
    struct Box { float x, y, width, height; };
    const auto box = [](RECT r) {
        return Box{float(r.left), float(r.top), float(r.right - r.left), float(r.bottom - r.top)};
    };
    const auto snapped = lume::widget::ResolveWidgetMove(box(proposed), {}, box(area.work), snap,
                                                        lume::widget::SnapSpacing(area.dpi));
    OffsetRect(&proposed, std::lround(snapped.x) - proposed.left, std::lround(snapped.y) - proposed.top);
    return clampTo(proposed, area.work);
}

Clock::Clock(const std::filesystem::path& directory)
{
    if (!directory.is_absolute() || GetDriveTypeW(directory.root_path().c_str()) != DRIVE_FIXED) return;
    const auto dir = directory / L"VitraClockSample";
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return;
    const auto attr = GetFileAttributesW(dir.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
        (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return;
    file = dir / L"position.v1";
    temporary = dir / (L"position-" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
}

bool Clock::load()
{
    if (file.empty()) return false;
    const auto input = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (input == INVALID_HANDLE_VALUE) return false;
    Pose data{};
    DWORD read{};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool valid = GetFileInformationByHandle(input, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        !info.nFileSizeHigh && info.nFileSizeLow == sizeof(data) &&
        ReadFile(input, &data, sizeof(data), &read, nullptr) && read == sizeof(data) &&
        data.device[CCHDEVICENAME - 1] == 0 && data.percent >= minScale && data.percent <= maxScale;
    CloseHandle(input);
    if (valid) pose = data;
    return valid;
}

bool Clock::save() const
{
    if (file.empty() || !pose.device[0]) return false;
    const auto output = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) return false;
    DWORD written{};
    const bool ok = WriteFile(output, &pose, sizeof(pose), &written, nullptr) && written == sizeof(pose) &&
                    FlushFileBuffers(output);
    CloseHandle(output);
    if (ok && MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temporary.c_str());
    return false;
}

void Clock::remember()
{
    RECT r{};
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (IsIconic(window) || !GetWindowRect(window, &r) ||
        !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info)) return;
    pose.center = zen::storeCenter(middle(r), info.rcWork, GetDpiForWindow(window));
    wcscpy_s(pose.device, info.szDevice);
}

void Clock::place(POINT center, int percent, const Area& area)
{
    const auto r = fit(center, percent, area);
    if (IsRectEmpty(&r)) return;
    if (SetWindowPos(window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOZORDER | SWP_NOACTIVATE)) pose.percent = std::clamp(percent, minScale, maxScale);
}

void Clock::refresh()
{
    if (timer) KillTimer(window, timer);
    timer = 0;
    if (!shown || IsIconic(window)) return;
    GetLocalTime(&time);
    wchar_t title[48]{};
    swprintf_s(title, L"琉境时钟 · %02u:%02u", unsigned(time.wHour), unsigned(time.wMinute));
    SetWindowTextW(window, title);
    InvalidateRect(window, nullptr, FALSE);
    if (const auto delay = zen::nextRefreshMs(time.wSecond, time.wMilliseconds, true, false, false))
        timer = SetTimer(window, 1, *delay, nullptr);
}

void Clock::paint(HDC dc) const
{
    RECT r{};
    GetClientRect(window, &r);
    HIGHCONTRASTW contrast{sizeof(contrast)};
    const bool high = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
                      (contrast.dwFlags & HCF_HIGHCONTRASTON);
    const auto saved = SaveDC(dc);
    SetDCBrushColor(dc, high ? GetSysColor(COLOR_WINDOW) : RGB(19, 32, 49));
    FillRect(dc, &r, HBRUSH(GetStockObject(DC_BRUSH)));
    SetBkMode(dc, TRANSPARENT);
    const auto line = [&](PCWSTR text, int top, int bottom, int size, int weight, COLORREF color) {
        const auto font = CreateFontW(-size, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        const auto prior = font ? SelectObject(dc, font) : nullptr;
        SetTextColor(dc, high ? GetSysColor(COLOR_WINDOWTEXT) : color);
        RECT row{0, top, r.right, bottom};
        DrawTextW(dc, text, -1, &row, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (prior) SelectObject(dc, prior);
        if (font) DeleteObject(font);
    };
    wchar_t digits[8]{}, date[64]{};
    swprintf_s(digits, L"%02u:%02u", unsigned(time.wHour), unsigned(time.wMinute));
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &time, L"ddd  ·  yyyy-MM-dd", date, ARRAYSIZE(date), nullptr);
    const auto unit = std::min(r.right / 2, r.bottom);
    line(digits, 0, r.bottom * 2 / 3, unit / 2, FW_SEMIBOLD, RGB(242, 248, 255));
    line(date, r.bottom * 3 / 5, r.bottom * 9 / 10, unit / 8, FW_NORMAL, RGB(140, 223, 215));
    RestoreDC(dc, saved);
}

LRESULT Clock::message(UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_SHOWWINDOW:
        shown = w != 0;
        refresh();
        break;
    case WM_SIZE:
    case WM_TIMECHANGE:
        refresh();
        break;
    case WM_TIMER:
        if (timer && w == timer) refresh();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        paint(BeginPaint(window, &ps));
        EndPaint(window, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        paint(HDC(w));
        return 0;
    case WM_ENTERSIZEMOVE:
        placement.reset();
        break;
    case WM_MOVING: {
        auto& next = *reinterpret_cast<RECT*>(l);
        next = placement.move(next, areaOf(MonitorFromRect(&next, MONITOR_DEFAULTTONEAREST)));
        return TRUE;
    }
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
    case WM_SETTINGCHANGE: {
        placement.reset();
        drag.reset();
        if (GetCapture() == window) ReleaseCapture();
        RECT r{};
        if (msg == WM_DPICHANGED) r = *reinterpret_cast<const RECT*>(l);
        else GetWindowRect(window, &r);
        if (!IsIconic(window)) {
            auto area = areaOf(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST));
            if (msg == WM_DPICHANGED) area.dpi = LOWORD(w);
            place(middle(r), pose.percent, area);
        }
        refresh();
        return 0;
    }
    case WM_WINDOWPOSCHANGED:
        remember();
        break;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            POINT cursor{};
            RECT client{};
            GetCursorPos(&cursor);
            ScreenToClient(window, &cursor);
            GetClientRect(window, &client);
            const auto corner = zen::hitCorner(client, cursor);
            const bool diagonal = corner == zen::Corner::TopLeft || corner == zen::Corner::BottomRight;
            SetCursor(LoadCursorW(nullptr, corner ? (diagonal ? IDC_SIZENWSE : IDC_SIZENESW) : IDC_SIZEALL));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        POINT cursor{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        RECT client{}, outer{};
        GetClientRect(window, &client);
        const auto corner = zen::hitCorner(client, cursor);
        ClientToScreen(window, &cursor);
        if (!corner) return SendMessageW(window, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(cursor.x, cursor.y));
        GetWindowRect(window, &outer);
        drag.emplace(outer, *corner, cursor, pose.percent);
        SetCapture(window);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (drag && GetCapture() == window) {
            POINT cursor{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ClientToScreen(window, &cursor);
            const auto next = drag->move(cursor);
            if (next.percent >= minScale && next.percent <= maxScale)
                place(next.center, next.percent, areaOf(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST)));
        }
        return 0;
    case WM_LBUTTONUP:
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
        drag.reset();
        if (GetCapture() == window) ReleaseCapture();
        break;
    case WM_KEYDOWN: {
        RECT r{};
        GetWindowRect(window, &r);
        const auto area = areaOf(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST));
        auto center = middle(r);
        const int step = MulDiv(8, area.dpi, 96);
        int percent = pose.percent;
        switch (w) {
        case VK_ESCAPE: return SendMessageW(window, WM_CLOSE, 0, 0);
        case VK_LEFT: center.x -= step; break;
        case VK_RIGHT: center.x += step; break;
        case VK_UP: center.y -= step; break;
        case VK_DOWN: center.y += step; break;
        case VK_ADD: case VK_OEM_PLUS: percent += 10; break;
        case VK_SUBTRACT: case VK_OEM_MINUS: percent -= 10; break;
        default: return DefWindowProcW(window, msg, w, l);
        }
        place(center, percent, area);
        return 0;
    }
    case WM_CLOSE:
        remember();
        committed = save();
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        shown = false;
        refresh();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, msg, w, l);
}

LRESULT CALLBACK Clock::dispatch(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    auto* self = reinterpret_cast<Clock*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<Clock*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, w, l);
    const auto result = self->message(msg, w, l);
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        self->window = nullptr;
    }
    return result;
}

HWND Clock::open()
{
    WNDCLASSW wc{};
    wc.lpfnWndProc = dispatch;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = className;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    const bool loaded = load();
    const auto area = areaOf(findMonitor(pose.device));
    if (IsRectEmpty(&area.work)) return nullptr;
    const auto center = loaded ? zen::restoreCenter(pose.center, area.work, area.dpi).value_or(middle(area.work))
                               : middle(area.work);
    const auto r = fit(center, pose.percent, area);
    return CreateWindowExW(0, className, L"琉境时钟", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                           r.left, r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, this);
}

Clock::~Clock()
{
    if (window) DestroyWindow(window);
}
} // namespace vitra::clock_sample
