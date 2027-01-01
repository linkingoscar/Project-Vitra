// Use a private Programs folder. Inspect embedded application icons only;
// neither the shortcut nor any installed application is launched.
#include "app_index.h"
#include "shell_tools/repair.h"
#include "e13/s/programs_fixture.h"

#include <aclapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>

#pragma comment(lib, "advapi32.lib")

namespace {
using namespace vitra::dock;
namespace fs = std::filesystem;

void require(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}

void shortcut(const fs::path& link, const std::wstring& program, const wchar_t* args = L"")
{
    Microsoft::WRL::ComPtr<IShellLinkW> shell;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    require(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(shell.GetAddressOf()))) &&
            SUCCEEDED(shell->SetPath(program.c_str())) && SUCCEEDED(shell->SetArguments(args)) &&
            SUCCEEDED(shell.As(&file)) &&
            SUCCEEDED(file->Save(link.c_str(), TRUE)), "fixture shortcut");
}

void snapshots(const fs::path& root, const std::wstring& target, const std::wstring& other)
{
    using namespace vitra::dock::repair;
    namespace rules = vitra::dock::repair::detail;
    namespace index = vitra::dock::detail;
    const std::atomic<bool> run{false}, stop{true};
    const auto user = root / L"User", common = root / L"Common";
    fs::create_directories(user / L"Startup");
    fs::create_directories(common / L"Tools");
    const index::ProgramRoots roots{{user.native(), common.native()}};
    const auto deadline = [] { return GetTickCount64() + 10000; };
    const auto source = user / L"编辑.lnk";
    const auto moved = common / L"Tools" / source.filename();
    shortcut(source, target, L"--mode=Work");
    const auto pin = resolveLaunch(source.native());
    require(pin && verifiedLinks(*pin, run).coverage == Coverage::Failed &&
            inspect(*pin).status == Status::Intact, "live source must bypass recovery");
    require(fs::remove(source), "remove original fixture");
    const auto catalog = [&](const index::ProgramRoots& scope) {
        return rules::verifiedPrograms(*pin, run, scope, deadline());
    };
    const auto review = [&](const VerifiedCatalog& links) {
        return inspect(*pin, {links.entries, links.coverage});
    };
    require(review(catalog(roots)).status == Status::Invalid, "empty completed search");
    shortcut(moved, target, L"--mode=work");
    shortcut(common / source.filename(), other, pin->args.c_str());
    shortcut(user / L"Startup" / source.filename(), target);
    { std::ofstream(user / L"unrelated.lnk") << "not a link"; }
    const auto apps = index::programSnapshot(roots, run, deadline());
    require(apps.complete && apps.entries.size() == 3, "Programs listing read link contents or included Startup");
    const auto links = catalog(roots);
    const auto report = review(links);
    require(links.coverage == Coverage::Complete && links.entries.size() == 1 &&
            report.status == Status::Review && report.candidates.size() == 1 &&
            report.candidates[0].binding.source == moved.native() &&
            report.candidates[0].changed.args && report.candidates[0].changed.source &&
            !report.candidates[0].changed.target && report.candidates[0].binding.args == L"--mode=work",
            "unverified name match or lost argument diff");
    auto modelPin = *pin;
    modelPin.model = L"Other.Desktop.Profile";
    require(rules::verifiedPrograms(modelPin, run, roots, deadline()).entries.empty(), "model mismatch");

    auto denied = roots;
    denied.error = ERROR_ACCESS_DENIED; // Inject known-folder discovery failure, no ACL changes.
    const auto partial = index::programSnapshot(denied, run, deadline());
    require(!partial.complete && partial.entries.size() == apps.entries.size() &&
            review(catalog(denied)).status == Status::Denied, "access failure promoted partial evidence");
    auto missing = roots;
    missing.paths.push_back((root / L"Gone").native());
    require(!index::programSnapshot(missing, run, deadline()).complete &&
            review(catalog(missing)).status == Status::Incomplete, "missing root accepted");
    const auto expired = rules::verifiedPrograms(*pin, run, roots, 0);
    require(!index::programSnapshot(roots, run, 0).complete && expired.coverage == Coverage::TimedOut &&
            review(expired).status == Status::Incomplete, "expired scan accepted");
    const auto cancelled = verifiedLinks(*pin, stop);
    require(!indexSnapshot(stop).complete && cancelled.coverage == Coverage::Cancelled &&
            cancelled.entries.empty() && review(cancelled).status == Status::Incomplete, "cancelled scan accepted");

    const auto alternate = user / L"Edit.lnk"; // target stem, different source
    { std::ofstream(alternate) << "broken"; }
    require(review(catalog(roots)).status == Status::Incomplete, "unreadable related link ignored");
    shortcut(alternate, target, pin->args.c_str());
    require(review(catalog(roots)).status == Status::Ambiguous && review(links).status == Status::Review,
            "two sources collapsed or prior snapshot mutated");
    require(fs::remove(alternate), "remove alternate");
    auto deep = user;
    for (int level = 0; level < 9; ++level) deep /= L"x";
    fs::create_directories(deep);
    shortcut(deep / source.filename(), target);
    require(!index::programSnapshot(roots, run, deadline()).complete &&
            catalog(roots).coverage == Coverage::Truncated, "depth limit reported complete");
    for (int i = 0; i < 65; ++i) {
        const auto folder = common / std::to_wstring(i);
        fs::create_directory(folder);
        fs::copy_file(moved, folder / source.filename());
    }
    const auto limited = catalog({{common.native()}});
    require(limited.coverage == Coverage::Truncated && limited.entries.size() <= 64 &&
            review(limited).status == Status::Incomplete && !fs::exists(source), "parse cap or original mutation");
    std::puts("S4: owned COM links, bounded Programs, name collision, argument case, denial, timeout, cancel and caps passed");
}

// Restrict only the newly created Common directory, without inheritance.
// Keep the handle open to restore its original DACL even on assertion failure.
struct DenyListing {
    HANDLE folder{INVALID_HANDLE_VALUE};
    PSECURITY_DESCRIPTOR descriptor{};
    PACL before{}, after{};
    bool installed{};

    void apply(const dock_fixture::PrivatePrograms& fixture)
    {
        folder = CreateFileW(fixture.second.parent_path().c_str(), READ_CONTROL | WRITE_DAC,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        require(folder != INVALID_HANDLE_VALUE && GetSecurityInfo(folder, SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION, nullptr, nullptr, &before, nullptr, &descriptor) == ERROR_SUCCESS &&
            before, "read private directory permissions");
        BYTE world[SECURITY_MAX_SID_SIZE]{};
        DWORD bytes = sizeof(world);
        require(CreateWellKnownSid(WinWorldSid, nullptr, world, &bytes), "fixture trustee");
        EXPLICIT_ACCESS rule{};
        rule.grfAccessMode = DENY_ACCESS;
        rule.grfAccessPermissions = FILE_LIST_DIRECTORY;
        BuildTrusteeWithSidW(&rule.Trustee, world);
        require(SetEntriesInAclW(1, &rule, before, &after) == ERROR_SUCCESS &&
                SetSecurityInfo(folder, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                nullptr, nullptr, after, nullptr) == ERROR_SUCCESS, "deny private listing");
        installed = true;
    }
    ~DenyListing()
    {
        if (installed) SetSecurityInfo(folder, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                      nullptr, nullptr, before, nullptr);
        if (after) LocalFree(after);
        if (descriptor) LocalFree(descriptor);
        if (folder != INVALID_HANDLE_VALUE) CloseHandle(folder);
    }
};

void rechecks(const fs::path& root, const fs::path& target)
{
    using namespace vitra::dock::repair;
    using Fixture = dock_fixture::PrivatePrograms;
    unsigned number{};
    for (const auto& expected : Fixture::rechecks) {
        Fixture fixture(root / (L"Programs-" + std::to_wstring(++number)), target);
        const auto pin = resolveLaunch(fixture.original.native());
        require(pin && pin->args == L"--profile=Work", "seed private pin");
        fixture.moveOriginal();
        std::atomic<bool> cancel{false};
        const auto scan = [&] {
            return repair::detail::verifiedPrograms(*pin, cancel, fixture.roots(), GetTickCount64() + 10000);
        };
        const auto review = [&](const VerifiedCatalog& links) {
            return inspect(*pin, {links.entries, links.coverage});
        };
        const auto offered = scan();
        const auto first = review(offered);
        require(first.coverage == Coverage::Complete && first.status == Status::Review &&
                first.candidates.size() == 1, "first review requires a unique complete match");
        const auto& prior = first.candidates.front();
        require(prior.evidence == Evidence::CachedShortcut && prior.binding.source == fixture.candidate.native() &&
                prior.changed.source && !prior.changed.target && !prior.changed.args && !prior.changed.workdir &&
                !prior.changed.model && prior.binding.label == pin->label, "incorrect first diff");

        if (expected.change == Fixture::Change::ReturnOriginal) {
            // Cancellation and a restored source both stop verifiedLinks
            // before it looks up any Windows known folders.
            cancel = true;
            for (const auto& stopped : {scan(), verifiedLinks(*pin, cancel)}) {
                require(stopped.coverage == Coverage::Cancelled && stopped.entries.empty() &&
                        review(stopped).status == Status::Incomplete, "cancel retained the offered link");
            }
            cancel = false;
        }
        fixture.changeBeforeConfirmation(expected.change);
        if (expected.change == Fixture::Change::AddSecond) {
            DenyListing denied;
            denied.apply(fixture);
            const auto partial = review(scan());
            require(partial.coverage == Coverage::Denied && partial.status == Status::Denied &&
                    partial.candidates.size() == 1 && partial.candidates.front().binding.source == prior.binding.source,
                    "losing access turned a partial scan into approval");
        }
        const auto fresh = scan();
        const auto checked = review(fresh);
        require(checked.coverage == Coverage::Complete && checked.status == expected.status &&
                checked.candidates.size() == expected.count, "wrong recheck result");
        if (expected.change == Fixture::Change::ReturnOriginal) {
            const auto live = verifiedLinks(*pin, cancel);
            require(fresh.coverage == Coverage::Failed && fresh.entries.empty() &&
                    live.coverage == Coverage::Failed && live.entries.empty() &&
                    review(offered).status == Status::Intact && review(live).status == Status::Intact,
                    "returned original lost precedence to the old offer");
        } else if (expected.change == Fixture::Change::AddSecond) {
            require(checked.candidates[0].binding.source != checked.candidates[1].binding.source &&
                    sameLaunch(checked.candidates[0].binding, checked.candidates[1].binding),
                    "different links to one target collapsed after ACL restore");
        } else {
            const auto& changed = checked.candidates.front();
            require(changed.evidence == Evidence::CachedShortcut && changed.binding.source == prior.binding.source &&
                    changed.changed.args && changed.binding.args == L"--profile=work" &&
                    !sameLaunch(changed.binding, prior.binding), "changed args reused original confirmation");
        }
        require(prior.binding.args == L"--profile=Work" && fs::exists(fixture.candidate) &&
                fs::exists(fixture.original) == (expected.change == Fixture::Change::ReturnOriginal),
                "inspection changed a private link or mutated an earlier report");
    }
    std::puts("S6 Programs: unique to intact, denied to ambiguous, changed arguments and cancelled recheck passed");
}

// Cases from Lumedesktop 1883ecf dock_target_repair_test.cpp, adapted for
// review-only results. All files including the PE copies belong to this test.
void repairs(const fs::path& root)
{
    using namespace vitra::dock::repair;
    namespace rules = vitra::dock::repair::detail;
    wchar_t module[1024]{};
    const auto length = GetModuleFileNameW(nullptr, module, ARRAYSIZE(module));
    require(length && length < ARRAYSIZE(module), "fixture module");
    const auto install = [&](const fs::path& name) {
        const auto path = root / name;
        fs::create_directories(path.parent_path());
        require(fs::copy_file(module, path), "private PE");
        return path.native();
    };
    const auto original = install(L"编辑器\\app-1.8.0\\bin\\Edit.exe");
    const auto pin = resolveLaunch(original);
    require(pin.has_value(), "original executable");
    install(L"编辑器\\app-9.0-beta\\bin\\Edit.exe");
    install(L"编辑器\\v9.0\\bin\\Edit.exe");
    install(L"编辑器\\app-1.7\\bin\\Edit.exe");
    install(L"编辑器\\app-9.0\\Edit.exe");
    const auto other = install(L"别的应用\\app-9.0\\bin\\Edit.exe");
    require(inspect(*pin).status == Status::Intact && fs::remove(original), "intact pin");
    require(inspect(*pin).status == Status::Invalid, "wrong product, version, channel or suffix");
    install(L"编辑器\\app-1.9\\bin\\Edit.exe");
    const auto newest = install(L"编辑器\\app-1.10\\bin\\Edit.exe");
    snapshots(root, newest, other);
    rechecks(root, newest);
    auto found = inspect(*pin);
    require(found.status == Status::Review && found.candidates.size() == 1 &&
            found.candidates[0].evidence == Evidence::VersionDirectory &&
            found.candidates[0].binding.target == newest && found.candidates[0].changed.source &&
            found.candidates[0].changed.target && found.candidates[0].changed.workdir &&
            found.original.source == original && !fs::exists(original), "numeric upgrade diff");
    install(L"编辑器\\app-1.010.0\\bin\\Edit.exe");
    require(inspect(*pin).status == Status::Ambiguous, "equal releases");
    for (int i = 0; i < 513; ++i)
        require(fs::create_directory(root / L"编辑器" / (L"extra-" + std::to_wstring(i))), "version scan fixture");
    const auto capped = inspect(*pin);
    require(capped.status == Status::Incomplete &&
            (capped.coverage == Coverage::Truncated || capped.coverage == Coverage::TimedOut),
            "partial version directory misclassified");
    require(rules::appPathMatches(L"C:\\Edit\\bin\\Edit.exe", L"D:\\Programs\\Edit\\bin\\Edit.exe") &&
            !rules::appPathMatches(L"C:\\Edit\\bin\\Edit.exe", L"D:\\Wrong\\bin\\Edit.exe") &&
            !rules::appPathMatches(L"C:\\Edit\\bin\\Edit.exe", L"D:\\Edit\\Edit.exe"), "App Paths suffix");
    const auto link = root / L"任意名称.lnk";
    shortcut(link, newest, L"--profile=Work");
    const auto known = resolveLaunch(link.native());
    require(known && inspect(*known).status == Status::Intact, "live shortcut");
    shortcut(link, newest, L"--profile=work");
    auto changed = inspect(*known);
    require(changed.status == Status::Review && changed.candidates.front().changed.args &&
            !changed.candidates.front().changed.target && changed.original.args == L"--profile=Work" &&
            changed.candidates.front().binding.args == L"--profile=work", "argument case");
    shortcut(link, other, known->args.c_str());
    changed = inspect(*known);
    require(changed.status == Status::Review && changed.candidates.front().changed.target &&
            !changed.candidates.front().changed.source && fs::remove(link), "repointed shortcut");
    const auto moved = root / L"改名.lnk";
    shortcut(moved, newest, known->args.c_str());
    const auto current = resolveLaunch(moved.native());
    require(current && sameLaunch(*known, *current), "fixture link rename");
    std::vector<Launch> links{*current, *current};
    found = inspect(*known, {links, Coverage::Complete});
    require(found.status == Status::Review && found.candidates.size() == 1 &&
            found.candidates.front().evidence == Evidence::CachedShortcut &&
            found.candidates.front().changed.source && !found.candidates.front().changed.args,
            "source-only change and identical duplicates");
    require(inspect(*known).status == Status::Incomplete &&
            inspect(*known, {links, Coverage::Denied}).status == Status::Denied &&
            inspect(*known, {links, Coverage::TimedOut}).status == Status::Incomplete &&
            inspect(*known, {links, Coverage::Truncated}).status == Status::Incomplete, "partial catalog");
    links.back().source = (root / L"第二个.lnk").native();
    require(inspect(*known, {links, Coverage::Complete}).status == Status::Ambiguous, "two sources");
    for (int i = 0; i < 63; ++i) {
        links.push_back(*current);
        links.back().source = (root / (L"alt-" + std::to_wstring(i) + L".lnk")).native();
    }
    const auto limited = inspect(*known, {links, Coverage::Complete});
    require(limited.candidates.size() == 64 && limited.status == Status::Incomplete &&
            limited.coverage == Coverage::Truncated &&
            inspect(*known, {links, Coverage::Denied}).status == Status::Denied &&
            inspect(*known, {links, Coverage::TimedOut}).coverage == Coverage::TimedOut,
            "candidate cap masked an access failure or timeout");
    links.resize(1);
    links.resize(4097, links.front());
    require(inspect(*known, {links, Coverage::Complete}).status == Status::Incomplete, "catalog budget");
    links.resize(1);
    links.front().target = other;
    require(inspect(*known, {links, Coverage::Complete}).status == Status::Invalid, "filename is not identity");
    Launch host = *known;
    host.target = links.front().target = L"C:\\Apps\\chrome.exe";
    require(inspect(host, {links, Coverage::Complete}).status == Status::Ambiguous, "shared host");
    Launch package{L"Example", L"shell:AppsFolder\\Family_suffix!App", {}, {}, {}, L"Family_suffix!App"};
    auto sibling = package;
    sibling.model = L"Family_suffix!Other";
    require(rules::current(package, package).status == Status::Intact &&
            rules::current(package, sibling).status == Status::Invalid &&
            inspect(sibling).status == Status::Invalid, "full package identity");
    package.model = L"Win32.Profile";
    package.source = L"shell:AppsFolder\\" + package.model;
    require(inspect(package).status == Status::Invalid, "desktop model promoted to package");
    Report denied{*known};
    rules::failure(denied, ERROR_ACCESS_DENIED);
    rules::finish(denied);
    require(denied.status == Status::Denied, "permission failure confused with missing file");
    std::puts("Repair candidates: versions, App Paths, links, arguments, ambiguity, packages and coverage passed");
}

void exercise()
{
    const std::atomic<bool> stop{true}, run{false};
    require(indexApps(stop).empty(), "cancelled index");
    for (const auto* path : {L"shell:AppsFolder\\X!app", L"shell:AppsFolder\\Missing_abc!App",
                             L"shell:AppsFolder\\Family_suffix!App\\..\\X", L"https://example.invalid",
                             L"\\\\server\\share\\file.exe", L"local.exe"}) {
        require(!packagedLaunch(path) && fileIcon(path, 48).Empty(), "accepted unsupported app source");
    }
    Launch invalid;
    invalid.source = L"shell:AppsFolder\\Missing_abc!App";
    invalid.model = L"Missing_abc!App";
    invalid.args = L"--untrusted";
    require(!startPackaged(invalid), "packaged launch accepted arguments");

    wchar_t system[MAX_PATH]{};
    const auto n = GetSystemDirectoryW(system, ARRAYSIZE(system));
    require(n && n < ARRAYSIZE(system), "system directory");
    std::wstring program;
    for (const auto* file : {L"\\Taskmgr.exe", L"\\notepad.exe", L"\\cmd.exe"}) {
        auto exe = std::wstring(system) + file;
        const auto icon = fileIcon(exe, 64);
        if (icon.Empty()) continue;
        require(icon.width == 64 && icon.height == 64 && icon.ByteSize() == 64 * 64 * 4, "icon size");
        bool visible = false;
        for (size_t i = 3; i < icon.ByteSize(); i += 4) visible |= icon.Bytes()[i] != 0;
        if (!visible) continue;
        program = exe;
        break;
    }
    require(!program.empty() && fileIcon(program, 0).Empty() &&
            fileIcon(program, 257).Empty(), "missing program icon or incorrect size limits");

    const auto root = fs::temp_directory_path() / (L"vitra-index-" + std::to_wstring(GetCurrentProcessId())
                                                  + L"-" + std::to_wstring(GetTickCount64()));
    require(fs::create_directory(root), "fixture root");
    struct Cleanup {
        fs::path root;
        ~Cleanup() {
            std::error_code error;
            for (auto name : {L"Tools\\Item 2.LNK", L"Tools", L"Item 10.lnk", L"Startup\\Ignore.lnk", L"Startup"})
                fs::remove(root / name, error);
            fs::remove(root, error);
        }
    } cleanup{root};
    require(fs::create_directory(root / L"Tools") && fs::create_directory(root / L"Startup"), "fixture folders");
    shortcut(root / L"Tools\\Item 2.LNK", program);
    shortcut(root / L"Item 10.lnk", program);
    shortcut(root / L"Startup\\Ignore.lnk", program);
    const auto entries = vitra::dock::detail::indexPrograms({root.native(), root.native(), L"\\\\remote\\Programs"}, run);
    require(entries.size() == 2 && entries[0].label == L"Item 2" && entries[1].label == L"Item 10",
            "subdirectories, deduplication, Startup filter or natural sorting");
    const auto image = fileIcon(entries[0].source, 48);
    const auto direct = fileIcon(program, 48);
    require(!image.Empty() && image.Bytes() == direct.Bytes() && image.ByteSize() == 48 * 48 * 4,
            "shortcut and program icon mismatch");
    require(fs::remove(entries[0].source) && fileIcon(entries[0].source, 48).Empty(), "deleted shortcut accepted");
    const auto repairRoot = root / L"repairs";
    require(fs::create_directory(repairRoot), "private repair tree");
    struct RemoveRepairs {
        fs::path path;
        ~RemoveRepairs() { std::error_code ec; fs::remove_all(path, ec); }
    } removeRepairs{repairRoot};
    repairs(fs::canonical(repairRoot));
}
} // namespace

int main()
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    int result = 0;
    try {
        exercise();
        std::puts("Dock application index, shortcut icon, bounds and cancellation passed");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Dock index: %s\n", e.what());
        result = 1;
    }
    CoUninitialize();
    return result;
}
