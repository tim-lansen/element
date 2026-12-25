// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace element::virtualcable {

constexpr std::uint32_t sharedMagic = 0x454c5643; // "ELVC"
constexpr std::uint32_t sharedVersion = 1;
constexpr std::uint32_t ringCapacity = 16384;
constexpr std::uint32_t defaultSampleRate = 48000;

struct RingState
{
    std::atomic<std::uint64_t> readPosition { 0 };
    std::atomic<std::uint64_t> writePosition { 0 };
    std::atomic<std::uint64_t> overruns { 0 };
    std::atomic<std::uint64_t> underruns { 0 };
};

struct SharedHeader
{
    std::atomic<std::uint32_t> magic { 0 };
    std::uint32_t version = sharedVersion;
    std::uint32_t channels = 0;
    std::uint32_t capacity = ringCapacity;
    std::atomic<std::uint32_t> elementPid { 0 };
    std::atomic<std::uint32_t> clientPid { 0 };
    std::atomic<std::uint32_t> sampleRate { defaultSampleRate };
    RingState elementToHost;
    RingState hostToElement;
};

static_assert (std::atomic<std::uint32_t>::is_always_lock_free);
static_assert (std::atomic<std::uint64_t>::is_always_lock_free);

std::size_t mappingSize (std::uint32_t channels) noexcept;
float* elementToHostData (SharedHeader* header) noexcept;
float* hostToElementData (SharedHeader* header) noexcept;
const float* elementToHostData (const SharedHeader* header) noexcept;
const float* hostToElementData (const SharedHeader* header) noexcept;

bool writeRing (SharedHeader& header,
                RingState& ring,
                float* storage,
                const float* const* source,
                int numSourceChannels,
                int numFrames) noexcept;
bool readRing (SharedHeader& header,
               RingState& ring,
               const float* storage,
               float* const* destination,
               int numDestinationChannels,
               int numFrames) noexcept;

class SharedMemory
{
public:
    SharedMemory() = default;
    ~SharedMemory();

    bool open (const std::string& identifier,
               std::uint32_t channels,
               bool createIfMissing,
               std::string* error = nullptr) noexcept;
    void close() noexcept;

    bool isOpen() const noexcept { return header != nullptr; }
    SharedHeader* data() noexcept { return header; }
    const SharedHeader* data() const noexcept { return header; }

    bool connectElement (std::string* error = nullptr) noexcept;
    bool connectClient (std::string* error = nullptr) noexcept;
    bool isElementConnected() const noexcept;
    bool isClientConnected() const noexcept;

private:
    SharedHeader* header = nullptr;
    void* mapping = nullptr;
    void* view = nullptr;
    bool claimedElement = false;
    bool claimedClient = false;
    mutable std::atomic<std::uint32_t> nextElementCheck { 0 };
    mutable std::atomic<std::uint32_t> nextClientCheck { 0 };

    SharedMemory (const SharedMemory&) = delete;
    SharedMemory& operator= (const SharedMemory&) = delete;
};

} // namespace element::virtualcable
