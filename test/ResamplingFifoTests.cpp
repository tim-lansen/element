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
        BOOST_CHECK_CLOSE (output.getSample (0, frame + 1) - output.getSample (0, frame), 1.0f, 1.1f);
        BOOST_CHECK_CLOSE (output.getSample (1, frame + 1) - output.getSample (1, frame), -1.0f, 1.1f);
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

    for (int frame = 0; frame < 15; ++frame)
        BOOST_CHECK_CLOSE (output.getSample (0, frame + 1) - output.getSample (0, frame), 0.5f, 1.0f);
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

BOOST_AUTO_TEST_CASE (QueueFeedbackPreventsLongTermClockDrift)
{
    constexpr int rates[] { 22050, 44100, 48000, 96000 };
    for (const auto renderRate : rates)
    {
        for (const auto captureRate : rates)
        {
            BOOST_TEST_CONTEXT ("render " << renderRate << " Hz, capture " << captureRate << " Hz")
            {
                ResamplingFifo fifo;
                fifo.reset (1, 4096);
                juce::AudioBuffer<float> input (1, renderRate / 50);
                juce::AudioBuffer<float> output (1, captureRate / 50);
                std::uint64_t overruns = 0;
                std::uint64_t underruns = 0;
                for (int block = 0; block < 2000; ++block)
                {
                    for (int frame = 0; frame < input.getNumSamples(); ++frame)
                        input.setSample (0, frame, static_cast<float> ((block * 37 + frame) % 1000) / 1000.0f);
                    fifo.write (input.getArrayOfReadPointers(), 1, input.getNumSamples());
                    fifo.read (output.getArrayOfWritePointers(), 1, output.getNumSamples(),
                               static_cast<double> (renderRate), static_cast<double> (captureRate));
                    if (block == 999)
                    {
                        overruns = fifo.getOverrunCount();
                        underruns = fifo.getUnderrunCount();
                    }
                }

                BOOST_CHECK_EQUAL (fifo.getOverrunCount(), overruns);
                BOOST_CHECK_EQUAL (fifo.getUnderrunCount(), underruns);
                BOOST_CHECK_GE (fifo.getNumReady(), 512);
                BOOST_CHECK_LE (fifo.getNumReady(), 1536);
            }
        }
    }
}

BOOST_AUTO_TEST_SUITE_END()
