// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "virtualcable/sharedmemory.hpp"

#include <algorithm>
#include <cstring>
#include <new>

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#endif

namespace element::virtualcable {
namespace {

void setError (std::string* error, const char* message) noexcept
{
    if (error != nullptr)
        *error = message;
}

#ifdef _WIN32
std::string mappingName (const std::string& identifier)
{
    std::string name ("Local\\ElementVirtualCable.");
    for (const auto character : identifier)
        if ((character >= 'a' && character <= 'z')
            || (character >= 'A' && character <= 'Z')
            || (character >= '0' && character <= '9'))
            name.push_back (character);
    return name;
}

std::uint32_t currentPid() noexcept
{
    return static_cast<std::uint32_t> (GetCurrentProcessId());
}
#else
std::uint32_t currentPid() noexcept
{
    return 1;
}
#endif

bool processIsRunning (std::uint32_t pid) noexcept
{
#ifdef _WIN32
    auto* process = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr)
        return GetLastError() == ERROR_ACCESS_DENIED;
    DWORD exitCode = 0;
    const auto queried = GetExitCodeProcess (process, &exitCode);
    CloseHandle (process);
    return queried != 0 && exitCode == STILL_ACTIVE;
#else
    (void) pid;
    return true;
#endif
}

bool claimPid (std::atomic<std::uint32_t>& pid, std::string* error) noexcept
{
    const auto self = currentPid();
    auto owner = pid.load (std::memory_order_acquire);
    for (;;)
    {
        if (owner == self)
            return true;
        if (owner != 0 && processIsRunning (owner))
        {
            setError (error, "The virtual cable is already used by another process");
            return false;
        }
        if (pid.compare_exchange_weak (owner, self, std::memory_order_acq_rel, std::memory_order_acquire))
            return true;
    }
}

bool connectionIsAlive (std::atomic<std::uint32_t>& pid, std::atomic<std::uint32_t>& nextCheck) noexcept
{
    auto owner = pid.load (std::memory_order_acquire);
    if (owner == 0)
        return false;
#ifdef _WIN32
    if (owner == currentPid())
        return true;

    const auto now = GetTickCount();
    const auto scheduled = nextCheck.load (std::memory_order_relaxed);
    if (static_cast<std::int32_t> (now - scheduled) < 0)
        return true;
    nextCheck.store (now + 250, std::memory_order_relaxed);

    if (processIsRunning (owner))
        return true;
    pid.compare_exchange_strong (owner, 0, std::memory_order_release);
    return false;
#else
    return true;
#endif
}

void releasePid (std::atomic<std::uint32_t>& pid) noexcept
{
    const auto self = currentPid();
    auto owner = pid.load (std::memory_order_acquire);
    if (owner == self)
        pid.compare_exchange_strong (owner, 0, std::memory_order_release);
}

} // namespace

std::size_t mappingSize (std::uint32_t channels) noexcept
{
    return sizeof (SharedHeader)
           + static_cast<std::size_t> (channels) * ringCapacity * sizeof (float) * 2;
}

float* elementToHostData (SharedHeader* header) noexcept
{
    return reinterpret_cast<float*> (reinterpret_cast<std::byte*> (header) + sizeof (SharedHeader));
}

float* hostToElementData (SharedHeader* header) noexcept
{
    return elementToHostData (header) + static_cast<std::size_t> (header->channels) * ringCapacity;
}

const float* elementToHostData (const SharedHeader* header) noexcept
{
    return reinterpret_cast<const float*> (reinterpret_cast<const std::byte*> (header) + sizeof (SharedHeader));
}

const float* hostToElementData (const SharedHeader* header) noexcept
{
    return elementToHostData (header) + static_cast<std::size_t> (header->channels) * ringCapacity;
}

bool writeRing (SharedHeader& header,
                RingState& ring,
                float* storage,
                const float* const* source,
                int numSourceChannels,
                int numFrames) noexcept
{
    if (storage == nullptr || numFrames <= 0)
        return numFrames == 0;

    const auto channels = static_cast<int> (header.channels);
    const auto capacity = static_cast<std::uint64_t> (header.capacity);
    const auto write = ring.writePosition.load (std::memory_order_relaxed);
    const auto read = ring.readPosition.load (std::memory_order_acquire);
    if (write - read + static_cast<std::uint64_t> (numFrames) > capacity)
    {
        ring.overruns.fetch_add (1, std::memory_order_relaxed);
        return false;
    }

    for (int frame = 0; frame < numFrames; ++frame)
    {
        const auto index = static_cast<std::size_t> ((write + static_cast<std::uint64_t> (frame)) % capacity);
        for (int channel = 0; channel < channels; ++channel)
        {
            const auto value = source != nullptr && channel < numSourceChannels && source[channel] != nullptr
                                   ? source[channel][frame]
                                   : 0.0f;
            storage[static_cast<std::size_t> (channel) * header.capacity + index] = value;
        }
    }

    ring.writePosition.store (write + static_cast<std::uint64_t> (numFrames), std::memory_order_release);
    return true;
}

bool readRing (SharedHeader& header,
               RingState& ring,
               const float* storage,
               float* const* destination,
               int numDestinationChannels,
               int numFrames) noexcept
{
    if (destination == nullptr || numFrames <= 0)
        return numFrames == 0;

    for (int channel = 0; channel < numDestinationChannels; ++channel)
        if (destination[channel] != nullptr)
            std::fill_n (destination[channel], numFrames, 0.0f);
    if (storage == nullptr)
        return false;

    const auto channels = static_cast<int> (header.channels);
    const auto capacity = static_cast<std::uint64_t> (header.capacity);
    const auto write = ring.writePosition.load (std::memory_order_acquire);
    const auto read = ring.readPosition.load (std::memory_order_relaxed);
    const auto available = write - read;
    const auto frames = static_cast<int> (std::min<std::uint64_t> (available, static_cast<std::uint64_t> (numFrames)));

    for (int frame = 0; frame < frames; ++frame)
    {
        const auto index = static_cast<std::size_t> ((read + static_cast<std::uint64_t> (frame)) % capacity);
        for (int channel = 0; channel < channels && channel < numDestinationChannels; ++channel)
            if (destination[channel] != nullptr)
                destination[channel][frame] = storage[static_cast<std::size_t> (channel) * header.capacity + index];
    }

    ring.readPosition.store (read + static_cast<std::uint64_t> (frames), std::memory_order_release);
    if (frames < numFrames)
    {
        ring.underruns.fetch_add (1, std::memory_order_relaxed);
        return false;
    }
    return true;
}

SharedMemory::~SharedMemory()
{
    close();
}

bool SharedMemory::open (const std::string& identifier,
                         std::uint32_t channels,
                         bool createIfMissing,
                         std::string* error) noexcept
{
    close();
    if (identifier.empty() || channels == 0 || channels > 256)
    {
        setError (error, "Invalid virtual cable identifier or channel count");
        return false;
    }

#ifdef _WIN32
    const auto name = mappingName (identifier);
    const auto bytes = mappingSize (channels);
    const auto wideName = std::wstring (name.begin(), name.end());
    HANDLE handle = nullptr;
    if (createIfMissing)
    {
        handle = CreateFileMappingW (INVALID_HANDLE_VALUE,
                                     nullptr,
                                     PAGE_READWRITE,
                                     static_cast<DWORD> (bytes >> 32),
                                     static_cast<DWORD> (bytes & 0xffffffffu),
                                     wideName.c_str());
    }
    else
    {
        handle = OpenFileMappingW (FILE_MAP_ALL_ACCESS, FALSE, wideName.c_str());
    }

    if (handle == nullptr)
    {
        setError (error, "Unable to open the virtual cable shared memory");
        return false;
    }

    const bool created = createIfMissing && GetLastError() != ERROR_ALREADY_EXISTS;
    auto* memory = static_cast<std::byte*> (MapViewOfFile (handle, FILE_MAP_ALL_ACCESS, 0, 0, bytes));
    if (memory == nullptr)
    {
        CloseHandle (handle);
        setError (error, "Unable to map the virtual cable shared memory");
        return false;
    }

    mapping = handle;
    view = memory;
    header = reinterpret_cast<SharedHeader*> (memory);
    if (created)
    {
        new (header) SharedHeader();
        header->version = sharedVersion;
        header->channels = channels;
        header->capacity = ringCapacity;
        std::memset (elementToHostData (header), 0, bytes - sizeof (SharedHeader));
        header->magic.store (sharedMagic, std::memory_order_release);
    }
    else
    {
        for (int attempt = 0; attempt < 100 && header->magic.load (std::memory_order_acquire) != sharedMagic; ++attempt)
            Sleep (10);
    }

    if (header->magic.load (std::memory_order_acquire) != sharedMagic
        || header->version != sharedVersion
        || header->channels != channels
        || header->capacity != ringCapacity)
    {
        close();
        setError (error, "Incompatible virtual cable shared memory");
        return false;
    }
    return true;
#else
    (void) createIfMissing;
    setError (error, "External virtual cables are only available on Windows");
    return false;
#endif
}

void SharedMemory::close() noexcept
{
    if (header != nullptr)
    {
        if (claimedElement)
            releasePid (header->elementPid);
        if (claimedClient)
            releasePid (header->clientPid);
    }
    claimedElement = claimedClient = false;
    nextElementCheck.store (0, std::memory_order_relaxed);
    nextClientCheck.store (0, std::memory_order_relaxed);

#ifdef _WIN32
    if (view != nullptr)
        UnmapViewOfFile (view);
    if (mapping != nullptr)
        CloseHandle (static_cast<HANDLE> (mapping));
#endif
    header = nullptr;
    view = nullptr;
    mapping = nullptr;
}

bool SharedMemory::connectElement (std::string* error) noexcept
{
    if (header == nullptr)
    {
        setError (error, "The virtual cable is not open");
        return false;
    }
    claimedElement = claimPid (header->elementPid, error);
    return claimedElement;
}

bool SharedMemory::connectClient (std::string* error) noexcept
{
    if (header == nullptr)
    {
        setError (error, "The virtual cable is not open");
        return false;
    }
    claimedClient = claimPid (header->clientPid, error);
    return claimedClient;
}

bool SharedMemory::isElementConnected() const noexcept
{
    return header != nullptr && connectionIsAlive (header->elementPid, nextElementCheck);
}

bool SharedMemory::isClientConnected() const noexcept
{
    return header != nullptr && connectionIsAlive (header->clientPid, nextClientCheck);
}

} // namespace element::virtualcable
