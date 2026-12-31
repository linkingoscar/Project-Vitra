// Adapted from Atrium Desktop 8fda9ca, native/core/shell:
// app_catalog.cpp (AppsFolder enumeration, sort), app_catalog_stamp.cpp (links),
// shell_icon.cpp (resource extraction, package lookup, bitmap conversion) and
// shell_launch.cpp (AUMID activation). MIT, see third-party/atrium-dock/LICENSE.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors
#include "app_index.h"
#include "icons.h"
#include "identity.h"
#include "shell_tools/directory.h"

#include <appmodel.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propkey.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace vitra::dock {
namespace {
using Microsoft::WRL::ComPtr;
using atrium::IconImage;
using identity::same;
using Text = std::wstring_view;
constexpr wchar_t appsFolder[] = L"shell:AppsFolder\\";
constexpr size_t maxEntries = 2048;

struct ShellString {
    PWSTR value{};
    ~ShellString() { CoTaskMemFree(value); }
};

std::wstring labelOf(Text name)
{
    if (name.empty() || name.find_first_of(L"\r\n\t") != Text::npos) return {};
    size_t n = std::min<size_t>(name.size(), 63);
    if (IS_HIGH_SURROGATE(name[n - 1])) --n;
    return std::wstring(name.substr(0, n));
}

// Both the bounded legacy index and the streaming reader skip reparse
// points, hidden entries and files that could hydrate on access.
template<class Stop, class Visit>
DWORD walk(const std::wstring& dir, Stop stop, Visit visit)
{
    WIN32_FIND_DATAW data{};
    struct Search {
        HANDLE handle;
        ~Search() { if (handle != INVALID_HANDLE_VALUE) FindClose(handle); }
    } search{FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0)};
    if (search.handle == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : error;
    }
    do {
        if (stop()) return ERROR_CANCELLED;
        if (data.dwFileAttributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_HIDDEN |
                                     FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_SYSTEM |
                                     FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS))
            continue;
        const Text name = data.cFileName;
        if (name.empty() || name.back() == L'.' || name.back() == L' ' || dir.size() + name.size() + 1 > 1023) continue;
        if (!visit(name, dir + L"\\" + data.cFileName, (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0))
            return ERROR_CANCELLED;
    } while (FindNextFileW(search.handle, &data));
    const auto error = GetLastError();
    return error == ERROR_NO_MORE_FILES ? ERROR_SUCCESS : error;
}

template<class Visit>
bool listDirectory(const std::wstring& dir, size_t& inspected, Visit visit)
{
    const auto result = walk(dir, [&] { return ++inspected > 8192; }, visit);
    return result == ERROR_SUCCESS || result == ERROR_CANCELLED;
}

// Do not load arbitrary shell links or their external icon paths when listing
// Programs. Only the chosen entry is passed to resolveLaunch.
void collectLinks(const std::wstring& dir, std::vector<AppEntry>& out, const std::atomic<bool>& stopping,
                  size_t& inspected, unsigned depth = 0)
{
    if (depth > 8 || stopping || out.size() >= maxEntries || inspected >= 8192) return;
    listDirectory(dir, inspected, [&](Text name, const std::wstring& path, bool folder) {
        if (stopping || out.size() >= maxEntries) return false;
        if (folder) {
            if (!same(name, L"Startup")) collectLinks(path, out, stopping, inspected, depth + 1);
        } else if (name.size() > 4 && same(name.substr(name.size() - 4), L".lnk")) {
            auto label = labelOf(name.substr(0, name.size() - 4));
            if (!label.empty()) out.push_back({std::move(label), path});
        }
        return true;
    });
}

void arrange(std::vector<AppEntry>& apps)
{
    std::sort(apps.begin(), apps.end(), [](const AppEntry& a, const AppEntry& b) {
        const int order = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS,
                                           a.label.c_str(), -1, b.label.c_str(), -1, nullptr, nullptr, 0);
        return order == CSTR_EQUAL ? a.source < b.source : order == CSTR_LESS_THAN;
    });
    apps.erase(std::unique(apps.begin(), apps.end(), [](const AppEntry& a, const AppEntry& b) {
        return same(a.source, b.source);
    }), apps.end());
}

bool modelSyntax(Text id)
{
    const auto bang = id.find(L'!');
    if (!bang || bang == Text::npos || bang + 1 == id.size() || id.size() > 131 ||
        id.find(L'!', bang + 1) != Text::npos || id.substr(0, bang).find(L'_') == Text::npos) return false;
    return std::all_of(id.begin(), id.end(), [](wchar_t c) {
        return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') ||
               c == L'.' || c == L'_' || c == L'-' || c == L'!';
    });
}

std::wstring itemModel(IShellItem2* item)
{
    ShellString value;
    if (FAILED(item->GetString(PKEY_AppUserModel_ID, &value.value)) || !value.value || !modelSyntax(value.value))
        return {};
    return value.value;
}

std::wstring itemLabel(IShellItem* item)
{
    ShellString value;
    if (FAILED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &value.value)) || !value.value) return {};
    return labelOf(value.value);
}

void collectPackages(std::vector<AppEntry>& apps, const std::atomic<bool>& stopping)
{
    ComPtr<IShellItem> folder;
    if (stopping || FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr,
                                                   IID_PPV_ARGS(folder.GetAddressOf()))) || !folder) return;
    ComPtr<IEnumShellItems> items;
    if (FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(items.GetAddressOf()))) || !items) return;
    for (int n = 0; !stopping && n < 4096 && apps.size() < maxEntries; ++n) {
        ComPtr<IShellItem> item;
        if (items->Next(1, item.GetAddressOf(), nullptr) != S_OK || !item) break;
        ShellString parsed;
        if (FAILED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &parsed.value)) ||
            !parsed.value || !modelSyntax(parsed.value)) continue;
        ComPtr<IShellItem2> properties;
        if (FAILED(item.As(&properties)) || !properties || !same(itemModel(properties.Get()), parsed.value)) continue;
        auto label = itemLabel(item.Get());
        if (!label.empty()) apps.push_back({std::move(label), appsFolder + std::wstring(parsed.value)});
    }
}

// Verify both a registered package family and the individual AppsFolder item.
// A window-supplied ID or a path with a shell: prefix cannot stand in for either.
ComPtr<IShellItem2> packageItem(const std::wstring& source)
{
    if (!source.starts_with(appsFolder)) return {};
    const auto id = source.substr(ARRAYSIZE(appsFolder) - 1);
    if (!modelSyntax(id)) return {};
    UINT32 count{}, length{};
    if (GetPackagesByPackageFamily(id.substr(0, id.find(L'!')).c_str(), &count, nullptr, &length, nullptr)
        != ERROR_INSUFFICIENT_BUFFER || !count) return {};
    ComPtr<IShellItem2> item;
    if (FAILED(SHCreateItemFromParsingName(source.c_str(), nullptr, IID_PPV_ARGS(item.GetAddressOf()))) ||
        !item || !same(itemModel(item.Get()), id)) return {};
    return item;
}

// Top-down BGRA from the Shell. Some providers return straight alpha or a
// smaller bitmap, but all cached images must be square and premultiplied.
IconImage bitmapImage(HBITMAP bitmap, int size)
{
    BITMAP bm{};
    if (!GetObjectW(bitmap, sizeof(bm), &bm)) return {};
    const int w = bm.bmWidth, h = bm.bmHeight;
    if (w <= 0 || h <= 0 || w > 512 || h > 512) return {};
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    std::vector<BYTE> bytes(size_t(w) * h * 4);
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return {};
    const int lines = GetDIBits(dc, bitmap, 0, h, bytes.data(), &info, DIB_RGB_COLORS);
    DeleteDC(dc);
    if (lines != h) return {};
    bool alpha = false, straight = false;
    for (size_t i = 0; i < bytes.size(); i += 4) {
        const auto a = bytes[i + 3];
        alpha |= a != 0;
        straight |= bytes[i] > a || bytes[i + 1] > a || bytes[i + 2] > a;
    }
    if (!alpha) {
        for (size_t i = 3; i < bytes.size(); i += 4) bytes[i] = 255;
    } else if (straight) {
        for (size_t i = 0; i < bytes.size(); i += 4)
            for (size_t c = 0; c < 3; ++c) bytes[i + c] = BYTE((bytes[i + c] * bytes[i + 3] + 127) / 255);
    }
    if (w == size && h == size) return IconImage::FromBgra(size, size, std::move(bytes));
    std::vector<BYTE> out(size_t(size) * size * 4);
    const double scale = double(size) / std::max(w, h);
    const int dw = std::max(1, int(std::lround(w * scale))), dh = std::max(1, int(std::lround(h * scale)));
    const int ox = (size - dw) / 2, oy = (size - dh) / 2;
    auto at = [&](int x, int y, int c) {
        return bytes[(size_t(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)) * 4 + c];
    };
    for (int y = 0; y < dh; ++y) {
        const double fy = (y + 0.5) * h / dh - 0.5;
        const int iy = int(std::floor(fy));
        const double ty = fy - iy;
        for (int x = 0; x < dw; ++x) {
            const double fx = (x + 0.5) * w / dw - 0.5;
            const int ix = int(std::floor(fx));
            const double tx = fx - ix;
            for (int c = 0; c < 4; ++c) {
                const double value = (at(ix, iy, c) * (1 - tx) + at(ix + 1, iy, c) * tx) * (1 - ty)
                                   + (at(ix, iy + 1, c) * (1 - tx) + at(ix + 1, iy + 1, c) * tx) * ty;
                out[(size_t(y + oy) * size + x + ox) * 4 + c] = BYTE(std::lround(value));
            }
        }
    }
    return IconImage::FromBgra(size, size, std::move(out));
}
} // namespace

std::vector<AppEntry> detail::indexPrograms(const std::vector<std::wstring>& roots, const std::atomic<bool>& stopping)
{
    std::vector<AppEntry> apps;
    size_t inspected{};
    for (auto root : roots) {
        if (stopping) return {};
        if (localProgramFolder(root)) collectLinks(root, apps, stopping, inspected);
    }
    if (stopping) return {};
    arrange(apps);
    return apps;
}

std::optional<FolderItems> folderEntries(std::wstring directory)
{
    if (!localProgramFolder(directory)) return {};
    FolderItems result;
    size_t inspected{};
    if (!listDirectory(directory, inspected, [&](Text name, const std::wstring& path, bool folder) {
            if (result.folders.size() + result.files.size() >= 512) {
                result.truncated = true;
                return false;
            }
            (folder ? result.folders : result.files).push_back({std::wstring(name), path});
            return true;
        })) return {};
    result.truncated |= inspected > 8192;
    arrange(result.folders);
    arrange(result.files);
    return result;
}

std::vector<AppEntry> indexApps(const std::atomic<bool>& stopping)
{
    std::vector<std::wstring> roots;
    for (const auto folder : {&FOLDERID_Programs, &FOLDERID_CommonPrograms}) {
        if (stopping) return {};
        ShellString path;
        if (SUCCEEDED(SHGetKnownFolderPath(*folder, KF_FLAG_DONT_VERIFY, nullptr, &path.value)) && path.value)
            roots.emplace_back(path.value);
    }
    auto apps = detail::indexPrograms(roots, stopping);
    collectPackages(apps, stopping);
    if (stopping) return {};
    arrange(apps);
    return apps;
}

std::optional<Launch> packagedLaunch(const std::wstring& source)
{
    auto item = packageItem(source);
    if (!item) return {};
    Launch result;
    result.label = itemLabel(item.Get());
    if (result.label.empty()) return {};
    result.source = source;
    result.model = source.substr(ARRAYSIZE(appsFolder) - 1);
    return result;
}

bool startPackaged(const Launch& app, const LaunchApproval& approve)
{
    if (!app.target.empty() || !app.args.empty() || !app.workdir.empty() ||
        app.source != appsFolder + app.model || !packageItem(app.source)) return false;
    ComPtr<IApplicationActivationManager> activation;
    if (FAILED(CoCreateInstance(CLSID_ApplicationActivationManager, nullptr, CLSCTX_LOCAL_SERVER,
                                IID_PPV_ARGS(activation.GetAddressOf()))) || !activation) return false;
    DWORD pid{};
    return (!approve || approve()) && SUCCEEDED(activation->ActivateApplication(app.model.c_str(), nullptr, AO_NONE, &pid));
}

IconImage fileIcon(const std::wstring& source, int pixels)
{
    if (pixels <= 0 || pixels > 256 || source.empty()) return {};
    if (source.starts_with(appsFolder)) {
        auto item = packageItem(source);
        ComPtr<IShellItemImageFactory> factory;
        if (!item || FAILED(item.As(&factory)) || !factory) return {};
        struct Bitmap {
            HBITMAP value{};
            ~Bitmap() { if (value) DeleteObject(value); }
        } bitmap;
        if (FAILED(factory->GetImage(SIZE{pixels, pixels}, SIIGBF_ICONONLY, &bitmap.value)) || !bitmap.value) return {};
        return bitmapImage(bitmap.value, pixels);
    }
    // Resolve the target, never an untrusted icon location on the link. No
    // thumbnail providers, external icon helpers or application launches.
    const auto app = resolveLaunch(source);
    if (!app || app->target.empty()) return {};
    struct Icon {
        HICON value{};
        ~Icon() { if (value) DestroyIcon(value); }
    } icon;
    if (SHDefExtractIconW(app->target.c_str(), 0, 0, &icon.value, nullptr, MAKELONG(pixels, 0)) != S_OK)
        return {};
    return decodeIcon(icon.value, pixels);
}

namespace stack {

Error directoryError(DWORD code)
{
    switch (code) {
    case ERROR_SUCCESS: return Error::None;
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: return Error::Missing;
    case ERROR_ACCESS_DENIED: case ERROR_PRIVILEGE_NOT_HELD: return Error::Denied;
    case ERROR_NOT_READY: case ERROR_INVALID_DRIVE: case ERROR_DEVICE_NOT_CONNECTED:
    case ERROR_NO_MEDIA_IN_DRIVE: case ERROR_MEDIA_CHANGED: case ERROR_UNRECOGNIZED_VOLUME:
        return Error::Disconnected;
    case ERROR_INVALID_NAME: case ERROR_DIRECTORY: case ERROR_FILENAME_EXCED_RANGE: return Error::Invalid;
    case ERROR_FILE_INVALID: return Error::Changed;
    default: return Error::Read;
    }
}

namespace {
constexpr DWORD unavailable = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_REPARSE_POINT |
                              FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;

// Validate each component before descending, including during revalidation.
// Reject an absolute child, traversal, ADS and network paths before any I/O.
bool names(Text path)
{
    if (path.empty() || path.size() > 1023 || path.find_first_of(L":/*?\"<>|\r\n") != Text::npos ||
        path.find(L'\0') != Text::npos) return false;
    for (size_t pos = 0;;) {
        const auto slash = path.find(L'\\', pos);
        auto part = path.substr(pos, slash - pos);
        if (part.empty() || part.back() == L'.' || part.back() == L' ') return false;
        if (slash == Text::npos) return true;
        pos = slash + 1;
    }
}

// Only inspect metadata. Open the literal last component without following
// links, recalling offline data or interpreting a name as a DOS device.
DWORD objectId(const std::wstring& path, Kind kind, DirectoryId& id)
{
    const auto handle = CreateFileW((L"\\\\?\\" + path).c_str(), FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT |
                                    FILE_FLAG_OPEN_NO_RECALL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return GetLastError();
    BY_HANDLE_FILE_INFORMATION info{};
    const auto error = GetFileType(handle) != FILE_TYPE_DISK ? ERROR_INVALID_NAME :
                       GetFileInformationByHandle(handle, &info) ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    if (error) return error;
    const auto attrs = info.dwFileAttributes;
    if ((attrs & unavailable) || bool(attrs & FILE_ATTRIBUTE_DIRECTORY) != (kind == Kind::Folder) ||
        (kind == Kind::File && (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_DEVICE))))
        return ERROR_DIRECTORY;
    if (!info.nFileIndexHigh && !info.nFileIndexLow) return ERROR_FILE_INVALID;
    id = {info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow};
    return ERROR_SUCCESS;
}

DWORD identify(const Batch& batch, DirectoryId& id, DirectoryId& rootId)
{
    const auto& root = batch.root;
    const auto& dir = batch.directory;
    if (root.size() < 4 || dir.size() > 1023 || root[1] != L':' || root[2] != L'\\' ||
        !((root[0] >= L'A' && root[0] <= L'Z') || (root[0] >= L'a' && root[0] <= L'z')) ||
        !(dir == root || dir.starts_with(root + L"\\")) || !names(Text(dir).substr(3)))
        return ERROR_INVALID_NAME;
    const auto drive = GetDriveTypeW(root.substr(0, 3).c_str());
    if (drive == DRIVE_NO_ROOT_DIR || drive == DRIVE_UNKNOWN) return ERROR_INVALID_DRIVE;
    if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE && drive != DRIVE_RAMDISK && drive != DRIVE_CDROM)
        return ERROR_INVALID_NAME;
    for (size_t pos = 3;;) {
        const auto end = dir.find(L'\\', pos);
        const auto attrs = GetFileAttributesW(dir.substr(0, end).c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) return GetLastError();
        if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & unavailable) ||
            (pos > root.size() && (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))))
            return ERROR_DIRECTORY;
        if (end == root.size()) {
            if (const auto error = objectId(root, Kind::Folder, rootId)) return error;
        }
        if (end == Text::npos) break;
        pos = end + 1;
    }
    if (const auto error = objectId(dir, Kind::Folder, id)) return error;
    if (dir == root) rootId = id;
    return rootId.volume == id.volume ? ERROR_SUCCESS : ERROR_FILE_INVALID;
}

DWORD check(const Batch& batch)
{
    DirectoryId now, root;
    const auto error = identify(batch, now, root);
    if (error) return error;
    return now == batch.identity && root == batch.rootIdentity ? ERROR_SUCCESS : ERROR_FILE_INVALID;
}
} // namespace

bool currentDirectory(const Batch& batch)
{
    return batch.error == Error::None && check(batch) == ERROR_SUCCESS;
}

Error validateFile(const Batch& batch, const Entry& entry)
{
    if (batch.error != Error::None) return batch.error;
    if (batch.code) return directoryError(batch.code);
    if (!batch.request || entry.request != batch.request) return Error::Changed;
    if (entry.kind != Kind::File || !names(entry.name) || entry.name.find(L'\\') != Text::npos ||
        entry.path.size() > 1023 || entry.path != batch.directory + L"\\" + entry.name)
        return Error::Invalid;
    if (entry.code) return directoryError(entry.code);
    if (const auto error = check(batch)) return directoryError(error);
    DirectoryId now;
    if (const auto error = objectId(entry.path, Kind::File, now)) return directoryError(error);
    if (now != entry.identity || now.volume != batch.identity.volume) return Error::Changed;
    return directoryError(check(batch));
}

Reader::Reader(VolumeCheck monitor) : volumeCheck(monitor), worker([this] { run(); }) {}

Reader::~Reader()
{
    {
        std::lock_guard guard(lock);
        stopping = true;
        invalidate();
    }
    worker.join();
}

void Reader::invalidate()
{
    ++generation;
    pending.reset();
    ready.reset();
    CancelSynchronousIo(worker.native_handle());
    wake.notify_one();
}

void Reader::cancel()
{
    std::lock_guard guard(lock);
    invalidate();
}

uint64_t Reader::open(std::wstring root, std::wstring relative)
{
    std::lock_guard guard(lock);
    invalidate();
    pending.emplace(Request{generation.load(), std::move(root), std::move(relative)});
    return pending->id;
}

std::optional<Batch> Reader::take(uint64_t request)
{
    std::lock_guard guard(lock);
    if (!ready || ready->request != request) return {};
    std::optional<Batch> result;
    result.swap(ready);
    wake.notify_one();
    return result;
}

void Reader::run()
{
    for (;;) {
        std::unique_lock guard(lock);
        wake.wait(guard, [&] { return stopping || pending; });
        if (stopping) return;
        auto job = std::move(*pending);
        pending.reset();
        guard.unlock();
        try {
            read(job);
        } catch (...) {
            Batch failed{std::move(job.root), {}, job.id};
            failed.error = Error::Read;
            failed.code = ERROR_GEN_FAILURE;
            publish(failed);
        }
    }
}

bool Reader::publish(Batch& batch)
{
    std::unique_lock guard(lock);
    wake.wait(guard, [&] { return generation != batch.request || !ready; });
    if (generation != batch.request) return false;
    guard.unlock();
    // A reader may have waited here for a slow panel while the drive changed.
    if (!batch.code) batch.code = check(batch);
    if (!batch.code && volumeCheck) batch.code = volumeCheck(batch);
    if (batch.code) {
        batch.error = directoryError(batch.code);
        batch.entries.clear();
        batch.more = false;
    }
    guard.lock();
    if (generation != batch.request) return false;
    const bool more = batch.more;
    ready.emplace(std::move(batch));
    return more;
}

void Reader::read(const Request& request)
{
    Batch batch{request.root, request.root, request.id};
    if (!request.relative.empty()) batch.directory += L"\\" + request.relative;
    batch.code = identify(batch, batch.identity, batch.rootIdentity);
    if (batch.code) {
        publish(batch);
        return;
    }
    const auto directory = batch.directory;
    const auto id = batch.identity;
    const auto rootId = batch.rootIdentity;
    const auto cancelled = [&] { return generation != request.id; };
    bool ended = false;
    size_t number{};
    const auto result = walk(directory, cancelled, [&](Text name, std::wstring path, bool folder) {
        // One item of lookahead means an exact multiple needs no empty tail.
        if (batch.entries.size() == batchSize) {
            batch.more = true;
            if (!publish(batch)) {
                ended = true;
                return false;
            }
            batch = Batch{request.root, directory, request.id, ++number};
            batch.identity = id;
            batch.rootIdentity = rootId;
        }
        Entry entry{folder ? Kind::Folder : Kind::File, std::wstring(name), std::move(path)};
        entry.request = request.id;
        if (!folder) entry.code = objectId(entry.path, Kind::File, entry.identity);
        batch.entries.push_back(std::move(entry));
        return true;
    });
    if (cancelled() || ended) return;
    batch.code = result;
    publish(batch);
}

} // namespace stack
} // namespace vitra::dock
