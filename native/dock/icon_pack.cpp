// Loose pack indexing and identity precedence adapted from Atrium Desktop
// 8fda9ca native/core/shell/icon_pack.cpp. MIT, see third-party/atrium-dock/LICENSE.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors.
// Seelen UI 63c14f8 libs/core/src/resource/icon_pack/mod.ts informs the
// local-override / system-icon fallback. No external assets or remote entries.
#include "icon_pack.h"
#include "app_index.h"
#include "identity.h"
#include "secure_profile.h"
#include "visuals.h"

#include <shlwapi.h>
#include <wrl/client.h>
#include <atomic>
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

constexpr std::wstring_view iconHeader = L"VitraIcons1";
constexpr size_t maxOverrides = 1024;

// Validate the serialized syntax here. Offline or missing PNGs fall back
// through the normal worker, which also checks the opened file and its size.
bool pngPath(const std::wstring& path)
{
    return path.size() >= 8 && path.size() < 1024 && path[1] == L':' && path[2] == L'\\' &&
           ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
           path.find_first_of(L":/*?\"<>|\r\n", 2) == std::wstring::npos &&
           identity::imagePath(path) == path && pngName(std::filesystem::path(path).filename().native());
}

bool iconKey(const std::wstring& key)
{
    if (key.empty() || key.size() > 1023 || key.find(L'\0') != std::wstring::npos) return false;
    if (key.starts_with(L"builtin:"))
        return key.size() == 9 && key.back() >= L'1' && key.back() <= L'8';
    constexpr std::wstring_view prefix = L"shell:AppsFolder\\";
    if (key.starts_with(prefix)) {
        const auto bang = key.find(L'!', prefix.size());
        return bang != std::wstring::npos && key.find(L'_', prefix.size()) < bang && bang + 1 < key.size() &&
               key.find_first_of(L":/\\", prefix.size()) == std::wstring::npos;
    }
    if (key.size() < 8 || key[1] != L':' || key[2] != L'\\' ||
        !((key[0] >= L'A' && key[0] <= L'Z') || (key[0] >= L'a' && key[0] <= L'z')) ||
        key.find_first_of(L":/*?\"<>|\r\n", 2) != std::wstring::npos || identity::imagePath(key) != key) return false;
    const auto extension = std::filesystem::path(key).extension().native();
    return identity::same(extension, L".exe") || identity::same(extension, L".lnk");
}

std::vector<BYTE> readPng(const std::wstring& path)
{
    if (path.size() > 1023 || path.find(L'\0') != std::wstring::npos) return {};
    const std::filesystem::path file(path);
    auto folder = file.parent_path().native();
    if (!pngName(file.filename().native()) || !localProgramFolder(folder) || file.parent_path() != folder)
        return {};
    // Validate the actual opened leaf and read once. The decoder never
    // follows a linked path, interprets another image type, or sees a URL.
    const auto handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return {};
    struct Close {
        HANDLE value;
        ~Close() { CloseHandle(value); }
    } close{handle};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool valid = GetFileInformationByHandle(handle, &info) && !info.nFileSizeHigh &&
        info.nFileSizeLow >= 33 && info.nFileSizeLow <= 2 * 1024 * 1024 &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT |
                                   FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_SYSTEM |
                                   FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS));
    std::vector<BYTE> data(valid ? info.nFileSizeLow : 0);
    DWORD bytes{};
    const bool read = valid && ReadFile(handle, data.data(), DWORD(data.size()), &bytes, nullptr) && bytes == data.size();
    constexpr BYTE signature[]{137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    if (!read || !std::equal(std::begin(signature), std::end(signature), data.begin())) return {};
    for (int n : {16, 20}) {
        const int dimension = data[n + 2] * 256 + data[n + 3];
        if (data[n] || data[n + 1] || !dimension || dimension > 1024) return {};
    }
    return data;
}

atrium::IconImage decodePng(const std::vector<BYTE>& data, int pixels)
{
    if (data.empty() || pixels <= 0 || pixels > 256) return {};
    Microsoft::WRL::ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(data.data(), UINT(data.size())));
    if (!stream) return {};
    Bitmap image(stream.Get());
    if (image.GetLastStatus() != Ok || !image.GetWidth() || !image.GetHeight() ||
        image.GetWidth() > 1024 || image.GetHeight() > 1024) return {};
    const float scale = float(pixels) / std::max(image.GetWidth(), image.GetHeight());
    const float width = image.GetWidth() * scale, height = image.GetHeight() * scale;
    std::vector<BYTE> bgra(size_t(pixels) * pixels * 4);
    {
        Bitmap canvas(pixels, pixels, pixels * 4, PixelFormat32bppPARGB, bgra.data());
        Graphics g(&canvas);
        g.SetPageUnit(UnitPixel);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        if (g.DrawImage(&image, RectF((pixels - width) / 2, (pixels - height) / 2, width, height)) != Ok) return {};
    }
    return atrium::IconImage::FromBgra(pixels, pixels, std::move(bgra));
}

// A queued decode may finish on another day. Draw the instant in the cache
// key, even when the worker crosses midnight or the local clock rolls back.
void drawTime(Graphics& g, Style style, uint64_t revision, int pixels)
{
    g.ScaleTransform(pixels / 48.f, pixels / 48.f);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    if (style == Style::Calendar) {
        box(g, {2, 2, 44, 44}, 10, ink(0xffffff), ink(0xf1f4fb));
        box(g, {2, 2, 44, 12}, 5, ink(0xff7766), ink(0xe33842));
        const auto text = std::to_wstring(revision % 100);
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
        const auto minute = unsigned(revision % 1440);
        hand((minute % 720) / 720.f, 0, 11, 3.5f, ink(0x153660));
        hand((minute % 60) / 60.f, 0, 15, 2.5f, ink(0x153660));
        disc(g, 24, 24, 2.5f, ink(0xff6033));
    }
}
}

std::optional<IconPack::Preview> IconPack::preview(const std::wstring& source, const std::wstring& png,
                                                  int pixels) const
{
    if (!iconKey(source) || pixels <= 0 || pixels > 256) return {};
    Preview draft;
    draft.bytes = readPng(png);
    draft.rendered = decodePng(draft.bytes, pixels);
    if (draft.rendered.Empty()) return {};
    draft.key = source;
    draft.file = png;
    draft.version = revision;
    return draft;
}

bool IconPack::apply(const std::wstring& source, const Preview& draft)
{
    if (draft.version != revision || draft.key != source || draft.bytes.empty() ||
        readPng(draft.file) != draft.bytes) return false;
    const auto old = bySource.find(source);
    last = Edit{source, old == bySource.end() ? std::wstring{} : old->second};
    bySource.insert_or_assign(source, draft.file);
    invalidate();
    return true;
}

bool IconPack::restore(const std::wstring& source)
{
    const auto old = bySource.find(source);
    if (old == bySource.end()) return false;
    last = Edit{source, old->second};
    bySource.erase(old);
    invalidate();
    return true;
}

bool IconPack::undo()
{
    if (!last) return false;
    if (last->previous.empty()) bySource.erase(last->source);
    else bySource.insert_or_assign(last->source, last->previous);
    last.reset();
    invalidate();
    return true;
}

void IconPack::forget(const std::wstring& source)
{
    if (last && last->source == source) last.reset();
    bySource.erase(source);
    invalidate(); // Reject a pending preview even if there was no prior override.
}

void IconPack::invalidate()
{
    // Two drafts copied from one pack must not reuse a cache key.
    static std::atomic<uint64_t> next{};
    previousRevision = revision;
    revision = ++next;
}

bool IconPack::readOverrides(const std::filesystem::path& directory)
{
    if (directory.empty()) return false;
    preferences::Buffer clear;
    std::vector<uint8_t> encrypted;
    if (!preferences::openSealed(directory / L"icons.v1", clear, encrypted)) return false;
    std::map<std::wstring, std::wstring> loaded;
    if (!encrypted.empty()) {
        std::wstring_view text(reinterpret_cast<const wchar_t*>(clear.data.pbData), clear.data.cbData / sizeof(wchar_t));
        if (!text.starts_with(iconHeader)) return false;
        text.remove_prefix(iconHeader.size());
        while (!text.empty()) {
            if (text.front() != 0 || loaded.size() >= maxOverrides) return false;
            text.remove_prefix(1);
            const auto end = text.find(L'\0');
            if (end == text.npos) return false;
            std::wstring key(text.substr(0, end));
            text.remove_prefix(end + 1);
            const auto limit = text.find(L'\0');
            std::wstring path(text.substr(0, limit));
            if (!iconKey(key) || !pngPath(path) || !loaded.emplace(std::move(key), std::move(path)).second)
                return false;
            text.remove_prefix(limit == text.npos ? text.size() : limit);
        }
    }
    bySource.swap(loaded);
    stored.swap(encrypted);
    opened = true;
    last.reset();
    invalidate();
    return true;
}

bool IconPack::commitOverrides(IconPack&& next)
{
    if (!opened || !next.opened || next.previousRevision != revision || stored != next.stored ||
        next.bySource.size() > maxOverrides || root != next.root || byToken != next.byToken) return false;
    std::wstring plain(iconHeader);
    for (const auto& [key, path] : next.bySource) {
        if (!iconKey(key) || !pngPath(path)) return false;
        plain.push_back(0);
        plain += key;
        plain.push_back(0);
        plain += path;
        if (plain.size() > preferences::maxBytes / sizeof(wchar_t)) return false;
    }
    if (!preferences::sealAndReplace(VG_ICONS, plain, next.stored)) return false;
    *this = std::move(next);
    return true;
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
    invalidate();
    root = std::move(folder);
    byToken = std::move(next);
    return true;
}

void IconPack::decorate(IconSource& source, const std::wstring& label, const Launch* pin,
                        const SYSTEMTIME* localTime) const
{
    static constexpr const wchar_t* names[]{L"", L"explorer", L"msedge", L"notepad", L"calc", L"mspaint",
                                           L"settings", L"wt", L"taskmgr"};
    const auto& path = pin ? pin->source : source.file;
    source.style = Style::Application;
    source.picture.clear();
    source.revision = 0;
    if (!bySource.empty()) {
        const auto item = source.app >= 1 && source.app <= 8 && !pin ?
            bySource.find(L"builtin:" + std::to_wstring(source.app)) : bySource.find(path);
        if (item != bySource.end()) {
            source.picture = item->second;
            source.style = Style::Pack;
            source.revision = revision;
        }
    }
    if (byToken.empty() && path.empty()) return;
    const std::wstring_view prefix = L"shell:AppsFolder\\";
    const auto model = path.starts_with(prefix) ? path.substr(prefix.size()) : pin ? pin->model : L"";
    if (!byToken.empty()) {
        const auto match = [&](const std::wstring& text) {
            if (text.empty()) return false;
            const auto it = byToken.find(fold(text));
            if (it == byToken.end()) return false;
            // Carry both fallbacks by value to the existing cache worker.
            // '|' cannot appear in either validated Windows file path.
            if (source.picture.empty()) source.picture = it->second;
            else if (source.picture != it->second) source.picture += L"|" + it->second;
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
    if (!source.picture.empty()) return;
    const auto name = std::filesystem::path(pin && !pin->target.empty() ? pin->target : path).filename().native();
    if (identity::same(name, L"Clock.exe") ||
        identity::same(model, L"Microsoft.WindowsAlarms_8wekyb3d8bbwe!App")) source.style = Style::Clock;
    else if (identity::same(name, L"Calendar.exe") ||
             identity::same(model, L"microsoft.windowscommunicationsapps_8wekyb3d8bbwe!microsoft.windowslive.calendar"))
        source.style = Style::Calendar;
    else return;
    SYSTEMTIME now{};
    if (localTime) now = *localTime;
    else GetLocalTime(&now);
    const uint64_t date = now.wYear * 10000u + now.wMonth * 100u + now.wDay;
    source.revision = source.style == Style::Clock ? date * 1440 + now.wHour * 60u + now.wMinute : date;
}

atrium::IconImage loadDecoratedIcon(const IconSource& source, int pixels)
{
    using namespace visuals;
    if (source.style == Style::Application) return loadIconPixels(source, pixels);
    if (pixels <= 0 || pixels > 256) return {};
    if (source.style == Style::Pack) {
        const auto split = source.picture.find(L'|');
        auto image = decodePng(readPng(source.picture.substr(0, split)), pixels);
        if (image.Empty() && split != std::wstring::npos)
            image = decodePng(readPng(source.picture.substr(split + 1)), pixels);
        return image.Empty() ? loadIconPixels(source, pixels) : image;
    }
    std::vector<BYTE> data(size_t(pixels) * pixels * 4);
    {
        Bitmap canvas(pixels, pixels, pixels * 4, PixelFormat32bppPARGB, data.data());
        Graphics g(&canvas);
        g.SetPageUnit(UnitPixel);
        drawTime(g, source.style, source.revision, pixels);
    }
    return atrium::IconImage::FromBgra(pixels, pixels, std::move(data));
}

} // namespace vitra::dock
