// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "virtualcable/asioregistration.hpp"

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <fstream>
#include <sstream>

namespace element::virtualcable {
namespace {

void setError (std::string* error, const std::string& message) noexcept
{
    if (error != nullptr)
        *error = message;
}

bool sameConfiguration (const asio::AsioCableConfiguration& first, const asio::AsioCableConfiguration& second) noexcept
{
    return IsEqualGUID (first.classId, second.classId)
           && first.identifier == second.identifier
           && first.name == second.name
           && first.channels == second.channels;
}

bool fileExists (const std::wstring& path) noexcept
{
    const auto attributes = GetFileAttributesW (path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring quoteArgument (const std::wstring& argument)
{
    std::wstring result (1, L'\"');
    std::size_t backslashes = 0;
    for (const auto character : argument)
    {
        if (character == L'\\')
        {
            ++backslashes;
            continue;
        }
        if (character == L'\"')
            result.append (backslashes * 2 + 1, L'\\');
        else if (backslashes > 0)
            result.append (backslashes, L'\\');
        backslashes = 0;
        result.push_back (character);
    }
    result.append (backslashes * 2, L'\\');
    result.push_back (L'\"');
    return result;
}

std::wstring directoryPath (std::wstring path)
{
    while (! path.empty() && (path.back() == L'\\' || path.back() == L'/'))
        path.pop_back();
    return path;
}

std::string readResult (const std::wstring& path)
{
    std::ifstream input (path, std::ios::binary);
    std::ostringstream text;
    text << input.rdbuf();
    return text.str();
}

bool runElevatedInstaller (const std::wstring& installer,
                           const std::wstring& directory,
                           const std::wstring& arguments,
                           std::string* error)
{
    wchar_t tempDirectory[MAX_PATH + 1] = {};
    wchar_t resultPath[MAX_PATH + 1] = {};
    if (GetTempPathW (static_cast<DWORD> (std::size (tempDirectory)), tempDirectory) == 0
        || GetTempFileNameW (tempDirectory, L"EVC", 0, resultPath) == 0)
    {
        setError (error, "Unable to create a temporary installer result file");
        return false;
    }

    const auto parameters = arguments + L" " + quoteArgument (resultPath);
    SHELLEXECUTEINFOW execute {};
    execute.cbSize = sizeof (execute);
    execute.fMask = SEE_MASK_NOCLOSEPROCESS;
    execute.lpVerb = L"runas";
    execute.lpFile = installer.c_str();
    execute.lpParameters = parameters.c_str();
    execute.lpDirectory = directory.c_str();
    execute.nShow = SW_HIDE;

    if (! ShellExecuteExW (&execute))
    {
        const auto code = GetLastError();
        DeleteFileW (resultPath);
        setError (error,
                  code == ERROR_CANCELLED
                      ? "Administrator approval is required to change virtual ASIO cables"
                      : "Unable to start the virtual ASIO installer (Windows error " + std::to_string (code) + ")");
        return false;
    }
    if (execute.hProcess == nullptr)
    {
        DeleteFileW (resultPath);
        setError (error, "Unable to wait for the virtual ASIO installer");
        return false;
    }

    const auto waitResult = WaitForSingleObject (execute.hProcess, INFINITE);
    DWORD exitCode = 1;
    const auto exitResult = GetExitCodeProcess (execute.hProcess, &exitCode);
    CloseHandle (execute.hProcess);
    const auto detail = readResult (resultPath);
    DeleteFileW (resultPath);
    if (waitResult != WAIT_OBJECT_0 || exitResult == 0 || exitCode != 0)
    {
        setError (error,
                  detail.empty() || detail == "OK\n"
                      ? "Virtual ASIO installation failed with exit code " + std::to_string (exitCode)
                      : detail);
        return false;
    }
    return true;
}

} // namespace

bool ensureAsioCableRegistered (const asio::AsioCableConfiguration& configuration,
                                const std::wstring& executableDirectory,
                                std::string* error) noexcept
{
    if (const auto current = asio::readConfiguration (configuration.classId);
        current.has_value() && sameConfiguration (*current, configuration))
        return true;

    const auto directory = directoryPath (executableDirectory);
    const auto installer = directory + L"\\element-virtual-asio-install.exe";
    const auto driver = directory + L"\\ElementVirtualASIO.dll";
    if (! fileExists (installer) || ! fileExists (driver))
    {
        setError (error,
                  "ElementVirtualASIO.dll and element-virtual-asio-install.exe must be next to Element");
        return false;
    }

    const auto classId = asio::guidToString (configuration.classId);
    const auto identifier = configuration.identifier.empty() ? classId : configuration.identifier;
    const auto parameters = std::wstring (L"install ") + quoteArgument (configuration.name)
                            + L" " + std::to_wstring (configuration.channels)
                            + L" " + quoteArgument (std::wstring (classId.begin(), classId.end()))
                            + L" " + quoteArgument (std::wstring (identifier.begin(), identifier.end()));
    if (! runElevatedInstaller (installer, directory, parameters, error))
        return false;

    const auto installed = asio::readConfiguration (configuration.classId);
    if (! installed.has_value() || ! sameConfiguration (*installed, configuration))
    {
        setError (error, "The virtual ASIO cable registration could not be verified");
        return false;
    }
    return true;
}

bool removeAsioCableRegistration (const GUID& classId,
                                  const std::wstring& executableDirectory,
                                  std::string* error) noexcept
{
    if (! asio::readConfiguration (classId).has_value())
        return true;

    const auto directory = directoryPath (executableDirectory);
    const auto installer = directory + L"\\element-virtual-asio-install.exe";
    if (! fileExists (installer))
    {
        setError (error, "element-virtual-asio-install.exe must be next to Element");
        return false;
    }
    const auto id = asio::guidToString (classId);
    return runElevatedInstaller (installer,
                                 directory,
                                 L"remove " + quoteArgument (std::wstring (id.begin(), id.end())),
                                 error);
}

} // namespace element::virtualcable

#endif
