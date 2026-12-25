// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WINVER
#define WINVER _WIN32_WINNT
#endif

#include "virtualcable/registry.hpp"

#ifdef _WIN32

// DiInstallDevice expects a Unicode SP_DRVINFO_DATA even though its declaration
// uses the generic structure type. Keep this translation unit Unicode so the
// selected driver's cbSize and text fields match the API's actual contract.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <setupapi.h>
#include <newdev.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwchar>
#include <vector>

namespace element::virtualcable {
namespace {

constexpr wchar_t hardwareId[] = L"Root\\ElementVirtualCable";
constexpr wchar_t rootDeviceId[] = L"ElementVirtualCable";
constexpr GUID mediaClassGuid = { 0x4d36e96c, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };
constexpr GUID audioInterfaceGuid = { 0x6994ad04, 0x93ef, 0x11d0, { 0xa3, 0xcc, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96 } };
constexpr wchar_t cableIdValue[] = L"CableId";
constexpr wchar_t identifierValue[] = L"Identifier";
constexpr wchar_t channelsValue[] = L"Channels";
constexpr wchar_t nameValue[] = L"CableName";

struct DeviceInfoSet
{
    HDEVINFO handle = nullptr;
    ~DeviceInfoSet()
    {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE)
            SetupDiDestroyDeviceInfoList (handle);
    }
};

struct DriverInfoListCleanup
{
    HDEVINFO set = nullptr;
    SP_DEVINFO_DATA* data = nullptr;

    ~DriverInfoListCleanup()
    {
        if (set != nullptr)
            SetupDiDestroyDriverInfoList (set, data, SPDIT_COMPATDRIVER);
    }
};

struct RegisteredDeviceCleanup
{
    HDEVINFO set = nullptr;
    SP_DEVINFO_DATA* data = nullptr;

    ~RegisteredDeviceCleanup()
    {
        if (set != nullptr)
            SetupDiCallClassInstaller (DIF_REMOVE, set, data);
    }

    void release() noexcept { set = nullptr; }
};

std::wstring widen (const std::string& value)
{
    if (value.empty())
        return {};
    const auto count = MultiByteToWideChar (CP_UTF8, 0, value.data(), static_cast<int> (value.size()), nullptr, 0);
    if (count <= 0)
        return {};
    std::wstring result (static_cast<std::size_t> (count), L'\0');
    MultiByteToWideChar (CP_UTF8, 0, value.data(), static_cast<int> (value.size()), result.data(), count);
    return result;
}

std::string narrow (const std::wstring& value)
{
    if (value.empty())
        return {};
    const auto count = WideCharToMultiByte (CP_UTF8, 0, value.data(), static_cast<int> (value.size()), nullptr, 0, nullptr, nullptr);
    if (count <= 0)
        return {};
    std::string result (static_cast<std::size_t> (count), '\0');
    WideCharToMultiByte (CP_UTF8, 0, value.data(), static_cast<int> (value.size()), result.data(), count, nullptr, nullptr);
    return result;
}

void setError (std::string* error, const std::string& message, DWORD code = ERROR_SUCCESS) noexcept
{
    if (error == nullptr)
        return;
    *error = message;
    if (code == ERROR_SUCCESS)
        code = GetLastError();
    if (code == ERROR_SUCCESS)
        return;

    char text[512] = {};
    const auto length = FormatMessageA (FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr,
                                        code,
                                        0,
                                        text,
                                        static_cast<DWORD> (std::size (text)),
                                        nullptr);
    *error += " (Windows error " + std::to_string (code) + ")";
    if (length > 0)
    {
        std::string detail (text, length);
        while (! detail.empty() && (detail.back() == '\r' || detail.back() == '\n' || detail.back() == ' '))
            detail.pop_back();
        *error += ": " + detail;
    }
}

bool installCableDriver (HDEVINFO devices,
                         SP_DEVINFO_DATA& data,
                         const std::wstring& inf,
                         std::string* error) noexcept
{
    // Stage the package without applying it to other devices which share the
    // same hardware ID. DiInstallDevice then assigns it only to this devnode.
    if (! SetupCopyOEMInfW (inf.c_str(), nullptr, SPOST_PATH, 0, nullptr, 0, nullptr, nullptr))
    {
        setError (error, "Unable to add the WASAPI driver to the Windows driver store");
        return false;
    }

    SP_DEVINSTALL_PARAMS_W parameters {};
    parameters.cbSize = sizeof (parameters);
    if (! SetupDiGetDeviceInstallParamsW (devices, &data, &parameters))
    {
        setError (error, "Unable to read the virtual cable driver installation settings");
        return false;
    }
    if (inf.size() >= std::size (parameters.DriverPath)
        || wcscpy_s (parameters.DriverPath, inf.c_str()) != 0)
    {
        setError (error, "The virtual cable driver path is too long", ERROR_FILENAME_EXCED_RANGE);
        return false;
    }
    parameters.Flags |= DI_ENUMSINGLEINF;
    if (! SetupDiSetSelectedDevice (devices, &data)
        || ! SetupDiSetDeviceInstallParamsW (devices, &data, &parameters)
        || ! SetupDiBuildDriverInfoList (devices, &data, SPDIT_COMPATDRIVER))
    {
        setError (error, "Unable to locate the WASAPI driver for the virtual cable");
        return false;
    }

    DriverInfoListCleanup driverList { devices, &data };
    SP_DRVINFO_DATA_W driver {};
    driver.cbSize = sizeof (driver);
    if (! SetupDiEnumDriverInfoW (devices, &data, SPDIT_COMPATDRIVER, 0, &driver)
        || ! SetupDiSetSelectedDriverW (devices, &data, &driver))
    {
        setError (error, "Unable to select the WASAPI driver shipped with Element");
        return false;
    }

    BOOL rebootRequired = FALSE;
    if (! DiInstallDevice (nullptr, devices, &data, &driver, 0, &rebootRequired))
    {
        setError (error,
                  "Unable to install the WASAPI driver. Build ElementVirtualCable.sys and sign ElementVirtualCable.cat before creating cables");
        return false;
    }
    return true;
}

class ComScope
{
public:
    ComScope() noexcept
        : result (CoInitializeEx (nullptr, COINIT_APARTMENTTHREADED)),
          uninitialize (SUCCEEDED (result))
    {
        // The host may already have initialized this thread with another model.
        if (result == RPC_E_CHANGED_MODE)
            result = S_OK;
    }

    ~ComScope()
    {
        if (uninitialize)
            CoUninitialize();
    }

    HRESULT status() const noexcept { return result; }

private:
    HRESULT result;
    bool uninitialize = false;
};

const PROPERTYKEY endpointControllerPathProperty = {
    { 0xb3f8fa53, 0x0004, 0x438e, { 0x90, 0x03, 0x51, 0xa4, 0x6e, 0x13, 0x9b, 0xfc } },
    2
};
const PROPERTYKEY endpointPathProperty = {
    { 0x233164c8, 0x1b2c, 0x4c7d, { 0xbc, 0x68, 0xb6, 0x71, 0x68, 0x7a, 0x25, 0x67 } },
    1
};

std::wstring readStringProperty (IPropertyStore* properties, const PROPERTYKEY& key)
{
    PROPVARIANT value;
    PropVariantInit (&value);
    std::wstring result;
    if (SUCCEEDED (properties->GetValue (key, &value)) && value.vt == VT_LPWSTR && value.pwszVal != nullptr)
        result = value.pwszVal;
    PropVariantClear (&value);
    return result;
}

constexpr wchar_t endpointDeviceDescriptionValue[] = L"{a45c254e-df1c-4efd-8020-67d146a850e0},2";
constexpr wchar_t endpointFriendlyNameValue[] = L"{a45c254e-df1c-4efd-8020-67d146a850e0},14";

struct RegistryKey
{
    HKEY handle = nullptr;
    ~RegistryKey()
    {
        if (handle != nullptr)
            RegCloseKey (handle);
    }
};

DWORD openEndpointProperties (IMMDevice* device, EDataFlow flow, REGSAM access, RegistryKey& key)
{
    wchar_t* rawId = nullptr;
    if (FAILED (device->GetId (&rawId)) || rawId == nullptr)
        return ERROR_NOT_FOUND;
    const std::wstring id (rawId);
    CoTaskMemFree (rawId);
    const auto begin = id.rfind (L'{');
    const auto end = id.rfind (L'}');
    if (begin == std::wstring::npos || end == std::wstring::npos || end <= begin)
        return ERROR_NOT_FOUND;

    const auto path = std::wstring (L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\")
                      + (flow == eRender ? L"Render\\" : L"Capture\\")
                      + id.substr (begin, end - begin + 1) + L"\\Properties";
    return RegOpenKeyExW (HKEY_LOCAL_MACHINE, path.c_str(), 0, access, &key.handle);
}

void makeLowercase (std::wstring& text)
{
    if (! text.empty())
        CharLowerBuffW (text.data(), static_cast<DWORD> (text.size()));
}

bool processMmDeviceEndpoints (const std::wstring& instanceId,
                               const std::wstring& name,
                               bool updateNames,
                               std::string* error) noexcept
{
    ComScope com;
    if (FAILED (com.status()))
    {
        setError (error, "Unable to initialize the Windows audio endpoint service", static_cast<DWORD> (com.status()));
        return false;
    }

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    auto result = CoCreateInstance (__uuidof (MMDeviceEnumerator),
                                    nullptr,
                                    CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS (enumerator.GetAddressOf()));
    if (FAILED (result))
    {
        setError (error, "Unable to access the Windows audio endpoint service", static_cast<DWORD> (result));
        return false;
    }

    const auto expectedController = L"{1}." + instanceId;
    auto expectedPath = instanceId;
    std::replace (expectedPath.begin(), expectedPath.end(), L'\\', L'#');
    makeLowercase (expectedPath);

    for (int attempt = 0; attempt < (updateNames ? 40 : 1); ++attempt)
    {
        bool renderNamed = false;
        bool captureNamed = false;
        Microsoft::WRL::ComPtr<IMMDeviceCollection> devices;
        result = enumerator->EnumAudioEndpoints (eAll, DEVICE_STATEMASK_ALL, devices.GetAddressOf());
        if (FAILED (result))
        {
            setError (error, "Unable to enumerate the virtual cable WASAPI endpoints", static_cast<DWORD> (result));
            return false;
        }

        UINT count = 0;
        if (FAILED (devices->GetCount (&count)))
            count = 0;
        for (UINT index = 0; index < count; ++index)
        {
            Microsoft::WRL::ComPtr<IMMDevice> device;
            if (FAILED (devices->Item (index, device.GetAddressOf())))
                continue;
            Microsoft::WRL::ComPtr<IPropertyStore> properties;
            if (FAILED (device->OpenPropertyStore (STGM_READ, properties.GetAddressOf())))
                continue;

            const auto controller = readStringProperty (properties.Get(), endpointControllerPathProperty);
            auto path = readStringProperty (properties.Get(), endpointPathProperty);
            makeLowercase (path);
            const bool matchesController = CompareStringOrdinal (controller.c_str(),
                                                                  -1,
                                                                  expectedController.c_str(),
                                                                  -1,
                                                                  TRUE) == CSTR_EQUAL;
            if (! matchesController && path.find (expectedPath + L"#") == std::wstring::npos)
                continue;

            Microsoft::WRL::ComPtr<IMMEndpoint> endpoint;
            EDataFlow flow = eAll;
            if (FAILED (device->QueryInterface (IID_PPV_ARGS (endpoint.GetAddressOf())))
                || FAILED (endpoint->GetDataFlow (&flow)))
                continue;

            RegistryKey endpointKey;
            const auto access = updateNames ? KEY_SET_VALUE : KEY_QUERY_VALUE;
            auto registryResult = openEndpointProperties (device.Get(), flow, access, endpointKey);
            if (registryResult != ERROR_SUCCESS)
            {
                if (updateNames)
                {
                    setError (error, "Unable to open a WASAPI endpoint name", registryResult);
                    return false;
                }
                continue;
            }

            const auto description = cableEndpointDescription (name, flow == eRender);
            if (updateNames)
            {
                const auto writeString = [key = endpointKey.handle] (const wchar_t* valueName, const std::wstring& value) {
                    return RegSetValueExW (key,
                                           valueName,
                                           0,
                                           REG_SZ,
                                           reinterpret_cast<const BYTE*> (value.c_str()),
                                           static_cast<DWORD> ((value.size() + 1) * sizeof (wchar_t)));
                };
                registryResult = writeString (endpointDeviceDescriptionValue, description);
                if (registryResult == ERROR_SUCCESS)
                    registryResult = writeString (endpointFriendlyNameValue, name);
                if (registryResult != ERROR_SUCCESS)
                {
                    setError (error, "Unable to name a WASAPI endpoint", registryResult);
                    return false;
                }
            }
            else
            {
                const auto currentName = readStringProperty (properties.Get(), PKEY_Device_FriendlyName);
                const auto expectedName = description + L" (" + name + L")";
                if (CompareStringOrdinal (currentName.c_str(), -1, expectedName.c_str(), -1, FALSE) != CSTR_EQUAL)
                    continue;
            }

            renderNamed = renderNamed || flow == eRender;
            captureNamed = captureNamed || flow == eCapture;
        }

        if (renderNamed && captureNamed)
            return true;
        if (updateNames)
            Sleep (250); // AudioEndpointBuilder creates MMDevices asynchronously after PnP installation.
    }

    if (updateNames)
        setError (error, "Windows did not create both WASAPI endpoints for the virtual cable", ERROR_NOT_FOUND);
    return false;
}

bool hasCableHardwareId (HDEVINFO set, SP_DEVINFO_DATA& data) noexcept
{
    std::vector<wchar_t> ids (512, L'\0');
    DWORD required = 0;
    DWORD type = 0;
    if (! SetupDiGetDeviceRegistryPropertyW (set,
                                             &data,
                                             SPDRP_HARDWAREID,
                                             &type,
                                             reinterpret_cast<PBYTE> (ids.data()),
                                             static_cast<DWORD> (ids.size() * sizeof (wchar_t)),
                                             &required))
        return false;

    for (const wchar_t* current = ids.data(); current != nullptr && *current != L'\0'; current += std::wcslen (current) + 1)
        if (CompareStringOrdinal (current, -1, hardwareId, -1, TRUE) == CSTR_EQUAL)
            return true;
    return false;
}

HKEY openCableParameters (HDEVINFO set, SP_DEVINFO_DATA& data) noexcept
{
    return SetupDiOpenDevRegKey (set, &data, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_QUERY_VALUE);
}

std::wstring readDeviceString (HDEVINFO set, SP_DEVINFO_DATA& data, const wchar_t* valueName) noexcept
{
    HKEY key = openCableParameters (set, data);
    if (key == INVALID_HANDLE_VALUE)
        return {};
    wchar_t value[512] = {};
    DWORD size = sizeof (value);
    DWORD type = 0;
    const auto result = RegQueryValueExW (key, valueName, nullptr, &type, reinterpret_cast<BYTE*> (value), &size);
    RegCloseKey (key);
    return result == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) ? std::wstring (value) : std::wstring();
}

std::uint32_t readDeviceChannels (HDEVINFO set, SP_DEVINFO_DATA& data) noexcept
{
    HKEY key = openCableParameters (set, data);
    if (key == INVALID_HANDLE_VALUE)
        return 0;
    DWORD value = 0;
    DWORD size = sizeof (value);
    DWORD type = 0;
    const auto result = RegQueryValueExW (key, channelsValue, nullptr, &type, reinterpret_cast<BYTE*> (&value), &size);
    RegCloseKey (key);
    return result == ERROR_SUCCESS && type == REG_DWORD ? static_cast<std::uint32_t> (value) : 0;
}

bool findCable (HDEVINFO set, const GUID& classId, SP_DEVINFO_DATA* found = nullptr) noexcept
{
    const auto wanted = widen (guidToString (classId));
    for (DWORD index = 0;; ++index)
    {
        SP_DEVINFO_DATA data {};
        data.cbSize = sizeof (data);
        if (! SetupDiEnumDeviceInfo (set, index, &data))
            return false;
        if (! hasCableHardwareId (set, data))
            continue;
        const auto id = readDeviceString (set, data, cableIdValue);
        if (CompareStringOrdinal (id.c_str(), -1, wanted.c_str(), -1, TRUE) != CSTR_EQUAL)
            continue;
        if (found != nullptr)
            *found = data;
        return true;
    }
}

bool removeUnconfiguredCables (std::string* error) noexcept
{
    DeviceInfoSet devices;
    devices.handle = SetupDiGetClassDevsW (&mediaClassGuid, nullptr, nullptr, DIGCF_PRESENT);
    if (devices.handle == INVALID_HANDLE_VALUE)
    {
        setError (error, "Unable to enumerate incomplete virtual cable devices");
        return false;
    }

    for (DWORD index = 0;; ++index)
    {
        SP_DEVINFO_DATA data {};
        data.cbSize = sizeof (data);
        if (! SetupDiEnumDeviceInfo (devices.handle, index, &data))
            break;
        if (! hasCableHardwareId (devices.handle, data))
            continue;
        if (! readDeviceString (devices.handle, data, cableIdValue).empty()
            && ! readDeviceString (devices.handle, data, nameValue).empty())
            continue;
        if (! SetupDiCallClassInstaller (DIF_REMOVE, devices.handle, &data))
        {
            setError (error, "Unable to remove an incomplete virtual cable device");
            return false;
        }
    }
    return true;
}

bool writeCableParameters (HDEVINFO set, SP_DEVINFO_DATA& data, const CableConfiguration& configuration, std::string* error) noexcept
{
    HKEY key = SetupDiCreateDevRegKeyW (set, &data, DICS_FLAG_GLOBAL, 0, DIREG_DEV, nullptr, nullptr);
    if (key == INVALID_HANDLE_VALUE)
    {
        setError (error, "Unable to create the virtual cable device parameters");
        return false;
    }

    const auto id = widen (guidToString (configuration.classId));
    const auto identifier = widen (configuration.identifier.empty() ? guidToString (configuration.classId) : configuration.identifier);
    const auto channels = static_cast<DWORD> (configuration.channels);
    const auto writeString = [key] (const wchar_t* name, const std::wstring& value) {
        return RegSetValueExW (key,
                               name,
                               0,
                               REG_SZ,
                               reinterpret_cast<const BYTE*> (value.c_str()),
                               static_cast<DWORD> ((value.size() + 1) * sizeof (wchar_t))) == ERROR_SUCCESS;
    };
    const auto ok = writeString (cableIdValue, id)
                    && writeString (identifierValue, identifier)
                    && writeString (nameValue, configuration.name)
                    && RegSetValueExW (key, channelsValue, 0, REG_DWORD, reinterpret_cast<const BYTE*> (&channels), sizeof (channels)) == ERROR_SUCCESS;
    RegCloseKey (key);
    if (! ok)
        setError (error, "Unable to save the virtual cable device parameters");
    return ok;
}

bool renameAudioEndpoints (HDEVINFO set, SP_DEVINFO_DATA& data, const std::wstring& name, std::string* error) noexcept
{
    wchar_t instanceId[512] = {};
    if (! SetupDiGetDeviceInstanceIdW (set, &data, instanceId, static_cast<DWORD> (std::size (instanceId)), nullptr))
    {
        setError (error, "Unable to read the virtual cable instance identifier");
        return false;
    }

    DeviceInfoSet interfaces;
    interfaces.handle = SetupDiGetClassDevsW (&audioInterfaceGuid,
                                               instanceId,
                                               nullptr,
                                               DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
    if (interfaces.handle == INVALID_HANDLE_VALUE)
    {
        setError (error, "Unable to enumerate the virtual cable WASAPI endpoints");
        return false;
    }

    for (DWORD index = 0;; ++index)
    {
        SP_DEVICE_INTERFACE_DATA interfaceData {};
        interfaceData.cbSize = sizeof (interfaceData);
        if (! SetupDiEnumDeviceInterfaces (interfaces.handle, nullptr, &audioInterfaceGuid, index, &interfaceData))
            break;

        DWORD required = 0;
        SetupDiGetDeviceInterfaceDetailW (interfaces.handle, &interfaceData, nullptr, 0, &required, nullptr);
        if (required == 0)
            continue;
        std::vector<BYTE> storage (required, 0);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*> (storage.data());
        detail->cbSize = sizeof (SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (! SetupDiGetDeviceInterfaceDetailW (interfaces.handle, &interfaceData, detail, required, nullptr, nullptr))
            continue;

        std::wstring path (detail->DevicePath);
        CharLowerBuffW (path.data(), static_cast<DWORD> (path.size()));
        const bool render = path.find (L"wavespeaker") != std::wstring::npos
                            || path.find (L"wavecablerender") != std::wstring::npos;
        const bool capture = path.find (L"wavemicarray1") != std::wstring::npos
                             || path.find (L"wavecablecapture") != std::wstring::npos;
        if (! render && ! capture)
            continue;

        HKEY key = SetupDiOpenDeviceInterfaceRegKey (interfaces.handle, &interfaceData, 0, KEY_SET_VALUE);
        if (key == INVALID_HANDLE_VALUE)
        {
            setError (error, "Unable to open a WASAPI endpoint name");
            return false;
        }
        const auto result = RegSetValueExW (key,
                                            L"FriendlyName",
                                            0,
                                            REG_SZ,
                                            reinterpret_cast<const BYTE*> (name.c_str()),
                                            static_cast<DWORD> ((name.size() + 1) * sizeof (wchar_t)));
        RegCloseKey (key);
        if (result != ERROR_SUCCESS)
        {
            setError (error, "Unable to name a WASAPI endpoint", result);
            return false;
        }
    }
    return processMmDeviceEndpoints (instanceId, name, true, error);
}

} // namespace

std::string guidToString (const GUID& guid)
{
    wchar_t* raw = nullptr;
    if (StringFromCLSID (guid, &raw) != S_OK || raw == nullptr)
        return {};
    const std::wstring wide (raw);
    CoTaskMemFree (raw);
    return narrow (wide);
}

std::wstring cableEndpointDescription (const std::wstring& name, bool render)
{
    auto suffix = name.size();
    while (suffix > 0 && name[suffix - 1] >= L'0' && name[suffix - 1] <= L'9')
        --suffix;

    std::wstring result = render ? L"Element in" : L"Element out";
    if (suffix < name.size())
        result += L" " + name.substr (suffix);
    return result;
}

std::optional<GUID> guidFromString (const std::string& text) noexcept
{
    auto wide = widen (text);
    const auto first = wide.find_first_not_of (L" \t\r\n");
    const auto last = wide.find_last_not_of (L" \t\r\n");
    if (first == std::wstring::npos)
        return std::nullopt;
    wide = wide.substr (first, last - first + 1);
    if (wide.size() >= 2 && wide.front() == L'{' && wide.back() == L'}')
        wide = wide.substr (1, wide.size() - 2);

    const auto isHex = [] (wchar_t character) {
        return (character >= L'0' && character <= L'9')
               || (character >= L'a' && character <= L'f')
               || (character >= L'A' && character <= L'F');
    };
    if (wide.size() == 32 && std::all_of (wide.begin(), wide.end(), isHex))
        wide = wide.substr (0, 8) + L"-" + wide.substr (8, 4) + L"-" + wide.substr (12, 4) + L"-"
               + wide.substr (16, 4) + L"-" + wide.substr (20, 12);
    if (wide.size() != 36)
        return std::nullopt;

    GUID guid {};
    if (FAILED (CLSIDFromString ((L"{" + wide + L"}").c_str(), &guid)))
        return std::nullopt;
    return guid;
}

std::optional<CableConfiguration> readConfiguration (const GUID& classId) noexcept
{
    DeviceInfoSet devices;
    devices.handle = SetupDiGetClassDevsW (&mediaClassGuid, nullptr, nullptr, DIGCF_PRESENT);
    if (devices.handle == INVALID_HANDLE_VALUE)
        return std::nullopt;

    SP_DEVINFO_DATA data {};
    if (! findCable (devices.handle, classId, &data))
        return std::nullopt;

    CableConfiguration configuration;
    configuration.classId = classId;
    configuration.identifier = narrow (readDeviceString (devices.handle, data, identifierValue));
    configuration.channels = readDeviceChannels (devices.handle, data);

    configuration.name = readDeviceString (devices.handle, data, nameValue);
    if (configuration.name.empty())
    {
        wchar_t name[512] = {};
        if (! SetupDiGetDeviceRegistryPropertyW (devices.handle,
                                                 &data,
                                                 SPDRP_FRIENDLYNAME,
                                                 nullptr,
                                                 reinterpret_cast<PBYTE> (name),
                                                 sizeof (name),
                                                 nullptr))
            SetupDiGetDeviceRegistryPropertyW (devices.handle,
                                               &data,
                                               SPDRP_DEVICEDESC,
                                               nullptr,
                                               reinterpret_cast<PBYTE> (name),
                                               sizeof (name),
                                               nullptr);
        configuration.name = name;
    }
    if (configuration.identifier.empty())
        configuration.identifier = guidToString (classId);
    if (configuration.name.empty() || configuration.channels == 0 || configuration.channels > 256)
        return std::nullopt;
    return configuration;
}

std::vector<CableConfiguration> readInstalledCables() noexcept
{
    std::vector<CableConfiguration> cables;
    DeviceInfoSet devices;
    devices.handle = SetupDiGetClassDevsW (&mediaClassGuid, nullptr, nullptr, DIGCF_PRESENT);
    if (devices.handle == INVALID_HANDLE_VALUE)
        return cables;

    for (DWORD index = 0;; ++index)
    {
        SP_DEVINFO_DATA data {};
        data.cbSize = sizeof (data);
        if (! SetupDiEnumDeviceInfo (devices.handle, index, &data))
            break;
        if (! hasCableHardwareId (devices.handle, data))
            continue;

        const auto classId = guidFromString (narrow (readDeviceString (devices.handle, data, cableIdValue)));
        if (! classId.has_value())
            continue;

        CableConfiguration configuration;
        configuration.classId = *classId;
        configuration.identifier = narrow (readDeviceString (devices.handle, data, identifierValue));
        configuration.name = readDeviceString (devices.handle, data, nameValue);
        configuration.channels = readDeviceChannels (devices.handle, data);
        if (configuration.identifier.empty())
            configuration.identifier = guidToString (*classId);

        if (configuration.name.empty())
        {
            wchar_t name[512] = {};
            if (! SetupDiGetDeviceRegistryPropertyW (devices.handle,
                                                     &data,
                                                     SPDRP_FRIENDLYNAME,
                                                     nullptr,
                                                     reinterpret_cast<PBYTE> (name),
                                                     sizeof (name),
                                                     nullptr))
                SetupDiGetDeviceRegistryPropertyW (devices.handle,
                                                   &data,
                                                   SPDRP_DEVICEDESC,
                                                   nullptr,
                                                   reinterpret_cast<PBYTE> (name),
                                                   sizeof (name),
                                                   nullptr);
            configuration.name = name;
        }
        if (configuration.name.empty() || configuration.channels == 0 || configuration.channels > 256)
            continue;

        const auto duplicate = std::find_if (cables.begin(), cables.end(), [&] (const auto& existing) {
            return IsEqualGUID (existing.classId, configuration.classId);
        });
        if (duplicate == cables.end())
            cables.push_back (std::move (configuration));
    }
    return cables;
}

bool cableEndpointsHaveName (const GUID& classId, const std::wstring& name) noexcept
{
    DeviceInfoSet devices;
    devices.handle = SetupDiGetClassDevsW (&mediaClassGuid, nullptr, nullptr, DIGCF_PRESENT);
    if (devices.handle == INVALID_HANDLE_VALUE)
        return false;

    SP_DEVINFO_DATA data {};
    if (! findCable (devices.handle, classId, &data))
        return false;
    wchar_t instanceId[512] = {};
    if (! SetupDiGetDeviceInstanceIdW (devices.handle,
                                       &data,
                                       instanceId,
                                       static_cast<DWORD> (std::size (instanceId)),
                                       nullptr))
        return false;
    return processMmDeviceEndpoints (instanceId, name, false, nullptr);
}

bool registerCable (const CableConfiguration& configuration,
                    const std::wstring& driverDirectory,
                    std::string* error) noexcept
{
    if (configuration.name.empty() || configuration.channels == 0 || configuration.channels > 256 || driverDirectory.empty())
    {
        setError (error, "Invalid virtual cable configuration", ERROR_INVALID_PARAMETER);
        return false;
    }

    if (readConfiguration (configuration.classId).has_value() && ! unregisterCable (configuration.classId, error))
        return false;
    if (! removeUnconfiguredCables (error))
        return false;

    DeviceInfoSet devices;
    devices.handle = SetupDiCreateDeviceInfoList (&mediaClassGuid, nullptr);
    if (devices.handle == INVALID_HANDLE_VALUE)
    {
        setError (error, "Unable to create the virtual cable device list");
        return false;
    }

    SP_DEVINFO_DATA data {};
    data.cbSize = sizeof (data);
    if (! SetupDiCreateDeviceInfoW (devices.handle,
                                    rootDeviceId,
                                    const_cast<GUID*> (&mediaClassGuid),
                                    configuration.name.c_str(),
                                    nullptr,
                                    DICD_GENERATE_ID,
                                    &data))
    {
        setError (error, "Unable to create the virtual cable PnP device");
        return false;
    }

    const wchar_t ids[] = L"Root\\ElementVirtualCable\0\0";
    if (! SetupDiSetDeviceRegistryPropertyW (devices.handle,
                                             &data,
                                             SPDRP_HARDWAREID,
                                             reinterpret_cast<const BYTE*> (ids),
                                             sizeof (ids))
        || ! SetupDiSetDeviceRegistryPropertyW (devices.handle,
                                                &data,
                                                SPDRP_FRIENDLYNAME,
                                                reinterpret_cast<const BYTE*> (configuration.name.c_str()),
                                                static_cast<DWORD> ((configuration.name.size() + 1) * sizeof (wchar_t))))
    {
        setError (error, "Unable to configure the virtual cable PnP device");
        return false;
    }
    if (! SetupDiCallClassInstaller (DIF_REGISTERDEVICE, devices.handle, &data))
    {
        setError (error, "Unable to register the virtual cable PnP device");
        return false;
    }
    RegisteredDeviceCleanup cleanup { devices.handle, &data };
    if (! writeCableParameters (devices.handle, data, configuration, error))
        return false;

    const auto inf = driverDirectory + L"\\ElementVirtualCable.inf";
    if (! installCableDriver (devices.handle, data, inf, error))
        return false;
    // INF installation restores the generic description, so apply the cable-specific name again.
    if (! SetupDiSetDeviceRegistryPropertyW (devices.handle,
                                             &data,
                                             SPDRP_FRIENDLYNAME,
                                             reinterpret_cast<const BYTE*> (configuration.name.c_str()),
                                             static_cast<DWORD> ((configuration.name.size() + 1) * sizeof (wchar_t))))
    {
        setError (error, "Unable to name the virtual cable PnP device");
        return false;
    }
    if (! renameAudioEndpoints (devices.handle, data, configuration.name, error))
        return false;

    cleanup.release();
    if (error != nullptr)
        error->clear();
    return true;
}

bool unregisterCable (const GUID& classId, std::string* error) noexcept
{
    DeviceInfoSet devices;
    devices.handle = SetupDiGetClassDevsW (&mediaClassGuid, nullptr, nullptr, DIGCF_PRESENT);
    if (devices.handle == INVALID_HANDLE_VALUE)
    {
        setError (error, "Unable to enumerate virtual cable devices");
        return false;
    }

    SP_DEVINFO_DATA data {};
    if (! findCable (devices.handle, classId, &data))
    {
        if (error != nullptr)
            error->clear();
        return true;
    }
    if (! SetupDiCallClassInstaller (DIF_REMOVE, devices.handle, &data))
    {
        setError (error, "Unable to remove the virtual cable PnP device");
        return false;
    }
    if (error != nullptr)
        error->clear();
    return true;
}

} // namespace element::virtualcable

#endif
