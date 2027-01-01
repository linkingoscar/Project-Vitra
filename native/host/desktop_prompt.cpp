#include "desktop_prompt.h"
#include "display_probe.h"
#include <commctrl.h>
#include <cstring>
#include "vitra_glass.h"
#include <shobjidl.h>
#include <wrl/client.h>

extern "C" uint32_t __cdecl vg_confirm_recovery(uint32_t dock)
{
    if (dock > 1) return 0;
    return MessageBoxW(nullptr,
        L"琉境已进入安全模式。当前未启动图形引擎，也未采集桌面。\n\n"
        L"是否以纯色模式启动？将优先读取有效配置或备份，保留原有文件。选择“否”退出。",
        dock ? L"琉境 Dock · 安全恢复" : L"琉境 Glass · 安全恢复",
        MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING | MB_SETFOREGROUND) == IDYES;
}

std::vector<std::wstring> vitra::scriptedPrograms() { return {}; }
vitra::dock::Displays::Screens vitra::scriptedDisplays() { return nullptr; }
int vitra::desktopRuntime() { return 2; }
vitra::dock::Tray::Notify vitra::scriptedTray() { return nullptr; }
void vitra::scriptedDisplayPanel(HWND) {}
LONG vitra::scriptedReceipt(HWND, LONG request) { return request; }
void vitra::observePresentation(HWND, UINT_PTR, bool, bool, LONG, LONG, unsigned, unsigned, unsigned) {}
void vitra::observeStaleFrame(HWND, UINT_PTR) {}
void vitra::observeActivation(HWND, ActivationResult) {}
bool vitra::scriptedDockMotion(HWND) { return false; }
bool vitra::scriptedFullscreen(HWND) { return false; }
bool vitra::scriptedMaximized(HWND) { return false; }
void vitra::observeDockFrame(HWND, bool) {}
void vitra::observeDock(HWND, uint64_t, uint32_t, bool, uint64_t) {}
void vitra::observePreview(HWND, PreviewStep, INT_PTR) {}
void vitra::observeBinding(HWND, BindingOutcome) {}
void vitra::observeMaterial(HWND, float) {}
void vitra::observeStyle(HWND, uint32_t) {}
void vitra::observeSavedVisibility(HWND, uint32_t) {}

bool vitra::dockPointer(HWND, POINT& point)
{
    return GetCursorPos(&point) != FALSE;
}

std::wstring vitra::pickProgram(HWND input, bool icon)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOpenDialog> picker;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(picker.GetAddressOf())))) {
        return {};
    }
    const COMDLG_FILTERSPEC filter = icon ? COMDLG_FILTERSPEC{L"PNG 图标", L"*.png"} :
                                          COMDLG_FILTERSPEC{L"程序和快捷方式", L"*.exe;*.lnk"};
    picker->SetTitle(icon ? L"选择本地 PNG 图标" : L"选择要固定到 Vitra Dock 的应用");
    if (FAILED(picker->SetFileTypes(1, &filter)) ||
        FAILED(picker->SetOptions(FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST |
                                  FOS_NODEREFERENCELINKS | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT))) {
        return {};
    }
    const auto hr = picker->Show(input);
    if (FAILED(hr)) return {};
    ComPtr<IShellItem> item;
    PWSTR path{};
    if (SUCCEEDED(picker->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        const std::wstring source(path);
        CoTaskMemFree(path);
        return source;
    }
    return {};
}

bool vitra::confirmPin(HWND input, const std::wstring& review)
{
    return reviewBinding(input, review, L"固定到 Vitra Dock");
}

// Some native-only consumers run without a v6 activation context.
static HRESULT showDialog(const TASKDIALOGCONFIG& dialog, int& result)
{
    const auto module = LoadLibraryExW(L"comctl32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) return E_NOTIMPL;
    const auto address = GetProcAddress(module, "TaskDialogIndirect");
    decltype(&TaskDialogIndirect) show{};
    static_assert(sizeof(show) == sizeof(address));
    std::memcpy(&show, &address, sizeof(show));
    const HRESULT hr = show ? show(&dialog, &result, nullptr, nullptr) : E_NOTIMPL;
    FreeLibrary(module);
    return hr;
}

bool vitra::confirmIcon(HWND input, HICON image, const std::wstring& name, const std::wstring& path)
{
    const auto question = L"将此图标用于「" + name + L"」？";
    const auto content = path + L"\n\n只保存图片路径，不更改启动目标。移走图片后将使用备用图标。";
    TASKDIALOGCONFIG dialog{sizeof(dialog)};
    dialog.hwndParent = input;
    dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_USE_HICON_MAIN;
    dialog.dwCommonButtons = TDCBF_YES_BUTTON | TDCBF_NO_BUTTON;
    dialog.hMainIcon = image;
    dialog.pszWindowTitle = L"琉境 · 图标预览";
    dialog.pszMainInstruction = question.c_str();
    dialog.pszContent = content.c_str();
    dialog.nDefaultButton = IDNO;
    int result{};
    return image && SUCCEEDED(showDialog(dialog, result)) && result == IDYES;
}

vitra::CaptureGrant vitra::confirmCapture(HWND input)
{
    wchar_t name[64]{};
    GetClassNameW(input, name, ARRAYSIZE(name));
    if (lstrcmpW(name, L"VitraDockPanel") == 0) {
        MONITORINFOEXW display{};
        display.cbSize = sizeof(display);
        if (!GetMonitorInfoW(MonitorFromWindow(input, MONITOR_DEFAULTTONULL), &display))
            return CaptureGrant::Denied;
        const std::wstring instruction = std::wstring(L"允许实时玻璃采集这块屏幕吗？  ") + display.szDevice;
        const TASKDIALOG_BUTTON choices[]{
            {IDNO, L"保持纯色\n不采集，仍可启动和切换应用"},
            {IDYES, L"仅允许一次\n隐藏或中断后需重新授权"},
            {101, L"本次运行允许唤回时恢复\n自动隐藏或避让最大化窗口时停采，唤回后恢复"},
            {102, L"本次运行允许唤回、退出全屏和设备恢复后继续\n包括上面的唤回策略，显卡异常时还会尝试重建一次"}};
        TASKDIALOGCONFIG dialog{sizeof(dialog)};
        dialog.hwndParent = input;
        dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_USE_COMMAND_LINKS | TDF_POSITION_RELATIVE_TO_WINDOW;
        dialog.pszWindowTitle = L"琉境 Dock · 桌面采集";
        dialog.pszMainInstruction = instruction.c_str();
        dialog.pszContent = L"采集范围为整个显示器，可能包含敏感内容。画面仅在本机内存中短暂保留，不保存、不上传。Windows 可能显示采集边框。\n\n"
            L"按 3 停止采集并撤销授权。锁屏、休眠、切换显示器、演示模式或退出后需重新授权。";
        dialog.cButtons = ARRAYSIZE(choices);
        dialog.pButtons = choices;
        dialog.nDefaultButton = IDNO;
        int result{};
        const HRESULT hr = showDialog(dialog, result);
        if (FAILED(hr)) {
            if (!IsWindow(input) || hr != E_NOTIMPL) return CaptureGrant::Denied;
            const auto once = instruction + L"\n\n" + dialog.pszContent + L"\n\n仅允许一次采集吗？";
            return MessageBoxW(input, once.c_str(), dialog.pszWindowTitle,
                               MB_YESNO | MB_DEFBUTTON2 | MB_ICONINFORMATION | MB_TOPMOST) == IDYES ?
                CaptureGrant::Once : CaptureGrant::Denied;
        }
        if (result == 102) return CaptureGrant::Session;
        if (result == 101) return CaptureGrant::Reveal;
        return result == IDYES ? CaptureGrant::Once : CaptureGrant::Denied;
    }
    return MessageBoxW(input,
        L"允许 Vitra 采集主显示器，为悬浮玻璃实时取景吗？\n\n"
        L"采集范围是整个主屏幕，可能包含其他应用中的敏感内容。画面仅在本机显存中短暂保留，不保存、不上传。"
        L"Windows 可能显示采集边框。\n\n"
        L"选“是”开始本次采集，选“否”保留纯色面板。\n"
        L"拖动移动，滚轮缩放，双击切换清透和磨砂。右键或点击暂停即可停采，Esc 退出。",
        L"Vitra Glass", MB_YESNO | MB_DEFBUTTON2 | MB_ICONINFORMATION | MB_TOPMOST) == IDYES
        ? CaptureGrant::Once : CaptureGrant::Denied;
}
