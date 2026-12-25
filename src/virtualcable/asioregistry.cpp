// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "virtualcable/asioregistry.hpp"

#ifdef _WIN32

    #include <objbase.h>

#include <algorithm>

namespace element::virtualcable::asio {
namespace {

void setError (std::string* error, const char* message) noexcept
{
    if (error != nullptr)
        *error = message;
}

std::wstring widen (const std::string& value)
{
    if (value.empty())
        return {};
    const auto count = MultiByteToWideChar (CP_UTF8, 0, value.data(), static_cast<int> (value.size()), nullptr, 0);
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

std::wstring configurationPath (const GUID& classId)
{
    return L"SOFTWARE\\Element\\VirtualCables\\" + widen (guidToString (classId));
}

std::wstring classPath (const GUID& classId)
{
    return L"CLSID\\" + widen (guidToString (classId));
}

bool setString (HKEY root, const std::wstring& path, const wchar_t* valueName, const std::wstring& value) noexcept
{
    HKEY key = nullptr;
    if (RegCreateKeyExW (root, path.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;
    const auto result = RegSetValueExW (key,
                                       valueName,
                                       0,
                                       REG_SZ,
                                       reinterpret_cast<const BYTE*> (value.c_str()),
                                       static_cast<DWORD> ((value.size() + 1) * sizeof (wchar_t)));
    RegCloseKey (key);
    return result == ERROR_SUCCESS;
}

bool setDword (HKEY root, const std::wstring& path, const wchar_t* valueName, std::uint32_t value) noexcept
{
    HKEY key = nullptr;
    if (RegCreateKeyExW (root, path.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;
    const auto dword = static_cast<DWORD> (value);
    const auto result = RegSetValueExW (key, valueName, 0, REG_DWORD, reinterpret_cast<const BYTE*> (&dword), sizeof (dword));
    RegCloseKey (key);
    return result == ERROR_SUCCESS;
}

std::wstring getString (HKEY root, const std::wstring& path, const wchar_t* valueName) noexcept
{
    HKEY key = nullptr;
    if (RegOpenKeyExW (root, path.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return {};
    wchar_t value[512] = {};
    DWORD size = sizeof (value);
    DWORD type = 0;
    const auto result = RegQueryValueExW (key, valueName, nullptr, &type, reinterpret_cast<BYTE*> (value), &size);
    RegCloseKey (key);
    return result == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) ? std::wstring (value) : std::wstring();
}

std::uint32_t getDword (HKEY root, const std::wstring& path, const wchar_t* valueName, std::uint32_t fallback) noexcept
{
    HKEY key = nullptr;
    if (RegOpenKeyExW (root, path.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return fallback;
    DWORD value = fallback;
    DWORD size = sizeof (value);
    DWORD type = 0;
    const auto result = RegQueryValueExW (key, valueName, nullptr, &type, reinterpret_cast<BYTE*> (&value), &size);
    RegCloseKey (key);
    return result == ERROR_SUCCESS && type == REG_DWORD ? static_cast<std::uint32_t> (value) : fallback;
}

} // namespace

std::string guidToString (const GUID& guid)
{
    wchar_t* raw = nullptr;
    if (StringFromCLSID (guid, &raw) != S_OK || raw == nullptr)
        return {};
    const auto wide = std::wstring (raw);
    CoTaskMemFree (raw);
    const auto count = WideCharToMultiByte (CP_UTF8, 0, wide.data(), static_cast<int> (wide.size()), nullptr, 0, nullptr, nullptr);
    std::string result (static_cast<std::size_t> (count), '\0');
    WideCharToMultiByte (CP_UTF8, 0, wide.data(), static_cast<int> (wide.size()), result.data(), count, nullptr, nullptr);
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
    if (wide.size() == 32
        && std::all_of (wide.begin(), wide.end(), [&] (wchar_t character) { return isHex (character); }))
    {
        wide = wide.substr (0, 8) + L"-" + wide.substr (8, 4) + L"-"
               + wide.substr (12, 4) + L"-" + wide.substr (16, 4) + L"-" + wide.substr (20, 12);
    }

    if (wide.size() != 36)
        return std::nullopt;
    wide = L"{" + wide + L"}";

    GUID guid {};
    if (FAILED (CLSIDFromString (wide.c_str(), &guid)))
        return std::nullopt;
    return guid;
}

std::optional<AsioCableConfiguration> readConfiguration (const GUID& classId) noexcept
{
    const auto path = configurationPath (classId);
    AsioCableConfiguration configuration;
    configuration.classId = classId;
    configuration.name = getString (HKEY_LOCAL_MACHINE, path, L"Name");
    configuration.channels = getDword (HKEY_LOCAL_MACHINE, path, L"Channels", 0);

    const auto identifier = getString (HKEY_LOCAL_MACHINE, path, L"Identifier");
    if (! identifier.empty())
    {
        const auto count = WideCharToMultiByte (CP_UTF8, 0, identifier.data(), static_cast<int> (identifier.size()), nullptr, 0, nullptr, nullptr);
        configuration.identifier.resize (static_cast<std::size_t> (count));
        WideCharToMultiByte (CP_UTF8,
                             0,
                             identifier.data(),
                             static_cast<int> (identifier.size()),
                             configuration.identifier.data(),
                             count,
                             nullptr,
                             nullptr);
    }
    else
    {
        configuration.identifier = guidToString (classId);
    }

    if (configuration.name.empty() || configuration.channels == 0 || configuration.channels > 256)
        return std::nullopt;
    return configuration;
}

std::vector<AsioCableConfiguration> readInstalledCables() noexcept
{
    std::vector<AsioCableConfiguration> cables;
    HKEY drivers = nullptr;
    if (RegOpenKeyExW (HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0, KEY_ENUMERATE_SUB_KEYS, &drivers) != ERROR_SUCCESS)
        return cables;

    for (DWORD index = 0;; ++index)
    {
        wchar_t driverName[512] = {};
        DWORD nameSize = static_cast<DWORD> (std::size (driverName));
        const auto result = RegEnumKeyExW (drivers,
                                           index,
                                           driverName,
                                           &nameSize,
                                           nullptr,
                                           nullptr,
                                           nullptr,
                                           nullptr);
        if (result == ERROR_NO_MORE_ITEMS)
            break;
        if (result != ERROR_SUCCESS)
            continue;

        const std::wstring name (driverName, nameSize);
        const auto clsid = getString (HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO\\" + name, L"CLSID");
        const auto classId = guidFromString (narrow (clsid));
        if (! classId.has_value()
            || getString (HKEY_CLASSES_ROOT, classPath (*classId) + L"\\InprocServer32", nullptr).empty())
            continue;

        auto configuration = readConfiguration (*classId);
        if (! configuration.has_value())
            continue;
        configuration->name = name; // The ASIO key is the name visible to other applications.
        const auto duplicate = std::find_if (cables.begin(), cables.end(), [&] (const auto& existing) {
            return IsEqualGUID (existing.classId, configuration->classId);
        });
        if (duplicate == cables.end())
            cables.push_back (std::move (*configuration));
    }

    RegCloseKey (drivers);
    return cables;
}

bool registerCable (const AsioCableConfiguration& configuration,
                    const std::wstring& driverPath,
                    std::string* error) noexcept
{
    if (configuration.name.empty()
        || configuration.name.find (L'\\') != std::wstring::npos
        || configuration.channels == 0
        || configuration.channels > 256
        || driverPath.empty())
    {
        setError (error, "Invalid virtual cable configuration");
        return false;
    }

    const auto previous = readConfiguration (configuration.classId);
    const auto configPath = configurationPath (configuration.classId);
    const auto clsidPath = classPath (configuration.classId);
    const auto inprocPath = clsidPath + L"\\InprocServer32";
    const auto asioPath = L"SOFTWARE\\ASIO\\" + configuration.name;
    const auto clsid = widen (guidToString (configuration.classId));
    const auto identifier = configuration.identifier.empty() ? guidToString (configuration.classId) : configuration.identifier;

    const bool ok = setString (HKEY_LOCAL_MACHINE, configPath, L"Name", configuration.name)
                    && setDword (HKEY_LOCAL_MACHINE, configPath, L"Channels", configuration.channels)
                    && setString (HKEY_LOCAL_MACHINE, configPath, L"Identifier", widen (identifier))
                    && setString (HKEY_CLASSES_ROOT, clsidPath, nullptr, configuration.name)
                    && setString (HKEY_CLASSES_ROOT, inprocPath, nullptr, driverPath)
                    && setString (HKEY_CLASSES_ROOT, inprocPath, L"ThreadingModel", L"Both")
                    && setString (HKEY_LOCAL_MACHINE, asioPath, L"CLSID", clsid)
                    && setString (HKEY_LOCAL_MACHINE, asioPath, L"Description", configuration.name);
    if (! ok)
    {
        setError (error, "Unable to register the ASIO driver. Run the installer as administrator");
        return false;
    }
    if (previous.has_value()
        && CompareStringOrdinal (previous->name.c_str(), -1, configuration.name.c_str(), -1, TRUE) != CSTR_EQUAL)
    {
        RegDeleteTreeW (HKEY_LOCAL_MACHINE, (L"SOFTWARE\\ASIO\\" + previous->name).c_str());
    }
    return true;
}

bool unregisterCable (const GUID& classId, std::string* error) noexcept
{
    const auto configuration = readConfiguration (classId);
    if (configuration.has_value())
        RegDeleteTreeW (HKEY_LOCAL_MACHINE, (L"SOFTWARE\\ASIO\\" + configuration->name).c_str());
    RegDeleteTreeW (HKEY_LOCAL_MACHINE, configurationPath (classId).c_str());
    RegDeleteTreeW (HKEY_CLASSES_ROOT, classPath (classId).c_str());
    if (error != nullptr)
        error->clear();
    return true;
}

} // namespace element::virtualcable::asio

#endif
