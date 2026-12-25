// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#ifdef _WIN32

    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>

    #include <cstdint>
    #include <optional>
    #include <string>
    #include <vector>

namespace element::virtualcable::asio {

struct AsioCableConfiguration
{
    GUID classId {};
    std::string identifier;
    std::wstring name;
    std::uint32_t channels = 2;
};

std::string guidToString (const GUID& guid);
std::optional<GUID> guidFromString (const std::string& text) noexcept;
std::optional<AsioCableConfiguration> readConfiguration (const GUID& classId) noexcept;
std::vector<AsioCableConfiguration> readInstalledCables() noexcept;

bool registerCable (const AsioCableConfiguration& configuration,
                    const std::wstring& driverPath,
                    std::string* error = nullptr) noexcept;
bool unregisterCable (const GUID& classId, std::string* error = nullptr) noexcept;

} // namespace element::virtualcable::asio

#endif
