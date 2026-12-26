// SPDX-FileCopyrightText: Copyright (C) Kushview, LLC.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <boost/test/unit_test.hpp>

#include "virtualcable/pcmring.hpp"
#include "virtualcable/pcmstream.hpp"
#include "virtualcable/sharedmemory.hpp"

#ifdef _WIN32
#include <element/juce/core.hpp>
#include "virtualcable/asioregistry.hpp"
#include "virtualcable/registry.hpp"
#endif

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <vector>

using namespace element;

namespace {

void writeBytes (virtualcable::PcmRingState& state,
                 std::vector<unsigned char>& storage,
                 const std::vector<unsigned char>& source)
{
    const auto plan = virtualcable::planPcmRingWrite (
        state, static_cast<std::uint32_t> (source.size()));
    std::uint32_t copied = 0;
    for (const auto& chunk : plan.chunks)
    {
        if (chunk.size == 0)
            continue;
        std::memcpy (storage.data() + chunk.offset,
                     source.data() + plan.sourceOffset + copied,
                     chunk.size);
        copied += chunk.size;
    }
}

void checkBytes (const std::vector<unsigned char>& actual,
                 std::initializer_list<unsigned char> expected)
{
    const std::vector<unsigned char> wanted (expected);
    BOOST_CHECK_EQUAL_COLLECTIONS (actual.begin(), actual.end(), wanted.begin(), wanted.end());
}

std::vector<unsigned char> readBytes (virtualcable::PcmRingState& state,
                                      const std::vector<unsigned char>& storage,
                                      std::uint32_t bytes)
{
    const auto plan = virtualcable::planPcmRingRead (state, bytes);
    std::vector<unsigned char> result (bytes, 0);
    std::uint32_t copied = 0;
    for (const auto& chunk : plan.chunks)
    {
        if (chunk.size == 0)
            continue;
        std::memcpy (result.data() + copied, storage.data() + chunk.offset, chunk.size);
        copied += chunk.size;
    }
    return result;
}

void putPcmSample (std::vector<unsigned char>& bytes,
                   std::size_t sample,
                   unsigned bits,
                   std::int64_t value)
{
    const auto encoded = static_cast<std::uint32_t> (value);
    for (unsigned byte = 0; byte < bits / 8; ++byte)
        bytes[sample * (bits / 8) + byte] = static_cast<unsigned char> (encoded >> (byte * 8));
}

std::int64_t getPcmSample (const std::vector<unsigned char>& bytes,
                           std::size_t sample,
                           unsigned bits)
{
    std::uint32_t encoded = 0;
    for (unsigned byte = 0; byte < bits / 8; ++byte)
        encoded |= static_cast<std::uint32_t> (bytes[sample * (bits / 8) + byte]) << (byte * 8);
    std::int64_t value = encoded;
    if ((encoded & (1u << (bits - 1))) != 0)
        value -= static_cast<std::int64_t> (1) << bits;
    return value;
}

float floatFromBits (std::uint32_t bits)
{
    float value = 0;
    std::memcpy (&value, &bits, sizeof(value));
    return value;
}

void checkDriftCompensation (std::uint32_t renderRate, std::uint32_t captureRate)
{
    BOOST_TEST_CONTEXT ("render " << renderRate << " Hz, capture " << captureRate << " Hz")
    {
        virtualcable::PcmStreamState state;
        virtualcable::resetPcmStream (state, 1, 4096);
        std::vector<std::uint32_t> storage (4096, 0);
        virtualcable::PcmStreamFormat renderFormat;
        renderFormat.sampleRate = renderRate;
        renderFormat.channels = 1;
        renderFormat.bitsPerSample = 16;
        auto captureFormat = renderFormat;
        captureFormat.sampleRate = captureRate;
        const auto renderFrames = renderRate / 50; // 20 ms blocks.
        const auto captureFrames = captureRate / 50;
        std::vector<unsigned char> input (renderFrames * 2);
        std::vector<unsigned char> output (captureFrames * 2);
        std::uint64_t position = 0;

        for (unsigned block = 0; block < 2000; ++block)
        {
            for (std::uint32_t frame = 0; frame < renderFrames; ++frame)
            {
                const auto value = (static_cast<std::int64_t> (position + frame) % 2000 - 1000) * 16;
                putPcmSample (input, frame, 16, value);
            }
            position += renderFrames;
            virtualcable::writePcmStream (state, storage.data(), input.data(),
                                          static_cast<std::uint32_t> (input.size()), renderFormat);
            virtualcable::readPcmStream (state, storage.data(), output.data(),
                                         static_cast<std::uint32_t> (output.size()), captureFormat);
            if (block == 999)
            {
                state.droppedFrames = 0;
                state.underrunFrames = 0;
            }
        }

        BOOST_CHECK_EQUAL (state.droppedFrames, 0);
        BOOST_CHECK_EQUAL (state.underrunFrames, 0);
        const auto available = virtualcable::pcmStreamAvailable (state);
        const auto target = virtualcable::pcmStreamTargetLatency (state);
        BOOST_CHECK_GE (available, target / 2);
        BOOST_CHECK_LE (available, target + target / 2);
    }
}

} // namespace

BOOST_AUTO_TEST_SUITE (VirtualCableTests)

BOOST_AUTO_TEST_CASE (WrapsPcmRingBuffers)
{
    virtualcable::PcmRingState state;
    virtualcable::resetPcmRing (state, 8);
    std::vector<unsigned char> storage (8, 0);

    writeBytes (state, storage, { 0, 1, 2, 3, 4, 5 });
    checkBytes (readBytes (state, storage, 4), { 0, 1, 2, 3 });
    writeBytes (state, storage, { 6, 7, 8, 9 });
    checkBytes (readBytes (state, storage, 6), { 4, 5, 6, 7, 8, 9 });
    BOOST_CHECK_EQUAL (state.used, 0);
    BOOST_CHECK_EQUAL (state.droppedBytes, 0);
    BOOST_CHECK_EQUAL (state.underrunBytes, 0);
}

BOOST_AUTO_TEST_CASE (FillsPartialUnderrunWithSilence)
{
    virtualcable::PcmRingState state;
    virtualcable::resetPcmRing (state, 4);
    std::vector<unsigned char> storage (4, 0xff);

    writeBytes (state, storage, { 10, 20 });
    checkBytes (readBytes (state, storage, 4), { 10, 20, 0, 0 });
    BOOST_CHECK_EQUAL (state.used, 0);
    BOOST_CHECK_EQUAL (state.underrunBytes, 2);
}

BOOST_AUTO_TEST_CASE (OverflowDiscardsOldestBytes)
{
    virtualcable::PcmRingState state;
    virtualcable::resetPcmRing (state, 4);
    std::vector<unsigned char> storage (4, 0);

    writeBytes (state, storage, { 1, 2 });
    writeBytes (state, storage, { 3, 4, 5, 6 });
    BOOST_CHECK_EQUAL (state.droppedBytes, 2);
    checkBytes (readBytes (state, storage, 4), { 3, 4, 5, 6 });
}

BOOST_AUTO_TEST_CASE (LargeWriteKeepsNewestBytes)
{
    virtualcable::PcmRingState state;
    virtualcable::resetPcmRing (state, 4);
    std::vector<unsigned char> storage (4, 0);

    writeBytes (state, storage, { 1, 2 });
    writeBytes (state, storage, { 3, 4, 5, 6, 7, 8, 9 });
    BOOST_CHECK_EQUAL (state.droppedBytes, 5);
    checkBytes (readBytes (state, storage, 4), { 6, 7, 8, 9 });
}

BOOST_AUTO_TEST_CASE (WrapsPlanarRingBuffers)
{
    virtualcable::SharedHeader header;
    header.channels = 2;
    header.capacity = 8;
    std::vector<float> storage (header.channels * header.capacity, 0.0f);

    float first[10], second[10];
    for (int frame = 0; frame < 10; ++frame)
    {
        first[frame] = static_cast<float> (frame);
        second[frame] = static_cast<float> (100 + frame);
    }
    const float* input[] { first, second };
    BOOST_REQUIRE (virtualcable::writeRing (header, header.hostToElement, storage.data(), input, 2, 6));

    float outputFirst[10] = {}, outputSecond[10] = {};
    float* output[] { outputFirst, outputSecond };
    BOOST_REQUIRE (virtualcable::readRing (header, header.hostToElement, storage.data(), output, 2, 4));

    const float* remainingInput[] { first + 6, second + 6 };
    BOOST_REQUIRE (virtualcable::writeRing (header, header.hostToElement, storage.data(), remainingInput, 2, 4));
    BOOST_REQUIRE (virtualcable::readRing (header, header.hostToElement, storage.data(), output, 2, 6));

    for (int frame = 0; frame < 6; ++frame)
    {
        BOOST_CHECK_EQUAL (outputFirst[frame], static_cast<float> (frame + 4));
        BOOST_CHECK_EQUAL (outputSecond[frame], static_cast<float> (104 + frame));
    }
}

BOOST_AUTO_TEST_CASE (ReportsPlanarOverflowAndUnderflow)
{
    virtualcable::SharedHeader header;
    header.channels = 1;
    header.capacity = 4;
    std::vector<float> storage (header.capacity, 0.0f);
    float samples[8] = {};
    const float* input[] { samples };
    float* output[] { samples };

    BOOST_CHECK (! virtualcable::writeRing (header, header.hostToElement, storage.data(), input, 1, 5));
    BOOST_CHECK_EQUAL (header.hostToElement.overruns.load(), 1);
    BOOST_CHECK (! virtualcable::readRing (header, header.hostToElement, storage.data(), output, 1, 1));
    BOOST_CHECK_EQUAL (header.hostToElement.underruns.load(), 1);
}

BOOST_AUTO_TEST_CASE (RoundTripsAllAdvertisedPcmFormatsThroughFloat)
{
    constexpr std::int64_t q31Values[] {
        -0x80000000ll, -0x40000000ll, 0, 0x40000000ll, 0x7fffffffll
    };
    constexpr std::uint32_t rates[] { 22050, 44100, 48000, 96000 };
    constexpr unsigned bitDepths[] { 16, 24, 32 };
    constexpr std::uint32_t frames = 64;
    constexpr std::uint32_t channels = 2;

    for (const auto rate : rates)
    {
        for (const auto bits : bitDepths)
        {
            BOOST_TEST_CONTEXT (rate << " Hz, " << bits << " bit")
            {
                virtualcable::PcmStreamFormat format;
                format.sampleRate = rate;
                format.channels = channels;
                format.bitsPerSample = static_cast<std::uint16_t> (bits);
                virtualcable::PcmStreamState state;
                virtualcable::resetPcmStream (state, channels, frames);
                std::vector<std::uint32_t> storage (frames * channels, 0);
                std::vector<unsigned char> input (frames * channels * (bits / 8));
                std::vector<unsigned char> expected (16 * channels * (bits / 8));

                for (std::uint32_t frame = 0; frame < frames; ++frame)
                {
                    for (std::uint32_t channel = 0; channel < channels; ++channel)
                    {
                        const auto q31 = q31Values[(frame + channel) % 5];
                        const auto raw = q31 / (1ll << (32 - bits));
                        putPcmSample (input, frame * channels + channel, bits, raw);
                        if (frame >= 32 && frame < 48)
                            putPcmSample (expected, (frame - 32) * channels + channel,
                                          bits, raw);
                    }
                }

                virtualcable::writePcmStream (state, storage.data(), input.data(),
                                              static_cast<std::uint32_t> (input.size()), format);
                for (std::size_t sample = 0; sample < storage.size(); ++sample)
                    BOOST_CHECK_NE (storage[sample], 0x7fc00000u);

                state.readPosition = static_cast<std::uint64_t> (32) << 32;
                state.primed = true;
                std::vector<unsigned char> output (expected.size());
                virtualcable::readPcmStream (state, storage.data(), output.data(),
                                             static_cast<std::uint32_t> (output.size()), format);
                BOOST_CHECK_EQUAL_COLLECTIONS (output.begin(), output.end(),
                                               expected.begin(), expected.end());
                BOOST_CHECK_EQUAL (state.droppedFrames, 0);
                BOOST_CHECK_EQUAL (state.underrunFrames, 0);
            }
        }
    }
}

BOOST_AUTO_TEST_CASE (PcmFloatConversionHandlesLimitsAndInvalidValues)
{
    BOOST_CHECK_EQUAL (virtualcable::q31ToFloat (0), 0u);
    BOOST_CHECK_EQUAL (floatFromBits (virtualcable::q31ToFloat (-0x80000000)), -1.0f);
    BOOST_CHECK_EQUAL (floatFromBits (virtualcable::q31ToFloat (0x40000000)), 0.5f);
    BOOST_CHECK_EQUAL (floatFromBits (virtualcable::q31ToFloat (-0x40000000)), -0.5f);
    BOOST_CHECK_EQUAL (virtualcable::floatToQ31 (0x3f800000u), 0x7fffffff);
    BOOST_CHECK_EQUAL (virtualcable::floatToQ31 (0xbf800000u), -0x80000000);
    BOOST_CHECK_EQUAL (virtualcable::floatToQ31 (0x7f800000u), 0x7fffffff);
    BOOST_CHECK_EQUAL (virtualcable::floatToQ31 (0xff800000u), -0x80000000);
    BOOST_CHECK_EQUAL (virtualcable::floatToQ31 (0x7fc00000u), 0);

    const unsigned char negative24[] { 0x00, 0x00, 0x80 };
    BOOST_CHECK_EQUAL (virtualcable::pcmToQ31 (negative24, 24), -0x80000000);
    unsigned char encoded24[3] = {};
    virtualcable::q31ToPcm (encoded24, 24, -0x80000000);
    BOOST_CHECK_EQUAL_COLLECTIONS (std::begin (encoded24), std::end (encoded24),
                                   std::begin (negative24), std::end (negative24));
}

BOOST_AUTO_TEST_CASE (ResamplesAndCorrectsRateFromQueueOccupancy)
{
    virtualcable::PcmStreamState state;
    virtualcable::resetPcmStream (state, 1, 64);
    state.renderRate = 48000;
    state.captureRate = 96000;
    state.writePosition = 64;
    state.readPosition = static_cast<std::uint64_t> (48) << 32;
    state.primed = true;
    BOOST_CHECK_EQUAL (virtualcable::pcmStreamStep (state, 0), 0x80000000ull);

    const auto nominal = virtualcable::pcmStreamStep (state, 0);
    state.readPosition = static_cast<std::uint64_t> (32) << 32;
    BOOST_CHECK_GT (virtualcable::pcmStreamStep (state, 0), nominal);
    state.readPosition = static_cast<std::uint64_t> (64) << 32;
    BOOST_CHECK_LT (virtualcable::pcmStreamStep (state, 0), nominal);

    virtualcable::PcmStreamFormat format;
    format.sampleRate = 48000;
    format.channels = 1;
    format.bitsPerSample = 16;
    std::vector<unsigned char> input (64 * 2);
    for (std::size_t frame = 0; frame < 64; ++frame)
        putPcmSample (input, frame, 16, static_cast<std::int64_t> (frame) * 256);
    std::vector<std::uint32_t> storage (64, 0);
    virtualcable::clearPcmStream (state);
    virtualcable::writePcmStream (state, storage.data(), input.data(),
                                  static_cast<std::uint32_t> (input.size()), format);
    format.sampleRate = 96000;
    state.readPosition = static_cast<std::uint64_t> (40) << 32;
    state.primed = true;
    std::vector<unsigned char> output (8 * 2);
    virtualcable::readPcmStream (state, storage.data(), output.data(),
                                 static_cast<std::uint32_t> (output.size()), format);
    for (std::size_t frame = 0; frame < 8; ++frame)
    {
        const auto actual = getPcmSample (output, frame, 16);
        const auto expected = static_cast<std::int64_t> (40 * 256 + frame * 128);
        BOOST_CHECK_LE (actual > expected ? actual - expected : expected - actual, 2);
    }
}

BOOST_AUTO_TEST_CASE (BufferAdaptiveResamplingPreventsLongTermDrift)
{
    constexpr std::uint32_t rates[] { 22050, 44100, 48000, 96000 };
    for (const auto renderRate : rates)
        for (const auto captureRate : rates)
            checkDriftCompensation (renderRate, captureRate);
}

#ifdef _WIN32
BOOST_AUTO_TEST_CASE (ParsesJuceUuidIdentifiers)
{
    const auto identifier = "69455ba12ba74cf38b36958f7d065e4b";
    const auto parsed = virtualcable::guidFromString (identifier);
    BOOST_REQUIRE (parsed.has_value());
    BOOST_CHECK_EQUAL (virtualcable::guidToString (*parsed),
                       "{69455BA1-2BA7-4CF3-8B36-958F7D065E4B}");

    const auto canonical = virtualcable::guidFromString (virtualcable::guidToString (*parsed));
    BOOST_REQUIRE (canonical.has_value());
    BOOST_CHECK (IsEqualGUID (*parsed, *canonical));
    BOOST_CHECK (! virtualcable::guidFromString ("not-a-guid").has_value());
}

BOOST_AUTO_TEST_CASE (EnumeratesInstalledWasapiCables)
{
    const auto cables = virtualcable::readInstalledCables();
    BOOST_TEST_MESSAGE ("Installed WASAPI cables: " << cables.size());
    for (size_t index = 0; index < cables.size(); ++index)
    {
        const auto& cable = cables[index];
        BOOST_CHECK (! cable.name.empty());
        BOOST_CHECK (! cable.identifier.empty());
        BOOST_CHECK (cable.channels > 0 && cable.channels <= 256);
        for (size_t other = index + 1; other < cables.size(); ++other)
            BOOST_CHECK (! IsEqualGUID (cable.classId, cables[other].classId));
    }
}

BOOST_AUTO_TEST_CASE (EnumeratesInstalledAsioCables)
{
    const auto cables = virtualcable::asio::readInstalledCables();
    BOOST_TEST_MESSAGE ("Installed ASIO cables: " << cables.size());
    for (size_t index = 0; index < cables.size(); ++index)
    {
        const auto& cable = cables[index];
        BOOST_CHECK (! cable.name.empty());
        BOOST_CHECK (! cable.identifier.empty());
        BOOST_CHECK (cable.channels > 0 && cable.channels <= 256);
        for (size_t other = index + 1; other < cables.size(); ++other)
            BOOST_CHECK (! IsEqualGUID (cable.classId, cables[other].classId));
    }
}

BOOST_AUTO_TEST_CASE (NamesWasapiEndpointsByDirection)
{
    BOOST_CHECK (virtualcable::cableEndpointDescription (L"VC01", true) == L"Element in 01");
    BOOST_CHECK (virtualcable::cableEndpointDescription (L"VC01", false) == L"Element out 01");
    BOOST_CHECK (virtualcable::cableEndpointDescription (L"VC128", true) == L"Element in 128");
    BOOST_CHECK (virtualcable::cableEndpointDescription (L"Studio", false) == L"Element out");
}

BOOST_AUTO_TEST_CASE (ParsesAsioJuceUuidIdentifiers)
{
    const auto identifier = "69455ba12ba74cf38b36958f7d065e4b";
    const auto parsed = virtualcable::asio::guidFromString (identifier);
    BOOST_REQUIRE (parsed.has_value());
    BOOST_CHECK (juce::String (virtualcable::asio::guidToString (*parsed))
                     .equalsIgnoreCase ("{69455BA1-2BA7-4CF3-8B36-958F7D065E4B}"));
    BOOST_CHECK (! virtualcable::asio::guidFromString ("not-a-guid").has_value());
}

BOOST_AUTO_TEST_CASE (SharesAudioBetweenElementAndClient)
{
    const auto identifier = juce::Uuid().toString().toStdString();
    virtualcable::SharedMemory elementMemory, clientMemory;
    std::string error;
    BOOST_REQUIRE_MESSAGE (elementMemory.open (identifier, 2, true, &error), error);
    BOOST_REQUIRE_MESSAGE (clientMemory.open (identifier, 2, false, &error), error);
    BOOST_REQUIRE (elementMemory.connectElement());
    BOOST_REQUIRE (clientMemory.connectClient());
    BOOST_CHECK (elementMemory.isClientConnected());
    BOOST_CHECK (clientMemory.isElementConnected());

    float samples[3] { 0.25f, -0.5f, 0.75f };
    const float* input[] { samples, samples };
    BOOST_REQUIRE (virtualcable::writeRing (*clientMemory.data(),
                                            clientMemory.data()->hostToElement,
                                            virtualcable::hostToElementData (clientMemory.data()),
                                            input,
                                            2,
                                            3));

    float outputSamples[3] = {};
    float* output[] { outputSamples, outputSamples };
    BOOST_REQUIRE (virtualcable::readRing (*elementMemory.data(),
                                          elementMemory.data()->hostToElement,
                                          virtualcable::hostToElementData (elementMemory.data()),
                                          output,
                                          2,
                                          3));
    for (int frame = 0; frame < 3; ++frame)
        BOOST_CHECK_EQUAL (outputSamples[frame], samples[frame]);

    clientMemory.close();
    BOOST_CHECK (! elementMemory.isClientConnected());
    elementMemory.close();
}

BOOST_AUTO_TEST_CASE (ReclaimsClientAfterProcessExits)
{
    const auto identifier = juce::Uuid().toString().toStdString();
    virtualcable::SharedMemory elementMemory, clientMemory;
    std::string error;
    BOOST_REQUIRE_MESSAGE (elementMemory.open (identifier, 2, true, &error), error);
    BOOST_REQUIRE (elementMemory.connectElement());
    elementMemory.data()->clientPid.store (0xfffffff0u);

    BOOST_REQUIRE_MESSAGE (clientMemory.open (identifier, 2, false, &error), error);
    BOOST_REQUIRE_MESSAGE (clientMemory.connectClient (&error), error);
    BOOST_CHECK (elementMemory.isClientConnected());

    clientMemory.close();
    elementMemory.close();
}
#endif

BOOST_AUTO_TEST_SUITE_END()
