#include "bar.h"
#include "desktop_prompt.h"
#include "identity.h"
#include "shell_tools/repair.h"

#include <chrono>
#include <objidl.h>
using std::max;
using std::min;
#include <gdiplus.h>

namespace vitra::dock {
namespace {
bool exact(const Launch& a, const Launch& b)
{
    return a.source == b.source && a.target == b.target && a.model == b.model &&
           a.args == b.args && a.workdir == b.workdir && a.label == b.label;
}

repair::Report inspectPin(const Launch& before, const std::atomic<bool>& cancel)
{
    auto report = repair::inspect(before);
    if (report.status != repair::Status::Incomplete || report.coverage != repair::Coverage::Failed ||
        !identity::same(std::filesystem::path(before.source).extension().native(), L".lnk")) return report;
    // Only a missing link needs a bounded, verified Programs scan. The
    // display index contains untrusted names, not approved launch records.
    // The synthetic host supplies a private Programs tree on both passes.
    auto programs = scriptedPrograms();
    const auto links = programs.empty() ? repair::verifiedLinks(before, cancel) :
        repair::detail::verifiedPrograms(before, cancel, {std::move(programs)}, GetTickCount64() + 450);
    return repair::inspect(before, {links.entries, links.coverage});
}

const wchar_t* evidenceText(repair::Evidence source)
{
    using enum repair::Evidence;
    switch (source) {
    case CurrentShortcut: return L"原快捷方式已更改";
    case CachedShortcut: return L"已核验的快捷方式";
    case VersionDirectory: return L"同一程序的新版本目录";
    case UserAppPath: return L"当前用户注册的应用路径";
    case MachineAppPath: return L"本机注册的应用路径";
    }
    return L"手动选择";
}

std::wstring describe(const Launch& a)
{
    const auto field = [](const auto& value) { return value.empty() ? L"（空）" : value.c_str(); };
    return L"来源　" + a.source + L"\n程序　" + field(a.target) + L"\n参数　" + field(a.args) +
           L"\n工作目录　" + field(a.workdir) + L"\n应用 ID　" + field(a.model);
}
}

// A worker returns owned values only. A dialog can run another message loop,
// so check both the action and the pin again after every confirmation.
bool Bar::actionCurrent(uint64_t generation) const
{
    return generation == actionEpoch && !profileBlocked && !stopping && !host.closing() &&
        IsWindowVisible(input) && !IsIconic(input);
}

bool Bar::toolAllowed(uint64_t generation) const
{
    return actionCurrent(generation) && !adding && !presenting && !launcherPanel.visible() &&
        !IsWindowVisible(menu.window) && !settingsCenter.visible();
}

void Bar::cancelActions()
{
    movePins.cancel();
    ++actionEpoch;
    cancelTool = true;
    organizer.cancel();
    pending.reset();
    cancelEffects();
    if (tool.valid()) dialog = false;
    menu.close();
    if (launcherPanel.visible()) launcherPanel.close();
}

void Bar::runTool(std::function<ToolReply()> task)
{
    if (tool.valid() || !toolAllowed(actionEpoch)) return;
    toolEpoch = ++actionEpoch;
    cancelTool = false;
    dialog = true;
    try {
        tool = std::async(std::launch::async, [task = std::move(task)]() -> ToolReply {
            if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return {};
            struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
            return task();
        });
    } catch (...) {
        dialog = false;
        notice(L"无法开始检查，请重试");
    }
}

void Bar::finishTool()
{
    if (tool.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const auto expected = toolEpoch;
    if (expected == actionEpoch) dialog = false;
    ToolReply reply;
    try { reply = tool.get(); } catch (...) {}
    if (!toolAllowed(expected)) return;
    if (reply) reply(*this);
    else notice(L"无法完成检查，原设置未更改");
}

void Bar::repairPin(uint64_t id, std::wstring source)
{
    observeBinding(input, BindingOutcome::Selected);
    if (!pins.contains(id) || !toolAllowed(actionEpoch)) return;
    observeBinding(input, BindingOutcome::Checking);
    const auto before = pins.at(id);
    notice(L"正在检查绑定 · Esc 取消");
    runTool([id, before, source = std::move(source), cancel = &cancelTool]() -> ToolReply {
        if (!source.empty()) {
            const auto candidate = resolveLaunch(source);
            if (!candidate) return [](Bar& b) { b.notice(L"无法核对目标，请选择有效的本地程序或快捷方式"); };
            return [=](Bar& b) { b.reviewRepair(id, before, *candidate, L"手动选择"); };
        }
        const auto report = inspectPin(before, *cancel);
        if (report.status == repair::Status::Review && report.candidates.size() == 1) {
            return [id, before, item = report.candidates.front()](Bar& b) {
                b.reviewRepair(id, before, item.binding, evidenceText(item.evidence),
                               item.evidence == repair::Evidence::CachedShortcut);
            };
        }
        return [id, before, status = report.status](Bar& b) {
            if (!b.pins.contains(id) || !exact(before, b.pins.at(id))) return;
            using enum repair::Status;
            if (status == Intact) { b.notice(L"启动绑定有效，无需修复"); return; }
            const auto reason = status == Ambiguous ? L"存在多个候选或共享宿主。" :
                status == Denied ? L"访问被拒绝。" :
                status == Incomplete ? L"缺少完整的快捷方式证据或检查未完成。" : L"未找到有效目标。";
            const auto question = std::wstring(reason) +
                L"\n\n选择“是”手动选择程序或快捷方式，“否”重试，“取消”保留原绑定。也可在菜单中取消固定。";
            const auto serial = b.actionEpoch;
            observeBinding(b.input, BindingOutcome::Choosing);
            b.dialog = true;
            const auto answer = MessageBoxW(b.input, question.c_str(), L"琉境 · 检查绑定",
                MB_YESNOCANCEL | MB_DEFBUTTON3 | MB_ICONWARNING | MB_TOPMOST);
            std::wstring file;
            if (answer == IDYES && b.toolAllowed(serial)) file = pickProgram(b.input);
            b.dialog = false;
            if (b.toolAllowed(serial) && (answer == IDNO || !file.empty()))
                b.repairPin(id, std::move(file));
        };
    });
}

void Bar::reviewRepair(uint64_t id, const Launch& before, const Launch& after, const wchar_t* evidence,
                       bool verifyCatalog)
{
    if (!pins.contains(id) || !exact(before, pins.at(id))) return;
    if (const auto builtin = catalog.builtin(after); builtin && pinned(builtin)) {
        notice(L"该程序已固定"); return;
    }
    for (const auto& [other, pin] : pins)
        if (other != id && (sameLaunch(pin, after) || identity::same(pin.source, after.source))) {
            notice(L"该程序或快捷方式已固定"); return;
        }
    const auto serial = actionEpoch;
    const auto text = L"替换「" + before.label + L"」的启动绑定？位置不变，不会启动应用。\n\n原绑定\n" +
        describe(before) + L"\n\n新绑定（" + evidence + L"）\n" + describe(after);
    dialog = true;
    observeBinding(input, BindingOutcome::Reviewing);
    const bool accepted = reviewBinding(input, text, L"琉境 · 修复启动绑定");
    dialog = false;
    if (!toolAllowed(serial)) return;
    if (!accepted) { observeBinding(input, BindingOutcome::Cancelled); return; }
    runTool([id, before, after, verifyCatalog, cancel = &cancelTool]() -> ToolReply {
        bool unique = true;
        if (verifyCatalog) {
            const auto check = inspectPin(before, *cancel);
            unique = check.status == repair::Status::Review && check.candidates.size() == 1 &&
                     check.candidates.front().evidence == repair::Evidence::CachedShortcut &&
                     exact(check.candidates.front().binding, after);
        }
        const auto current = after.target.empty() ? packagedLaunch(after.source) : resolveLaunch(after.source);
        if (!unique || !current || !exact(*current, after))
            return [](Bar& b) {
                b.notice(L"确认后目标已变化，未替换绑定");
                observeBinding(b.input, BindingOutcome::Stale);
            };
        return [id, before, after](Bar& b) {
            VgDockPin from{}, to{};
            if (b.pins.contains(id) && exact(before, b.pins.at(id)) &&
                packPin(id, before, from) && packPin(id, after, to) && b.host.repair(from, to))
                b.adding = id;
            else b.notice(L"固定项已变化或无法保存，请重新检查");
        };
    });
}

std::wstring Bar::iconKey(uint64_t id) const
{
    if (!pinned(id)) return {};
    if (id >= 1 && id <= 8) return launcher::builtin(id);
    const auto found = pins.find(id);
    return found == pins.end() ? std::wstring{} : found->second.source;
}

void Bar::commitIcon(IconPack next)
{
    if (!launcherPanel.pack().commitOverrides(std::move(next))) {
        notice(L"图标配置冲突或不可写 · 保留原设置，请重启后重试");
        return;
    }
    refreshIcons();
    notice(L"图标已更新");
}

void Bar::editIcon(uint64_t id, Action action)
{
    if (!toolAllowed(actionEpoch) || tool.valid()) return;
    auto next = launcherPanel.pack();
    if (action == Action::UndoIcon) {
        if (next.undo()) commitIcon(std::move(next));
        return;
    }
    const auto source = iconKey(id);
    if (source.empty()) return;
    if (action == Action::RestoreIcon) {
        if (next.restore(source)) commitIcon(std::move(next));
        return;
    }
    const auto generation = actionEpoch;
    dialog = true;
    auto file = pickProgram(input, true);
    dialog = false;
    if (!toolAllowed(generation) || file.empty() || source != iconKey(id)) return;
    const auto tile = std::find_if(art.tiles.begin(), art.tiles.end(), [id](const Tile& t) { return t.app == id; });
    if (tile == art.tiles.end()) return;
    runTool([id, source, label = tile->label, file = std::move(file), next = std::move(next)]() -> ToolReply {
        auto preview = next.preview(source, file, 96);
        if (!preview) return [](Bar& b) { b.notice(L"请选择有效的本地 PNG · 最大 1024 × 1024 和 2 MiB"); };
        return [id, source, label, draft = std::move(*preview), version = next.version()](Bar& b) {
            if (b.iconKey(id) != source || b.launcherPanel.pack().version() != version) return;
            const auto& image = draft.image();
            Gdiplus::Bitmap bitmap(image.width, image.height, image.width * 4, PixelFormat32bppPARGB,
                                   const_cast<BYTE*>(image.Data()));
            HICON icon{};
            if (bitmap.GetHICON(&icon) != Gdiplus::Ok || !icon) { b.notice(L"无法生成图标预览"); return; }
            const auto serial = b.actionEpoch;
            b.dialog = true;
            const bool agreed = confirmIcon(b.input, icon, label, draft.path());
            b.dialog = false;
            DestroyIcon(icon);
            if (!agreed || !b.toolAllowed(serial) || b.iconKey(id) != source) return;
            b.runTool([id, source, draft, pack = b.launcherPanel.pack()]() mutable -> ToolReply {
                if (!pack.apply(source, draft))
                    return [](Bar& bar) { bar.notice(L"图片已变化，请重新选择"); };
                return [id, source, pack = std::move(pack)](Bar& bar) mutable {
                    if (bar.iconKey(id) == source) bar.commitIcon(std::move(pack));
                };
            });
        };
    });
}
} // namespace vitra::dock
