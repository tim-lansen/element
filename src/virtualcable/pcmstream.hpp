// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <virtualcable/pcmring.hpp>

namespace element::virtualcable {

#if defined(ELEMENT_VIRTUAL_CABLE_KERNEL)
using PcmUInt8 = BYTE;
using PcmUInt16 = USHORT;
using PcmInt32 = LONG;
using PcmInt64 = LONGLONG;
#else
using PcmUInt8 = std::uint8_t;
using PcmUInt16 = std::uint16_t;
using PcmInt32 = std::int32_t;
using PcmInt64 = std::int64_t;
#endif

struct PcmStreamFormat
{
    PcmUInt32 sampleRate = 48000;
    PcmUInt16 channels = 2;
    PcmUInt16 bitsPerSample = 32;
};

// Interleaved IEEE-754 float32 storage, represented as integers so the kernel
// streaming path never executes floating-point instructions at DISPATCH_LEVEL.
struct PcmStreamState
{
    PcmUInt32 channels = 0;
    PcmUInt32 capacity = 0; // Frames; must be a power of two.
    PcmUInt32 renderRate = 0;
    PcmUInt32 captureRate = 0;
    PcmUInt64 writePosition = 0; // Whole source frames.
    PcmUInt64 readPosition = 0;  // Q32.32 source frames.
    PcmUInt64 droppedFrames = 0;
    PcmUInt64 underrunFrames = 0;
    bool primed = false;
};

inline bool isSupportedPcmRate (PcmUInt32 rate) noexcept
{
    return rate == 22050 || rate == 44100 || rate == 48000 || rate == 96000;
}

inline bool isSupportedPcmFormat (const PcmStreamFormat& format, PcmUInt32 channels) noexcept
{
    return isSupportedPcmRate (format.sampleRate)
           && format.channels == channels
           && (format.bitsPerSample == 16 || format.bitsPerSample == 24
               || format.bitsPerSample == 32);
}

inline void clearPcmStream (PcmStreamState& state) noexcept
{
    state.writePosition = 0;
    state.readPosition = 0;
    state.primed = false;
}

inline void resetPcmStream (PcmStreamState& state,
                            PcmUInt32 channels,
                            PcmUInt32 capacity) noexcept
{
    state.channels = channels;
    state.capacity = capacity;
    state.renderRate = 0;
    state.captureRate = 0;
    state.droppedFrames = 0;
    state.underrunFrames = 0;
    clearPcmStream (state);
}

inline PcmUInt32 pcmStreamTargetLatency (const PcmStreamState& state) noexcept
{
    return state.capacity / 4;
}

inline PcmUInt32 pcmStreamAvailable (const PcmStreamState& state) noexcept
{
    const auto readFrame = state.readPosition >> 32;
    const auto available = state.writePosition > readFrame
                               ? state.writePosition - readFrame
                               : 0;
    const auto capacity = static_cast<PcmUInt64> (state.capacity);
    return static_cast<PcmUInt32> (available < capacity ? available : capacity);
}

inline PcmInt32 pcmToQ31 (const PcmUInt8* source, PcmUInt16 bits) noexcept
{
    PcmUInt32 raw = 0;
    const auto bytes = static_cast<PcmUInt32> (bits / 8);
    for (PcmUInt32 index = 0; index < bytes; ++index)
        raw |= static_cast<PcmUInt32> (source[index]) << (index * 8);

    PcmInt64 value = raw;
    if (bits < 32 && (raw & (static_cast<PcmUInt32> (1) << (bits - 1))) != 0)
        value -= static_cast<PcmInt64> (1) << bits;
    else if (bits == 32 && raw >= 0x80000000u)
        value -= static_cast<PcmInt64> (0x100000000ull);

    const auto scaled = value * (static_cast<PcmInt64> (1) << (32 - bits));
    return static_cast<PcmInt32> (scaled);
}

inline PcmUInt32 q31ToFloat (PcmInt32 value) noexcept
{
    if (value == 0)
        return 0;

    const auto sign = value < 0 ? 0x80000000u : 0u;
    PcmUInt32 magnitude = value < 0
                              ? static_cast<PcmUInt32> (-(static_cast<PcmInt64> (value)))
                              : static_cast<PcmUInt32> (value);
    PcmUInt32 highestBit = 0;
    for (auto remaining = magnitude; remaining > 1; remaining >>= 1)
        ++highestBit;

    PcmUInt32 mantissa;
    if (highestBit <= 23)
    {
        mantissa = magnitude << (23 - highestBit);
    }
    else
    {
        const auto shift = highestBit - 23;
        mantissa = magnitude >> shift;
        const auto remainder = magnitude & ((1u << shift) - 1u);
        const auto halfway = 1u << (shift - 1);
        if (remainder > halfway || (remainder == halfway && (mantissa & 1u) != 0))
            ++mantissa;
        if (mantissa == 0x1000000u)
        {
            mantissa >>= 1;
            ++highestBit;
        }
    }

    return sign | ((96u + highestBit) << 23) | (mantissa & 0x7fffffu);
}

inline PcmUInt32 pcmToFloat (const PcmUInt8* source, PcmUInt16 bits) noexcept
{
    return q31ToFloat (pcmToQ31 (source, bits));
}

inline PcmUInt32 roundedMagnitudeShift (PcmUInt32 value, PcmUInt32 shift) noexcept
{
    if (shift == 0)
        return value;
    if (shift >= 32)
        return 0;
    const auto halfway = static_cast<PcmUInt32> (1) << (shift - 1);
    const auto remainder = value & ((static_cast<PcmUInt32> (1) << shift) - 1);
    auto result = value >> shift;
    if (remainder > halfway || (remainder == halfway && (result & 1u) != 0))
        ++result;
    return result;
}

inline PcmInt32 floatToQ31 (PcmUInt32 bits) noexcept
{
    const auto sign = (bits & 0x80000000u) != 0;
    const auto exponent = (bits >> 23) & 0xffu;
    if (exponent == 0)
        return 0;
    if (exponent == 0xffu)
    {
        if ((bits & 0x7fffffu) != 0)
            return 0; // NaN must never become full-scale audio.
        return sign ? static_cast<PcmInt32> (0x80000000u) : 0x7fffffff;
    }

    const auto significand = static_cast<PcmUInt64> (bits & 0x7fffffu) | 0x800000ull;
    PcmUInt64 magnitude = 0;
    if (exponent >= 127)
    {
        magnitude = 0x80000000ull;
    }
    else
    {
        const int shift = static_cast<int> (exponent) - 119;
        if (shift >= 0)
            magnitude = significand << shift;
        else if (shift > -64)
            magnitude = roundedMagnitudeShift (static_cast<PcmUInt32> (significand),
                                               static_cast<PcmUInt32> (-shift));
        if (magnitude > 0x80000000ull)
            magnitude = 0x80000000ull;
    }

    if (! sign)
        return static_cast<PcmInt32> (magnitude > 0x7fffffffull ? 0x7fffffffull : magnitude);
    if (magnitude >= 0x80000000ull)
        return static_cast<PcmInt32> (0x80000000u);
    return -static_cast<PcmInt32> (magnitude);
}

inline void q31ToPcm (PcmUInt8* destination, PcmUInt16 bits, PcmInt32 value) noexcept
{
    PcmUInt32 encoded;
    if (bits == 32)
    {
        encoded = static_cast<PcmUInt32> (value);
    }
    else
    {
        const auto negative = value < 0;
        const auto magnitude = negative
                                   ? static_cast<PcmUInt32> (-(static_cast<PcmInt64> (value)))
                                   : static_cast<PcmUInt32> (value);
        const auto shifted = roundedMagnitudeShift (magnitude, 32 - bits);
        const auto signedValue = negative ? -static_cast<PcmInt64> (shifted)
                                          : static_cast<PcmInt64> (shifted);
        encoded = static_cast<PcmUInt32> (signedValue)
                  & ((static_cast<PcmUInt32> (1) << bits) - 1);
    }

    const auto bytes = static_cast<PcmUInt32> (bits / 8);
    for (PcmUInt32 index = 0; index < bytes; ++index)
        destination[index] = static_cast<PcmUInt8> (encoded >> (index * 8));
}

inline PcmInt32 interpolateQ31 (PcmUInt32 first,
                                PcmUInt32 second,
                                PcmUInt32 fraction) noexcept
{
    const auto a = floatToQ31 (first);
    const auto b = floatToQ31 (second);
    const auto delta = static_cast<PcmInt64> (b) - a;
    const auto weight = fraction >> 16; // Q16 keeps the signed product in 64 bits.
    const auto interpolated = static_cast<PcmInt64> (a) + delta * weight / 65536;
    return static_cast<PcmInt32> (interpolated);
}

inline PcmUInt64 pcmStreamStep (const PcmStreamState& state, PcmUInt32 outputFrames) noexcept
{
    const auto sourceRate = state.renderRate != 0 ? state.renderRate : state.captureRate;
    if (sourceRate == 0 || state.captureRate == 0 || state.capacity == 0)
        return 0;

    const auto target = static_cast<PcmUInt64> (pcmStreamTargetLatency (state)) << 32;
    const auto nominal = (static_cast<PcmUInt64> (sourceRate) << 32) / state.captureRate;
    const auto desired = target + nominal * outputFrames;
    const auto available = (state.writePosition << 32) > state.readPosition
                               ? (state.writePosition << 32) - state.readPosition
                               : 0;
    PcmInt64 error = 0;
    if (available > desired)
        error = static_cast<PcmInt64> (((available - desired) << 16) / target);
    else if (available < desired)
        error = -static_cast<PcmInt64> (((desired - available) << 16) / target);
    if (error > 65536)
        error = 65536;
    if (error < -65536)
        error = -65536;

    // A 1% maximum correction quickly recovers startup latency while bounding
    // clock drift. Positive queue error consumes input faster, and vice versa.
    const auto correction = 65536 + error * 655 / 65536;
    return static_cast<PcmUInt64> ((static_cast<PcmInt64> (nominal) * correction) / 65536);
}

inline void writePcmStream (PcmStreamState& state,
                            PcmUInt32* storage,
                            const PcmUInt8* source,
                            PcmUInt32 bytes,
                            const PcmStreamFormat& format) noexcept
{
    if (! isSupportedPcmFormat (format, state.channels) || state.capacity == 0)
        return;
    const auto frameBytes = static_cast<PcmUInt32> (format.channels) * (format.bitsPerSample / 8);
    const auto frames = bytes / frameBytes;
    if (frames == 0)
        return;

    if (state.renderRate != format.sampleRate)
    {
        state.renderRate = format.sampleRate;
        clearPcmStream (state);
    }

    const auto sampleBytes = static_cast<PcmUInt32> (format.bitsPerSample / 8);
    const auto firstSourceFrame = frames > state.capacity ? frames - state.capacity : 0;
    const auto framesToStore = frames - firstSourceFrame;
    const auto writePosition = state.writePosition;
    for (PcmUInt32 frame = 0; frame < framesToStore; ++frame)
    {
        const auto sourceFrame = firstSourceFrame + frame;
        const auto destination = (writePosition + frame) & (state.capacity - 1);
        for (PcmUInt32 channel = 0; channel < state.channels; ++channel)
        {
            const auto sample = (sourceFrame * state.channels + channel) * sampleBytes;
            storage[destination * state.channels + channel] = pcmToFloat (source + sample,
                                                                          format.bitsPerSample);
        }
    }

    state.writePosition += frames;
    const auto oldest = state.writePosition > state.capacity
                            ? state.writePosition - state.capacity
                            : 0;
    const auto readFrame = state.readPosition >> 32;
    if (readFrame < oldest)
    {
        state.droppedFrames += oldest - readFrame;
        state.readPosition = oldest << 32;
    }
}

inline void readPcmStream (PcmStreamState& state,
                           const PcmUInt32* storage,
                           PcmUInt8* destination,
                           PcmUInt32 bytes,
                           const PcmStreamFormat& format) noexcept
{
    for (PcmUInt32 index = 0; index < bytes; ++index)
        destination[index] = 0;
    if (! isSupportedPcmFormat (format, state.channels) || state.capacity == 0)
        return;

    state.captureRate = format.sampleRate;
    if (state.renderRate == 0)
        state.renderRate = format.sampleRate;
    const auto target = pcmStreamTargetLatency (state);
    if (! state.primed)
    {
        state.readPosition = (state.writePosition > target ? state.writePosition - target : 0) << 32;
        state.primed = true;
    }

    const auto oldest = state.writePosition > state.capacity
                            ? state.writePosition - state.capacity
                            : 0;
    if ((state.readPosition >> 32) < oldest)
        state.readPosition = oldest << 32;

    const auto sampleBytes = static_cast<PcmUInt32> (format.bitsPerSample / 8);
    const auto frameBytes = static_cast<PcmUInt32> (format.channels) * sampleBytes;
    const auto frames = bytes / frameBytes;
    const auto step = pcmStreamStep (state, frames);
    for (PcmUInt32 frame = 0; frame < frames; ++frame)
    {
        const auto first = state.readPosition >> 32;
        const auto fraction = static_cast<PcmUInt32> (state.readPosition);
        if (first >= state.writePosition
            || (fraction != 0 && first + 1 >= state.writePosition))
        {
            state.underrunFrames += frames - frame;
            state.readPosition = (state.writePosition > target ? state.writePosition - target : 0) << 32;
            break;
        }

        const auto firstIndex = first & (state.capacity - 1);
        const auto secondIndex = (first + 1) & (state.capacity - 1);
        for (PcmUInt32 channel = 0; channel < state.channels; ++channel)
        {
            const auto a = storage[firstIndex * state.channels + channel];
            const auto b = storage[secondIndex * state.channels + channel];
            const auto sample = q31ToFloat (interpolateQ31 (a, b, fraction));
            const auto output = (frame * state.channels + channel) * sampleBytes;
            q31ToPcm (destination + output, format.bitsPerSample, floatToQ31 (sample));
        }
        state.readPosition += step;
    }
}

} // namespace element::virtualcable
