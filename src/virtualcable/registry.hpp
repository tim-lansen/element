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

namespace element::virtualcable {

struct CableConfiguration
{
    GUID classId {};
    std::string identifier;
    std::wstring name;
    std::uint32_t channels = 2;
};

std::string guidToString (const GUID& guid);
std::optional<GUID> guidFromString (const std::string& text) noexcept;
std::optional<CableConfiguration> readConfiguration (const GUID& classId) noexcept;
std::vector<CableConfiguration> readInstalledCables() noexcept;
std::wstring cableEndpointDescription (const std::wstring& name, bool render);
bool cableEndpointsHaveName (const GUID& classId, const std::wstring& name) noexcept;

bool registerCable (const CableConfiguration& configuration,
                    const std::wstring& driverPath,
                    std::string* error = nullptr) noexcept;
bool unregisterCable (const GUID& classId, std::string* error = nullptr) noexcept;

} // namespace element::virtualcable

#endif
