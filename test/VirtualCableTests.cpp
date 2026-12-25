// SPDX-FileCopyrightText: Copyright (C) Kushview, LLC.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <boost/test/unit_test.hpp>

#include "virtualcable/pcmring.hpp"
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
