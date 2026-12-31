// Loose pack indexing and identity precedence adapted from Atrium Desktop
// 8fda9ca native/core/shell/icon_pack.cpp. MIT, see third-party/atrium-dock/LICENSE.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors.
// Seelen UI 63c14f8 libs/core/src/resource/icon_pack/mod.ts informs the
// local-override / system-icon fallback. No external assets or remote entries.
#include "icon_pack.h"
#include "app_index.h"
#include "identity.h"
#include "visuals.h"

#include <shlwapi.h>
#include <wrl/client.h>
#include <cmath>
#include <cwctype>

namespace vitra::dock {
namespace {
using Style = IconSource::Style;
using namespace visuals;

std::wstring fold(std::wstring value)
{
    std::erase_if(value, [](wchar_t c) { return std::iswspace(c) != 0; });
    if (!value.empty()) CharLowerBuffW(value.data(), DWORD(value.size()));
    return value;
}

bool pngName(const std::wstring& name)
{
    return name.size() > 4 && name.find_first_of(L":\\/") == std::wstring::npos &&
           identity::same(std::wstring_view(name).substr(name.size() - 4), L".png");
}

bool drawPng(Graphics& g, const std::wstring& path, int pixels)
{
    const std::filesystem::path file(path);
    auto folder = file.parent_path().native();
    if (!pngName(file.filename().native()) || !localProgramFolder(folder) || file.parent_path() != folder)
        return false;
    // Validate the actual opened leaf and read once. The decoder never
    // follows a linked path, interprets another image type, or sees a URL.
    const auto handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool valid = GetFileInformationByHandle(handle, &info) && !info.nFileSizeHigh &&
        info.nFileSizeLow >= 33 && info.nFileSizeLow <= 2 * 1024 * 1024 &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT |
                                   FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_SYSTEM));
    std::vector<BYTE> data(valid ? info.nFileSizeLow : 0);
    DWORD bytes{};
    const bool read = valid && ReadFile(handle, data.data(), DWORD(data.size()), &bytes, nullptr) && bytes == data.size();
    CloseHandle(handle);
    constexpr BYTE signature[]{137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    if (!read || !std::equal(std::begin(signature), std::end(signature), data.begin())) return false;
    for (int n : {16, 20}) {
        const int dimension = data[n + 2] * 256 + data[n + 3];
        if (data[n] || data[n + 1] || !dimension || dimension > 1024) return false;
    }
    Microsoft::WRL::ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(data.data(), bytes));
    if (!stream) return false;
    Bitmap image(stream.Get());
    if (image.GetLastStatus() != Ok || !image.GetWidth() || !image.GetHeight()) return false;
    const float scale = float(pixels) / std::max(image.GetWidth(), image.GetHeight());
    const float width = image.GetWidth() * scale, height = image.GetHeight() * scale;
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    return g.DrawImage(&image, RectF((pixels - width) / 2, (pixels - height) / 2, width, height)) == Ok;
}

void drawTime(Graphics& g, Style style, int pixels)
{
    SYSTEMTIME time{};
    GetLocalTime(&time);
    g.ScaleTransform(pixels / 48.f, pixels / 48.f);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    if (style == Style::Calendar) {
        box(g, {2, 2, 44, 44}, 10, ink(0xffffff), ink(0xf1f4fb));
        box(g, {2, 2, 44, 12}, 5, ink(0xff7766), ink(0xe33842));
        const auto text = std::to_wstring(time.wDay);
        const SolidBrush blue(ink(0x192849));
        const Font font(FontFamily::GenericSansSerif(), 24.f, FontStyleBold, UnitPixel);
        StringFormat format;
        format.SetAlignment(StringAlignmentCenter);
        format.SetLineAlignment(StringAlignmentCenter);
        format.SetFormatFlags(StringFormatFlagsNoWrap);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.DrawString(text.c_str(), -1, &font, RectF(1, 13, 46, 31), &format, &blue);
    } else {
        disc(g, 24, 24, 23, ink(0x2861b4));
        disc(g, 24, 24, 21, ink(0xf7fbff));
        const auto hand = [&](float turns, float from, float to, float width, Color color) {
            const float angle = turns * 6.2831853f;
            const float x = std::sin(angle), y = -std::cos(angle);
            line(g, 24 + from * x, 24 + from * y, 24 + to * x, 24 + to * y, width, color);
        };
        for (int i = 0; i < 12; ++i) hand(i / 12.f, 17, 19, 1.6f, ink(0x455c84));
        hand((time.wHour % 12 + time.wMinute / 60.f) / 12.f, 0, 11, 3.5f, ink(0x153660));
        hand(time.wMinute / 60.f, 0, 15, 2.5f, ink(0x153660));
        disc(g, 24, 24, 2.5f, ink(0xff6033));
    }
}
}

bool IconPack::load(std::wstring folder)
{
    std::map<std::wstring, std::wstring> next;
    if (!folder.empty()) {
        if (!localProgramFolder(folder)) return false;
        auto found = folderEntries(folder);
        if (!found) return false;
        for (const auto& file : found->files) {
            if (!pngName(file.label)) continue;
            const auto key = fold(file.label.substr(0, file.label.size() - 4));
            if (!key.empty()) next.try_emplace(key, file.source);
        }
        if (next.empty()) return false;
    }
    ++revision;
    root = std::move(folder);
    byToken = std::move(next);
    return true;
}

void IconPack::decorate(IconSource& source, const std::wstring& label, const Launch* pin) const
{
    static constexpr const wchar_t* names[]{L"", L"explorer", L"msedge", L"notepad", L"calc", L"mspaint",
                                           L"settings", L"wt", L"taskmgr"};
    const auto& path = pin ? pin->source : source.file;
    if (byToken.empty() && path.empty()) return;
    const std::wstring_view prefix = L"shell:AppsFolder\\";
    const auto model = path.starts_with(prefix) ? path.substr(prefix.size()) : pin ? pin->model : L"";
    if (!byToken.empty()) {
        const auto match = [&](const std::wstring& text) {
            if (text.empty()) return false;
            const auto it = byToken.find(fold(text));
            if (it == byToken.end()) return false;
            source.picture = it->second;
            source.style = Style::Pack;
            source.revision = revision;
            return true;
        };
        const auto byFile = [&](const std::wstring& file) {
            const std::filesystem::path p(file);
            return match(p.filename().native()) || match(p.stem().native());
        };
        if (match(model) || match(model.substr(0, model.find(L'!'))) ||
            (source.app < ARRAYSIZE(names) && match(names[source.app])) ||
            byFile(path) || match(label) || (pin && byFile(pin->target))) return;
    }
    const auto name = std::filesystem::path(pin && !pin->target.empty() ? pin->target : path).filename().native();
    if (identity::same(name, L"Clock.exe") ||
        identity::same(model, L"Microsoft.WindowsAlarms_8wekyb3d8bbwe!App")) source.style = Style::Clock;
    else if (identity::same(name, L"Calendar.exe") ||
             identity::same(model, L"microsoft.windowscommunicationsapps_8wekyb3d8bbwe!microsoft.windowslive.calendar"))
        source.style = Style::Calendar;
    else return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    source.revision = source.style == Style::Clock ? now.wHour * 60u + now.wMinute : now.wDay;
}

atrium::IconImage loadDecoratedIcon(const IconSource& source, int pixels)
{
    using namespace visuals;
    if (source.style == Style::Application) return loadIconPixels(source, pixels);
    if (pixels <= 0 || pixels > 256) return {};
    std::vector<BYTE> data(size_t(pixels) * pixels * 4);
    bool valid = false;
    {
        Bitmap canvas(pixels, pixels, pixels * 4, PixelFormat32bppPARGB, data.data());
        Graphics g(&canvas);
        g.SetPageUnit(UnitPixel);
        if (source.style == Style::Pack) valid = drawPng(g, source.picture, pixels);
        else { drawTime(g, source.style, pixels); valid = true; }
    }
    return valid ? atrium::IconImage::FromBgra(pixels, pixels, std::move(data)) : loadIconPixels(source, pixels);
}

} // namespace vitra::dock
