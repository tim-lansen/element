// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine/multidevice.hpp"
#include "engine/virtualcablebridge.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace element {

using namespace juce;

struct MultiDeviceAudioIODevice::Slot
{
    AudioDeviceConfiguration configuration;
    String inputIdentifier;
    String outputIdentifier;
    std::unique_ptr<AudioIODevice> device;
    std::unique_ptr<SlotCallback> callback;
    ResamplingFifo inputFifo, outputFifo;
    std::unique_ptr<VirtualCableBridge> externalCable;
    AudioBuffer<float> inputBuffer, outputBuffer, virtualHistory;
    int inputOffset = 0;
    int outputOffset = 0;
    int numInputs = 0;
    int numOutputs = 0;

    bool isVirtual() const noexcept { return configuration.isVirtual(); }
    bool isAsioCable() const noexcept { return configuration.isAsioCable(); }
};

class MultiDeviceAudioIODevice::SlotCallback final : public AudioIODeviceCallback
{
public:
    SlotCallback (MultiDeviceAudioIODevice& deviceOwner, Slot& deviceSlot)
        : owner (deviceOwner), slot (deviceSlot) {}

    void audioDeviceIOCallbackWithContext (const float* const* inputs,
                                           int numInputs,
                                           float* const* outputs,
                                           int numOutputs,
                                           int numSamples,
                                           const AudioIODeviceCallbackContext& context) override
    {
        if (&slot == owner.master)
            owner.processMaster (slot, inputs, outputs, numSamples, context);
        else
            owner.processSecondary (slot, inputs, numInputs, outputs, numOutputs, numSamples);
    }

    void audioDeviceAboutToStart (AudioIODevice*) override
    {
        if (&slot == owner.master)
            if (auto* callback = owner.client.load (std::memory_order_acquire))
                callback->audioDeviceAboutToStart (&owner);
    }

    void audioDeviceStopped() override
    {
        if (&slot == owner.master)
            if (auto* callback = owner.client.load (std::memory_order_acquire))
                callback->audioDeviceStopped();
    }

    void audioDeviceError (const String& errorMessage) override
    {
        owner.reportError (slot.configuration.getDisplayName() + ": " + errorMessage);
    }

private:
    MultiDeviceAudioIODevice& owner;
    Slot& slot;
};

MultiDeviceAudioIODevice::MultiDeviceAudioIODevice (const std::vector<AudioDeviceConfiguration>& configurations,
                                                    const std::vector<AudioIODeviceType*>& availableTypes)
    : AudioIODevice (DeviceManager::multiDeviceName, DeviceManager::multiDeviceTypeName)
{
    struct PendingConfiguration
    {
        AudioDeviceConfiguration configuration;
        String inputIdentifier;
        String outputIdentifier;
    };

    std::vector<PendingConfiguration> mergedConfigurations;
    mergedConfigurations.reserve (configurations.size());
    for (const auto& configuration : configurations)
        mergedConfigurations.push_back ({ configuration, configuration.identifier, configuration.identifier });

    size_t inputIndex = 0;
    while (inputIndex < mergedConfigurations.size())
    {
        const auto& input = mergedConfigurations[inputIndex];
        const auto& configuration = input.configuration;
        if (! configuration.enabled || ! configuration.hasInput() || configuration.hasOutput())
        {
            ++inputIndex;
            continue;
        }

        bool merged = false;
        for (size_t outputIndex = 0; outputIndex < mergedConfigurations.size(); ++outputIndex)
        {
            const auto& output = mergedConfigurations[outputIndex].configuration;
            if (! output.enabled || output.hasInput() || ! output.hasOutput())
                continue;

            const auto sameVirtualCable = configuration.isVirtual() && output.isVirtual()
                                          && configuration.getVirtualCableIdentifier() == output.getVirtualCableIdentifier();
            const auto samePhysicalDevice = ! configuration.isVirtual() && ! output.isVirtual()
                                            && configuration.typeName == output.typeName
                                            && configuration.inputDeviceName == output.outputDeviceName;
            if (! sameVirtualCable && ! samePhysicalDevice)
                continue;

            auto combined = input;
            combined.configuration.outputDeviceName = output.outputDeviceName;
            combined.configuration.outputChannels = output.outputChannels;
            combined.configuration.useDefaultOutputChannels = output.useDefaultOutputChannels;
            combined.outputIdentifier = mergedConfigurations[outputIndex].outputIdentifier;

            const auto mergedIndex = std::min (inputIndex, outputIndex);
            mergedConfigurations[mergedIndex] = std::move (combined);
            mergedConfigurations.erase (mergedConfigurations.begin()
                                        + static_cast<std::ptrdiff_t> (std::max (inputIndex, outputIndex)));
            inputIndex = mergedIndex;
            merged = true;
            break;
        }

        if (! merged)
            ++inputIndex;
    }

    for (const auto& pending : mergedConfigurations)
    {
        const auto& configuration = pending.configuration;
        if (! configuration.enabled)
            continue;

        auto slot = std::make_unique<Slot>();
        slot->configuration = configuration;
        slot->inputIdentifier = pending.inputIdentifier;
        slot->outputIdentifier = pending.outputIdentifier;

        if (slot->isAsioCable())
        {
            slot->numInputs = configuration.hasInput() ? jmax (1, configuration.virtualChannels) : 0;
            slot->numOutputs = configuration.hasOutput() ? jmax (1, configuration.virtualChannels) : 0;
        }
        else
        {
            AudioIODeviceType* type = nullptr;
            const auto hostTypeName = slot->isVirtual() ? String ("Windows Audio") : configuration.typeName;
            for (auto* candidate : availableTypes)
            {
                if (candidate != nullptr && candidate->getTypeName() == hostTypeName)
                {
                    type = candidate;
                    break;
                }
            }

            if (type == nullptr)
                continue;

            auto outputName = configuration.outputDeviceName;
            auto inputName = configuration.inputDeviceName;
            if (! type->hasSeparateInputsAndOutputs())
            {
                if (outputName.isEmpty())
                    outputName = inputName;
                if (inputName.isEmpty())
                    inputName = outputName;
            }

            slot->device.reset (type->createDevice (outputName, inputName));
            if (slot->device == nullptr)
                continue;

            slot->numInputs = configuration.hasInput() ? slot->device->getInputChannelNames().size() : 0;
            slot->numOutputs = configuration.hasOutput() ? slot->device->getOutputChannelNames().size() : 0;
        }

        slot->callback = std::make_unique<SlotCallback> (*this, *slot);
        slot->inputOffset = inputNames.size();
        slot->outputOffset = outputNames.size();

        for (int channel = 0; channel < slot->numInputs; ++channel)
        {
            const auto channelName = slot->isAsioCable()
                                         ? String ("Channel ") + String (channel + 1)
                                         : slot->device->getInputChannelNames()[channel];
            inputNames.add (slot->configuration.getDisplayName() + " / " + channelName);
        }

        for (int channel = 0; channel < slot->numOutputs; ++channel)
        {
            const auto channelName = slot->isAsioCable()
                                         ? String ("Channel ") + String (channel + 1)
                                         : slot->device->getOutputChannelNames()[channel];
            outputNames.add (slot->configuration.getDisplayName() + " / " + channelName);
        }

        if (slot->isVirtual())
        {
            for (int channel = 0; channel < slot->numInputs; ++channel)
                defaultInputChannels.setBit (slot->inputOffset + channel);
            for (int channel = 0; channel < slot->numOutputs; ++channel)
                defaultOutputChannels.setBit (slot->outputOffset + channel);
        }
        else
        {
            for (int channel = 0; channel < slot->numInputs; ++channel)
            {
                const auto enabled = configuration.useDefaultInputChannels || configuration.inputChannels[channel];
                if (enabled)
                    defaultInputChannels.setBit (slot->inputOffset + channel);
            }
            for (int channel = 0; channel < slot->numOutputs; ++channel)
            {
                const auto enabled = configuration.useDefaultOutputChannels || configuration.outputChannels[channel];
                if (enabled)
                    defaultOutputChannels.setBit (slot->outputOffset + channel);
            }
        }

        slots.push_back (std::move (slot));
    }

    for (auto& slot : slots)
    {
        if (slot->isAsioCable())
            continue;

        auto rates = slot->device->getAvailableSampleRates();
        if (sampleRates.isEmpty())
            sampleRates = rates;
        else
            for (int i = sampleRates.size(); --i >= 0;)
                if (! rates.contains (sampleRates[i]))
                    sampleRates.remove (i);

        if (bufferSizes.isEmpty())
            bufferSizes = slot->device->getAvailableBufferSizes();
    }

    if (sampleRates.isEmpty())
        sampleRates.addArray ({ 44100.0, 48000.0 });
    if (bufferSizes.isEmpty())
        bufferSizes.addArray ({ 128, 256, 512, 1024 });
}

MultiDeviceAudioIODevice::~MultiDeviceAudioIODevice()
{
    close();
}

Array<double> MultiDeviceAudioIODevice::getAvailableSampleRates()
{
    return sampleRates;
}

Array<int> MultiDeviceAudioIODevice::getAvailableBufferSizes()
{
    return bufferSizes;
}

int MultiDeviceAudioIODevice::getDefaultBufferSize()
{
    for (auto& slot : slots)
        if (! slot->isAsioCable())
            return slot->device->getDefaultBufferSize();
    return 512;
}

BigInteger MultiDeviceAudioIODevice::extractChannels (const BigInteger& source, int offset, int count)
{
    BigInteger result;
    for (int channel = 0; channel < count; ++channel)
        result.setBit (channel, source[offset + channel]);
    return result;
}

int MultiDeviceAudioIODevice::compactChannelIndex (const BigInteger& channels, int fullIndex)
{
    int index = 0;
    for (int channel = 0; channel < fullIndex; ++channel)
        if (channels[channel])
            ++index;
    return index;
}

String MultiDeviceAudioIODevice::open (const BigInteger& requestedInputs,
                                       const BigInteger& requestedOutputs,
                                       double sampleRate,
                                       int bufferSizeSamples)
{
    close();
    lastError.clear();

    for (auto& slot : slots)
    {
        if (slot->isAsioCable())
        {
            for (int channel = 0; channel < slot->numInputs; ++channel)
                activeInputChannels.setBit (slot->inputOffset + channel,
                                              requestedInputs[slot->inputOffset + channel]);
            for (int channel = 0; channel < slot->numOutputs; ++channel)
                activeOutputChannels.setBit (slot->outputOffset + channel,
                                               requestedOutputs[slot->outputOffset + channel]);
            continue;
        }

        const auto inputs = extractChannels (requestedInputs, slot->inputOffset, slot->numInputs);
        const auto outputs = extractChannels (requestedOutputs, slot->outputOffset, slot->numOutputs);
        const auto error = slot->device->open (inputs, outputs, sampleRate, bufferSizeSamples);
        if (error.isNotEmpty())
        {
            slot->device->close();
            reportError (slot->configuration.getDisplayName() + ": " + error);
            continue; // Keep the remaining configured devices usable.
        }

        const auto actualInputs = slot->device->getActiveInputChannels();
        const auto actualOutputs = slot->device->getActiveOutputChannels();
        for (int channel = 0; channel < slot->numInputs; ++channel)
            activeInputChannels.setBit (slot->inputOffset + channel, actualInputs[channel]);
        for (int channel = 0; channel < slot->numOutputs; ++channel)
            activeOutputChannels.setBit (slot->outputOffset + channel, actualOutputs[channel]);
    }

    master = nullptr;
    for (auto& slot : slots)
    {
        if (slot->device != nullptr && slot->device->isOpen())
        {
            master = slot.get();
            break;
        }
    }

    if (master == nullptr)
    {
        const auto error = getLastError();
        close();
        return error.isNotEmpty() ? error : String ("At least one available audio device is required");
    }

    currentSampleRate = master->device->getCurrentSampleRate();
    currentBufferSize = master->device->getCurrentBufferSizeSamples();
    const auto fifoCapacity = nextPowerOfTwo (jmax (4096, currentBufferSize * 16));

    for (auto& slot : slots)
    {
        const auto numInputs = activeInputChannels.getBitRange (slot->inputOffset, slot->numInputs).countNumberOfSetBits();
        const auto numOutputs = activeOutputChannels.getBitRange (slot->outputOffset, slot->numOutputs).countNumberOfSetBits();

        if (slot->isAsioCable())
        {
            slot->inputBuffer.setSize (jmax (1, slot->numInputs), currentBufferSize * 2, false, true, false);
            slot->outputBuffer.setSize (jmax (1, slot->numOutputs), currentBufferSize * 2, false, true, false);
            slot->virtualHistory.setSize (jmax (1, slot->numInputs), currentBufferSize * 2, false, true, false);
            slot->virtualHistory.clear();
            slot->externalCable = std::make_unique<VirtualCableBridge>();
            std::string bridgeError;
            if (! slot->externalCable->open (slot->configuration.getVirtualCableIdentifier(),
                                             jmax (slot->numInputs, slot->numOutputs),
                                             &bridgeError))
            {
                slot->externalCable.reset();
                reportError (slot->configuration.getDisplayName() + ": " + String (bridgeError));
            }
        }
        else if (slot.get() != master)
        {
            slot->inputBuffer.setSize (jmax (1, numInputs), currentBufferSize * 2, false, true, false);
            slot->outputBuffer.setSize (jmax (1, numOutputs), currentBufferSize * 2, false, true, false);
            slot->inputFifo.reset (numInputs, fifoCapacity);
            slot->outputFifo.reset (numOutputs, fifoCapacity);
        }
    }

    // Unavailable secondary devices are represented by missing graph nodes;
    // they must not make JUCE treat the successfully opened aggregate as failed.
    {
        const ScopedLock lock (errorLock);
        lastError.clear();
    }
    rebuildRoutes();
    opened = true;
    return {};
}

void MultiDeviceAudioIODevice::rebuildRoutes()
{
    inputRoutes.clear();
    outputRoutes.clear();

    for (auto& slot : slots)
    {
        const auto activeInputs = extractChannels (activeInputChannels, slot->inputOffset, slot->numInputs);
        const auto activeOutputs = extractChannels (activeOutputChannels, slot->outputOffset, slot->numOutputs);

        for (int channel = 0; channel < slot->numInputs; ++channel)
            if (activeInputs[channel])
                inputRoutes.push_back ({ slot.get(), slot->isAsioCable() ? channel : compactChannelIndex (activeInputs, channel) });

        for (int channel = 0; channel < slot->numOutputs; ++channel)
            if (activeOutputs[channel])
                outputRoutes.push_back ({ slot.get(), slot->isAsioCable() ? channel : compactChannelIndex (activeOutputs, channel) });
    }

    inputPointers.resize (inputRoutes.size());
    outputPointers.resize (outputRoutes.size());
}

void MultiDeviceAudioIODevice::close()
{
    stop();
    opened = false;
    master = nullptr;
    activeInputChannels.clear();
    activeOutputChannels.clear();
    inputRoutes.clear();
    outputRoutes.clear();
    for (auto& slot : slots)
    {
        if (slot->externalCable != nullptr)
            slot->externalCable->close();
        if (slot->device != nullptr)
            slot->device->close();
    }
}

std::vector<AudioDeviceEndpoint> MultiDeviceAudioIODevice::getAudioDeviceEndpoints (bool input) const
{
    std::vector<AudioDeviceEndpoint> endpoints;
    int channelOffset = 0;
    const auto& activeChannels = input ? activeInputChannels : activeOutputChannels;

    for (const auto& slot : slots)
    {
        const auto offset = input ? slot->inputOffset : slot->outputOffset;
        const auto count = input ? slot->numInputs : slot->numOutputs;
        const auto activeCount = activeChannels.getBitRange (offset, count).countNumberOfSetBits();
        if (activeCount > 0)
        {
            const auto& configuration = slot->configuration;
            const auto name = configuration.isVirtual()
                                  ? configuration.getDisplayName() + (input ? " in" : " out")
                                  : (input ? configuration.inputDeviceName : configuration.outputDeviceName);
            endpoints.push_back ({ input ? slot->inputIdentifier : slot->outputIdentifier,
                                   name,
                                   channelOffset,
                                   activeCount });
            channelOffset += activeCount;
        }
    }

    return endpoints;
}

void MultiDeviceAudioIODevice::start (AudioIODeviceCallback* callback)
{
    if (! opened || callback == nullptr || playing)
        return;

    client.store (callback, std::memory_order_release);
    playing = true;

    for (auto& slot : slots)
        if (slot.get() != master && slot->device != nullptr && slot->device->isOpen())
            slot->device->start (slot->callback.get());

    if (master != nullptr)
        master->device->start (master->callback.get());
}

void MultiDeviceAudioIODevice::stop()
{
    if (! playing)
    {
        client.store (nullptr, std::memory_order_release);
        return;
    }

    playing = false;
    if (master != nullptr && master->device != nullptr)
        master->device->stop();

    for (auto& slot : slots)
        if (slot.get() != master && slot->device != nullptr)
            slot->device->stop();

    client.store (nullptr, std::memory_order_release);
}

void MultiDeviceAudioIODevice::processMaster (Slot& masterSlot,
                                              const float* const* inputs,
                                              float* const* outputs,
                                              int numSamples,
                                              const AudioIODeviceCallbackContext& context) noexcept
{
    auto* callback = client.load (std::memory_order_acquire);
    if (callback == nullptr)
        return;

    for (auto& slot : slots)
    {
        if (slot->isAsioCable())
        {
            if (slot->virtualHistory.getNumSamples() < numSamples)
                slot->virtualHistory.setSize (slot->virtualHistory.getNumChannels(), numSamples, false, false, true);
            if (slot->outputBuffer.getNumSamples() < numSamples)
                slot->outputBuffer.setSize (slot->outputBuffer.getNumChannels(), numSamples, false, false, true);
            slot->outputBuffer.clear (0, 0, numSamples);
            if (slot->externalCable != nullptr)
                slot->externalCable->prepareInput (slot->virtualHistory.getArrayOfWritePointers(),
                                                   slot->virtualHistory.getNumChannels(),
                                                   numSamples,
                                                   currentSampleRate);
        }
        else if (slot.get() != master)
        {
            if (slot->inputBuffer.getNumSamples() < numSamples)
                slot->inputBuffer.setSize (slot->inputBuffer.getNumChannels(), numSamples, false, false, true);
            if (slot->outputBuffer.getNumSamples() < numSamples)
                slot->outputBuffer.setSize (slot->outputBuffer.getNumChannels(), numSamples, false, false, true);

            slot->inputFifo.read (slot->inputBuffer.getArrayOfWritePointers(),
                                  slot->inputBuffer.getNumChannels(),
                                  numSamples,
                                  slot->device->getCurrentSampleRate(),
                                  currentSampleRate);
            slot->outputBuffer.clear (0, 0, numSamples);
        }
    }

    for (size_t channel = 0; channel < inputRoutes.size(); ++channel)
    {
        const auto& route = inputRoutes[channel];
        if (route.slot == master)
            inputPointers[channel] = inputs != nullptr ? inputs[route.localChannel] : nullptr;
        else if (route.slot->isAsioCable())
            inputPointers[channel] = route.slot->virtualHistory.getReadPointer (route.localChannel);
        else
            inputPointers[channel] = route.slot->inputBuffer.getReadPointer (route.localChannel);
    }

    for (size_t channel = 0; channel < outputRoutes.size(); ++channel)
    {
        const auto& route = outputRoutes[channel];
        outputPointers[channel] = route.slot == master
                                      ? (outputs != nullptr ? outputs[route.localChannel] : nullptr)
                                      : route.slot->outputBuffer.getWritePointer (route.localChannel);
    }

    callback->audioDeviceIOCallbackWithContext (inputPointers.data(),
                                                static_cast<int> (inputPointers.size()),
                                                outputPointers.data(),
                                                static_cast<int> (outputPointers.size()),
                                                numSamples,
                                                context);

    for (auto& slot : slots)
    {
        if (slot->isAsioCable())
        {
            if (slot->externalCable != nullptr)
                slot->externalCable->sendOutput (slot->outputBuffer.getArrayOfReadPointers(),
                                                 slot->outputBuffer.getNumChannels(),
                                                 numSamples,
                                                 currentSampleRate);

            if (slot->externalCable == nullptr || ! slot->externalCable->isClientConnected())
            {
                const auto channels = jmin (slot->virtualHistory.getNumChannels(), slot->outputBuffer.getNumChannels());
                for (int channel = 0; channel < channels; ++channel)
                    slot->virtualHistory.copyFrom (channel, 0, slot->outputBuffer, channel, 0, numSamples);
            }
        }
        else if (slot.get() != master)
        {
            slot->outputFifo.write (slot->outputBuffer.getArrayOfReadPointers(),
                                    slot->outputBuffer.getNumChannels(),
                                    numSamples);
        }
    }

    ignoreUnused (masterSlot);
}

void MultiDeviceAudioIODevice::processSecondary (Slot& slot,
                                                 const float* const* inputs,
                                                 int numInputs,
                                                 float* const* outputs,
                                                 int numOutputs,
                                                 int numSamples) noexcept
{
    slot.inputFifo.write (inputs, numInputs, numSamples);
    slot.outputFifo.read (outputs,
                          numOutputs,
                          numSamples,
                          currentSampleRate,
                          slot.device->getCurrentSampleRate());
}

String MultiDeviceAudioIODevice::getLastError()
{
    const ScopedLock lock (errorLock);
    return lastError;
}

void MultiDeviceAudioIODevice::reportError (const String& error)
{
    const ScopedLock lock (errorLock);
    lastError = error;
    if (auto* callback = client.load (std::memory_order_acquire))
        callback->audioDeviceError (error);
}

int MultiDeviceAudioIODevice::getCurrentBitDepth()
{
    return master != nullptr ? master->device->getCurrentBitDepth() : 32;
}

int MultiDeviceAudioIODevice::getOutputLatencyInSamples()
{
    return master != nullptr ? master->device->getOutputLatencyInSamples() : 0;
}

int MultiDeviceAudioIODevice::getInputLatencyInSamples()
{
    return master != nullptr ? master->device->getInputLatencyInSamples() : 0;
}

AudioWorkgroup MultiDeviceAudioIODevice::getWorkgroup() const
{
    return master != nullptr ? master->device->getWorkgroup() : AudioWorkgroup();
}

bool MultiDeviceAudioIODevice::hasControlPanel() const
{
    return master != nullptr && master->device->hasControlPanel();
}

bool MultiDeviceAudioIODevice::showControlPanel()
{
    return master != nullptr && master->device->showControlPanel();
}

int MultiDeviceAudioIODevice::getXRunCount() const noexcept
{
    std::uint64_t count = 0;
    for (const auto& slot : slots)
        count += slot->inputFifo.getUnderrunCount() + slot->inputFifo.getOverrunCount()
                 + slot->outputFifo.getUnderrunCount() + slot->outputFifo.getOverrunCount();
    return static_cast<int> (jmin<std::uint64_t> (count, static_cast<std::uint64_t> (std::numeric_limits<int>::max())));
}

MultiDeviceAudioIODeviceType::MultiDeviceAudioIODeviceType (DeviceManager& deviceManager,
                                                            OwnedArray<AudioIODeviceType>& availableTypes)
    : AudioIODeviceType (DeviceManager::multiDeviceTypeName),
      manager (deviceManager)
{
    for (auto* type : availableTypes)
        if (type != nullptr && type != this)
            types.push_back (type);
}

void MultiDeviceAudioIODeviceType::scanForDevices()
{
    for (auto* type : types)
        if (type != nullptr && type != this)
            type->scanForDevices();
}

StringArray MultiDeviceAudioIODeviceType::getDeviceNames (bool) const
{
    return { DeviceManager::multiDeviceName };
}

int MultiDeviceAudioIODeviceType::getDefaultDeviceIndex (bool) const
{
    return 0;
}

int MultiDeviceAudioIODeviceType::getIndexOfDevice (AudioIODevice* device, bool) const
{
    return dynamic_cast<MultiDeviceAudioIODevice*> (device) != nullptr ? 0 : -1;
}

AudioIODevice* MultiDeviceAudioIODeviceType::createDevice (const String&, const String&)
{
    return new MultiDeviceAudioIODevice (manager.getDeviceConfigurations(), types);
}

} // namespace element
