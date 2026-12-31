#include "desktop_prompt.h"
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

bool vitra::scriptedDockMotion(HWND) { return false; }
bool vitra::scriptedFullscreen(HWND) { return false; }
void vitra::observeDockFrame(HWND, bool) {}
void vitra::observeDock(HWND, uint64_t, uint32_t, bool, uint64_t) {}
void vitra::observeMaterial(HWND, float) {}
void vitra::observeStyle(HWND, uint32_t) {}
void vitra::observeSavedVisibility(HWND, uint32_t) {}

bool vitra::dockPointer(HWND, POINT& point)
{
    return GetCursorPos(&point) != FALSE;
}

std::wstring vitra::pickProgram(HWND input)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOpenDialog> picker;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(picker.GetAddressOf())))) {
        return {};
    }
    const COMDLG_FILTERSPEC filter{L"程序和快捷方式", L"*.exe;*.lnk"};
    picker->SetTitle(L"选择要固定到 Vitra Dock 的应用");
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
    return MessageBoxW(input, review.c_str(), L"固定到 Vitra Dock",
                       MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION | MB_TOPMOST) == IDYES;
}

bool vitra::confirmCapture(HWND input)
{
    wchar_t name[64]{};
    GetClassNameW(input, name, ARRAYSIZE(name));
    if (lstrcmpW(name, L"VitraDockPanel") == 0)
        return MessageBoxW(input,
            L"允许 Vitra Dock 采集主显示器，为玻璃应用栏实时取景吗？\n\n"
            L"范围包括整个主屏幕，可能包含其他应用中的敏感内容。画面只在本机内存中短暂保留，不保存、不上传。"
            L"Windows 可能显示采集边框。\n\n"
            L"选“否”仍可在纯色 Dock 启动和切换应用。选“是”后可从右侧 V 菜单选择“纯色 · 停止采集”。",
            L"Vitra Dock", MB_YESNO | MB_DEFBUTTON2 | MB_ICONINFORMATION | MB_TOPMOST) == IDYES;
    return MessageBoxW(input,
        L"允许 Vitra 采集主显示器，为悬浮玻璃实时取景吗？\n\n"
        L"采集范围是整个主屏幕，可能包含其他应用中的敏感内容。画面仅在本机显存中短暂保留，不保存、不上传。"
        L"Windows 可能显示采集边框。\n\n"
        L"选“是”开始本次采集，选“否”保留纯色面板。\n"
        L"拖动移动，滚轮缩放，双击切换清透和磨砂。右键或点击暂停即可停采，Esc 退出。",
        L"Vitra Glass", MB_YESNO | MB_DEFBUTTON2 | MB_ICONINFORMATION | MB_TOPMOST) == IDYES;
}
