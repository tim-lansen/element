// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#ifdef _WIN32

#include "virtualcable/asioregistry.hpp"

#include <objbase.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>

namespace {

void usage()
{
    std::wcout << L"Element virtual ASIO cable installer\n\n"
               << L"  element-virtual-asio-install install <name> [channels] [guid] [identifier] [result-file]\n"
               << L"  element-virtual-asio-install remove <guid> [result-file]\n\n"
               << L"Run as administrator. The default channel count is 2.\n";
}

std::wstring executableDirectory()
{
    wchar_t path[32768] = {};
    const auto length = GetModuleFileNameW (nullptr, path, static_cast<DWORD> (std::size (path)));
    std::wstring result (path, length);
    const auto separator = result.find_last_of (L"\\/");
    return separator == std::wstring::npos ? result : result.substr (0, separator);
}

std::string narrow (const std::wstring& value)
{
    if (value.empty())
        return {};
    const auto count = WideCharToMultiByte (CP_UTF8, 0, value.data(), static_cast<int> (value.size()), nullptr, 0, nullptr, nullptr);
    std::string result (static_cast<std::size_t> (count), '\0');
    WideCharToMultiByte (CP_UTF8, 0, value.data(), static_cast<int> (value.size()), result.data(), count, nullptr, nullptr);
    return result;
}

void writeResult (int argc, wchar_t** argv, int resultIndex, int exitCode, const std::string& error)
{
    if (argc > resultIndex)
    {
        std::ofstream output (argv[resultIndex], std::ios::binary | std::ios::trunc);
        if (exitCode == 0)
            output << "OK\n";
        else
            output << error;
    }
    if (! error.empty())
        std::cerr << error << '\n';
}

} // namespace

int wmain (int argc, wchar_t** argv)
{
    if (argc < 2)
    {
        usage();
        return 2;
    }

    const std::wstring command (argv[1]);
    std::string error;
    int exitCode = 2;
    int resultIndex = 3;

    if (command == L"install" && argc >= 3)
    {
        resultIndex = 6;
        element::virtualcable::asio::AsioCableConfiguration configuration;
        configuration.name = argv[2];
        configuration.channels = argc >= 4 ? static_cast<std::uint32_t> (std::wcstoul (argv[3], nullptr, 10)) : 2;
        if (argc >= 5 && FAILED (CLSIDFromString (argv[4], &configuration.classId)))
            error = "Invalid cable GUID";
        else if (argc < 5 && FAILED (CoCreateGuid (&configuration.classId)))
            error = "Unable to create a cable GUID";
        else
        {
            configuration.identifier = argc >= 6
                                           ? narrow (argv[5])
                                           : element::virtualcable::asio::guidToString (configuration.classId);
            if (configuration.identifier.empty())
                error = "Invalid cable identifier";
            else if (element::virtualcable::asio::registerCable (
                         configuration,
                         executableDirectory() + L"\\ElementVirtualASIO.dll",
                         &error))
            {
                std::wcout << L"Registered ASIO cable: " << configuration.name << L"\nChannels: " << configuration.channels << L"\n";
                std::cout << "GUID: " << configuration.identifier << '\n';
                exitCode = 0;
            }
            else
                exitCode = 1;
        }
    }
    else if (command == L"remove" && argc >= 3)
    {
        resultIndex = 3;
        GUID classId {};
        if (FAILED (CLSIDFromString (argv[2], &classId)))
            error = "Invalid cable GUID";
        else if (element::virtualcable::asio::unregisterCable (classId, &error))
        {
            std::wcout << L"Virtual ASIO cable removed\n";
            exitCode = 0;
        }
        else
            exitCode = 1;
    }
    else
        usage();

    writeResult (argc, argv, resultIndex, exitCode, error);
    return exitCode;
}

#else

int main()
{
    return 1;
}

#endif
