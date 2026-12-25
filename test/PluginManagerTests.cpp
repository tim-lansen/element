// SPDX-FileCopyrightText: Copyright (C) Kushview, LLC.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <boost/test/unit_test.hpp>

#include <element/context.hpp>
#include <element/plugins.hpp>

#include "engine/clapprovider.hpp"
#include "testutil.hpp"
#include "utils.hpp"

using namespace element;

BOOST_AUTO_TEST_SUITE (PluginManagerTests)

BOOST_AUTO_TEST_CASE (SupportedFormats)
{
    PluginManager manager;
    for (const auto& supported : Util::compiledAudioPluginFormats())
        BOOST_REQUIRE (! manager.isAudioPluginFormatSupported (supported));

    manager.getNodeFactory().add (new CLAPProvider());
    manager.addDefaultFormats();
    for (const auto& supported : Util::compiledAudioPluginFormats())
        BOOST_REQUIRE_MESSAGE (manager.isAudioPluginFormatSupported (supported), supported.toStdString());
}

BOOST_AUTO_TEST_CASE (InternalDelayVariants)
{
    auto& manager = test::context()->plugins();
    manager.scanInternalPlugins();

    for (const int channels : { 1, 2, 4, 6 })
    {
        const auto identifier = juce::String (EL_NODE_ID_DELAY) + "." + juce::String (channels) + "ch";
        const auto desc = manager.getKnownPlugins().getTypeForFile (identifier);
        BOOST_REQUIRE_MESSAGE (desc != nullptr, identifier.toStdString());
        BOOST_CHECK_EQUAL (desc->name, "Delay " + juce::String (channels) + "ch");
        BOOST_CHECK_EQUAL (desc->numInputChannels, channels);
        BOOST_CHECK_EQUAL (desc->numOutputChannels, channels);
    }
}

BOOST_AUTO_TEST_SUITE_END()
