#pragma once

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propkey.h>
#include <wrl/client.h>
#include <string>

namespace dock_fixture {
inline bool setModel(HWND window, std::wstring model)
{
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(store.GetAddressOf()))) || !store)
        return false;
    PROPVARIANT value{};
    if (model.empty()) return SUCCEEDED(store->SetValue(PKEY_AppUserModel_ID, value));
    value.vt = VT_LPWSTR;
    value.pwszVal = model.data(); // Borrow the string only for SetValue.
    if (FAILED(store->SetValue(PKEY_AppUserModel_ID, value))) return false;
    PROPVARIANT read{};
    const bool applied = SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &read)) &&
                         read.vt == VT_LPWSTR && read.pwszVal && model == read.pwszVal;
    PropVariantClear(&read);
    return applied;
}
} // namespace dock_fixture
