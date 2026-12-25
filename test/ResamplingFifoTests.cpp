// SPDX-FileCopyrightText: Copyright (C) Kushview, LLC.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <boost/test/unit_test.hpp>
#include "engine/resamplingfifo.hpp"

using namespace element;

BOOST_AUTO_TEST_SUITE (ResamplingFifoTests)

BOOST_AUTO_TEST_CASE (ReadsMultipleChannelsWithoutResampling)
{
    ResamplingFifo fifo;
    fifo.reset (2, 256);

    juce::AudioBuffer<float> input (2, 64);
    for (int frame = 0; frame < 64; ++frame) {
        input.setSample (0, frame, static_cast<float> (frame));
        input.setSample (1, frame, static_cast<float> (-frame));
    }

    fifo.write (input.getArrayOfReadPointers(), 2, 64);

    juce::AudioBuffer<float> output (2, 64);
    fifo.read (output.getArrayOfWritePointers(), 2, 64, 48000.0, 48000.0);

    for (int frame = 0; frame < 63; ++frame) {
        BOOST_CHECK_CLOSE (output.getSample (0, frame), static_cast<float> (frame), 0.001f);
        BOOST_CHECK_CLOSE (output.getSample (1, frame), static_cast<float> (-frame), 0.001f);
    }
    BOOST_CHECK_EQUAL (fifo.getUnderrunCount(), 0);
}

BOOST_AUTO_TEST_CASE (LinearlyInterpolatesAtHalfSpeed)
{
    ResamplingFifo fifo;
    fifo.reset (1, 256);

    juce::AudioBuffer<float> input (1, 64);
    for (int frame = 0; frame < 64; ++frame)
        input.setSample (0, frame, static_cast<float> (frame));

    fifo.write (input.getArrayOfReadPointers(), 1, 64);

    juce::AudioBuffer<float> output (1, 16);
    fifo.read (output.getArrayOfWritePointers(), 1, 16, 48000.0, 96000.0);

    for (int frame = 0; frame < 16; ++frame)
        BOOST_CHECK_CLOSE (output.getSample (0, frame), frame * 0.5f, 0.001f);
}

BOOST_AUTO_TEST_CASE (ReportsUnderrunsAndProducesSilence)
{
    ResamplingFifo fifo;
    fifo.reset (1, 64);
    juce::AudioBuffer<float> output (1, 32);
    fifo.read (output.getArrayOfWritePointers(), 1, 32, 48000.0, 48000.0);

    BOOST_CHECK_EQUAL (fifo.getUnderrunCount(), 1);
    BOOST_CHECK (output.getMagnitude (0, 0, 32) == 0.0f);
}

BOOST_AUTO_TEST_SUITE_END()
