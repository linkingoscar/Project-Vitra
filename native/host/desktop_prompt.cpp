#include "desktop_prompt.h"

bool vitra::confirmCapture(HWND input)
{
    return MessageBoxW(input,
        L"允许 Vitra 采集主显示器，为悬浮玻璃实时取景吗？\n\n"
        L"采集范围是整个主屏幕，可能包含其他应用中的敏感内容。画面仅在本机显存中短暂保留，不保存、不上传。"
        L"Windows 可能显示采集边框。\n\n"
        L"选“是”开始本次采集，选“否”保留纯色面板。\n"
        L"拖动移动，滚轮缩放，双击切换清透和磨砂。右键或点击暂停即可停采，Esc 退出。",
        L"Vitra Glass", MB_YESNO | MB_DEFBUTTON2 | MB_ICONINFORMATION | MB_TOPMOST) == IDYES;
}
