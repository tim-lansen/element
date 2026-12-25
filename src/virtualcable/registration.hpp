// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#ifdef _WIN32

#include "virtualcable/registry.hpp"

namespace element::virtualcable {

/** Installs or updates a system WASAPI cable through the elevated installer. */
bool ensureCableRegistered (const CableConfiguration& configuration,
                            const std::wstring& executableDirectory,
                            std::string* error = nullptr) noexcept;

/** Removes only the WASAPI PnP device; legacy ASIO registrations are left untouched. */
bool removeCableRegistration (const GUID& classId,
                              const std::wstring& executableDirectory,
                              std::string* error = nullptr) noexcept;

} // namespace element::virtualcable

#endif
