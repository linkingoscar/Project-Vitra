#pragma once

#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propkey.h>
#include <wrl/client.h>
#include <filesystem>
#include <string>
#include <stdexcept>

namespace dock_fixture {
inline void shortcut(const std::filesystem::path& source, const std::filesystem::path& directory,
                     const std::wstring& target, const std::wstring& args, bool elevated = false)
{
    using Microsoft::WRL::ComPtr;
    const auto require = [](bool ok, const char* message) {
        if (!ok) throw std::runtime_error(message);
    };
    ComPtr<IShellLinkW> link;
    require(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(link.GetAddressOf()))) &&
            SUCCEEDED(link->SetPath(target.c_str())) && SUCCEEDED(link->SetArguments(args.c_str())) &&
            SUCCEEDED(link->SetWorkingDirectory(directory.c_str())), "cannot set link fields");
    ComPtr<IPropertyStore> store;
    PROPVARIANT model{};
    wchar_t name[] = L"Vitra.Launch.Fixture";
    model.vt = VT_LPWSTR;
    model.pwszVal = name;
    require(SUCCEEDED(link.As(&store)) && SUCCEEDED(store->SetValue(PKEY_AppUserModel_ID, model)),
            "cannot set shortcut app ID");
    if (elevated) {
        ComPtr<IShellLinkDataList> data;
        DWORD flags{};
        require(SUCCEEDED(link.As(&data)) && SUCCEEDED(data->GetFlags(&flags)) &&
                SUCCEEDED(data->SetFlags(flags | SLDF_RUNAS_USER)), "cannot mark link for elevation");
    }
    ComPtr<IPersistFile> file;
    require(SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Save(source.c_str(), TRUE)), "cannot save link");
}
} // namespace dock_fixture
