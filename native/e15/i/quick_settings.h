#pragma once
#include "../u/experience.h"
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <netlistmgr.h>
#include <shellapi.h>
#include <wrl/client.h>
#include <cmath>

namespace vitra::e15 {

// Owned by the host STA. Projections contain an opaque, ephemeral generation,
// never the endpoint path. No control writes are made while sampling status.
class QuickSettings {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<IMMDeviceEnumerator> devices;
    Ptr<INetworkListManager> networks;
    std::wstring current, sound, network, power;
    std::uint64_t sequence{}, token{}, nextAudio{}, nextStatus{};
    bool busy{};
    struct Release { bool& active; ~Release() { active = false; } };

    Ptr<IAudioEndpointVolume> volume(std::wstring& identity)
    {
        if (!devices && FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                CLSCTX_INPROC_SERVER, IID_PPV_ARGS(devices.GetAddressOf())))) return {};
        Ptr<IMMDevice> device;
        if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, device.GetAddressOf()))) {
            devices.Reset();
            return {};
        }
        PWSTR raw{};
        if (FAILED(device->GetId(&raw)) || !raw) return {};
        const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> id(raw, &CoTaskMemFree);
        identity = raw;
        Ptr<IAudioEndpointVolume> result;
        if (identity.empty() || FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL,
                nullptr, reinterpret_cast<void**>(result.GetAddressOf())))) return {};
        return result;
    }

    void sampleAudio()
    {
        std::wstring id;
        const auto audio = volume(id);
        float level{};
        BOOL muted{};
        if (!audio || FAILED(audio->GetMute(&muted)) ||
            FAILED(audio->GetMasterVolumeLevelScalar(&level)) ||
            !(level >= 0.f && level <= 1.f)) {
            current.clear();
            sound.clear();
            token = 0;
            return;
        }
        if (current != id) {
            current = std::move(id);
            do { token = ++sequence; } while (!token);
        }
        sound = muted ? L"已静音" : L"音量 " + std::to_wstring(std::lround(level * 100.f)) + L"%";
    }

    std::wstring connectivity()
    {
        if (!networks && FAILED(CoCreateInstance(__uuidof(NetworkListManager), nullptr, CLSCTX_ALL,
                IID_PPV_ARGS(networks.GetAddressOf())))) return {};
        VARIANT_BOOL internet{}, linked{};
        if (FAILED(networks->get_IsConnectedToInternet(&internet)) ||
            FAILED(networks->get_IsConnected(&linked))) {
            networks.Reset();
            return {};
        }
        return internet ? L"已联网" : linked ? L"本地网络" : L"未连接";
    }

    static std::wstring battery()
    {
        SYSTEM_POWER_STATUS status{};
        if (!GetSystemPowerStatus(&status)) return {};
        std::wstring value;
        if (status.ACLineStatus == 1) value = L"已接电";
        else if (status.ACLineStatus == 0) value = L"电池";
        if (!(status.BatteryFlag & 128) && status.BatteryLifePercent <= 100) {
            if (!value.empty()) value += L" ";
            value += std::to_wstring(status.BatteryLifePercent) + L"%";
        }
        return value;
    }

public:
    void project(u::Snapshot& s)
    {
        if (!busy) {
            busy = true;
            Release release{busy};
            const auto now = GetTickCount64();
            if (now >= nextAudio) {
                nextAudio = now + 1500;
                sampleAudio();
            }
            if (now >= nextStatus) {
                nextStatus = now + 15000;
                power = battery();
                network = connectivity();
            }
        }
        s.sound = sound;
        s.audioEndpoint = token;
        s.power = power;
        s.network = network;
    }

    Result invoke(u::Shortcut what, std::uint64_t endpoint)
    {
        if (busy) return Result::Blocked;
        busy = true;
        Release release{busy};
        using u::Shortcut;
        PCWSTR uri{};
        switch (what) {
        case Shortcut::Network: uri = L"ms-settings:network-status"; break;
        case Shortcut::Sound: uri = L"ms-settings:sound"; break;
        case Shortcut::Power: uri = L"ms-settings:powersleep"; break;
        case Shortcut::Mute: case Shortcut::Quieter: case Shortcut::Louder: break;
        default: return Result::Invalid;
        }
        if (uri) {
            if (endpoint) return Result::Stale;
            return INT_PTR(ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL)) > 32
                ? Result::Accepted : Result::Failed;
        }
        if (!endpoint || endpoint != token) return Result::Stale;
        nextAudio = 0;
        std::wstring id;
        const auto audio = volume(id);
        if (!audio || id != current) {
            current.clear();
            sound.clear();
            token = 0;
            return Result::Stale;
        }
        HRESULT result{};
        if (what == Shortcut::Mute) {
            BOOL muted{};
            result = audio->GetMute(&muted);
            if (SUCCEEDED(result)) result = audio->SetMute(!muted, nullptr);
        } else {
            result = what == Shortcut::Louder ? audio->VolumeStepUp(nullptr)
                                              : audio->VolumeStepDown(nullptr);
        }
        return SUCCEEDED(result) ? Result::Accepted : Result::Failed;
    }
};
} // namespace vitra::e15
