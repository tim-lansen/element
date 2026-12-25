// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#if ! defined(ELEMENT_VIRTUAL_CABLE_KERNEL)
#include <cstdint>
#endif

namespace element::virtualcable {

#if defined(ELEMENT_VIRTUAL_CABLE_KERNEL)
using PcmUInt32 = ULONG;
using PcmUInt64 = ULONGLONG;
#else
using PcmUInt32 = std::uint32_t;
using PcmUInt64 = std::uint64_t;
#endif

// Byte-oriented ring state shared by the WASAPI driver and host-side tests.
// The caller provides locking and performs the actual memory copies.
struct PcmRingState
{
    PcmUInt32 capacity = 0;
    PcmUInt32 read = 0;
    PcmUInt32 write = 0;
    PcmUInt32 used = 0;
    PcmUInt64 droppedBytes = 0;
    PcmUInt64 underrunBytes = 0;
};

struct PcmRingChunk
{
    PcmUInt32 offset = 0;
    PcmUInt32 size = 0;
};

struct PcmRingWritePlan
{
    PcmRingChunk chunks[2] {};
    PcmUInt32 sourceOffset = 0;
    PcmUInt64 discarded = 0;
};

struct PcmRingReadPlan
{
    PcmRingChunk chunks[2] {};
    PcmUInt32 copied = 0;
    PcmUInt32 missing = 0;
};

inline void resetPcmRing (PcmRingState& state, PcmUInt32 capacity) noexcept
{
    state.capacity = capacity;
    state.read = 0;
    state.write = 0;
    state.used = 0;
    state.droppedBytes = 0;
    state.underrunBytes = 0;
}

inline void clearPcmRing (PcmRingState& state) noexcept
{
    state.read = 0;
    state.write = 0;
    state.used = 0;
}

inline PcmRingWritePlan planPcmRingWrite (PcmRingState& state, PcmUInt32 bytes) noexcept
{
    PcmRingWritePlan plan;
    if (bytes == 0)
        return plan;

    if (state.capacity == 0)
    {
        plan.sourceOffset = bytes;
        plan.discarded = bytes;
        state.droppedBytes += bytes;
        return plan;
    }

    if (bytes >= state.capacity)
    {
        // Only the newest capacity bytes can survive a large write.
        plan.sourceOffset = bytes - state.capacity;
        plan.discarded = static_cast<PcmUInt64> (state.used) + plan.sourceOffset;
        state.read = 0;
        state.write = 0;
        state.used = state.capacity;
        state.droppedBytes += plan.discarded;
        plan.chunks[0] = { 0, state.capacity };
        return plan;
    }

    const auto freeBytes = state.capacity - state.used;
    const auto overflow = bytes > freeBytes ? bytes - freeBytes : 0;
    if (overflow != 0)
    {
        state.read = (state.read + overflow) % state.capacity;
        state.used -= overflow;
        state.droppedBytes += overflow;
        plan.discarded = overflow;
    }

    const auto first = bytes < state.capacity - state.write ? bytes : state.capacity - state.write;
    plan.chunks[0] = { state.write, first };
    plan.chunks[1] = { 0, bytes - first };
    state.write = (state.write + bytes) % state.capacity;
    state.used += bytes;
    return plan;
}

inline PcmRingReadPlan planPcmRingRead (PcmRingState& state, PcmUInt32 bytes) noexcept
{
    PcmRingReadPlan plan;
    plan.copied = bytes < state.used ? bytes : state.used;
    plan.missing = bytes - plan.copied;
    state.underrunBytes += plan.missing;
    if (plan.copied == 0)
        return plan;

    const auto first = plan.copied < state.capacity - state.read
                           ? plan.copied
                           : state.capacity - state.read;
    plan.chunks[0] = { state.read, first };
    plan.chunks[1] = { 0, plan.copied - first };
    state.read = (state.read + plan.copied) % state.capacity;
    state.used -= plan.copied;
    return plan;
}

} // namespace element::virtualcable
