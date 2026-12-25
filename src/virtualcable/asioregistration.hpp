// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#ifdef _WIN32

#include "virtualcable/asioregistry.hpp"

namespace element::virtualcable {

/** Installs or updates an ASIO cable through the elevated installer. */
bool ensureAsioCableRegistered (const asio::AsioCableConfiguration& configuration,
                                const std::wstring& executableDirectory,
                                std::string* error = nullptr) noexcept;

/** Removes the ASIO registration without affecting WASAPI PnP devices. */
bool removeAsioCableRegistration (const GUID& classId,
                                  const std::wstring& executableDirectory,
                                  std::string* error = nullptr) noexcept;

} // namespace element::virtualcable

#endif
