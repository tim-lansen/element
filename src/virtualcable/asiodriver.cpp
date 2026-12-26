// Copyright 2026 Kushview, LLC <info@kushview.net>
// SPDX-License-Identifier: GPL-3.0-or-later

#ifdef _WIN32

    #ifndef NOMINMAX
        #define NOMINMAX
    #endif

    #include "virtualcable/asioregistry.hpp"
    #include "virtualcable/sharedmemory.hpp"

    #include <iasiodrv.h>

    #include <avrt.h>
    #include <objbase.h>

    #include <algorithm>
    #include <atomic>
    #include <cmath>
    #include <cstring>
    #include <memory>
    #include <string>
    #include <thread>
    #include <vector>

namespace {

using CableConfiguration = element::virtualcable::asio::AsioCableConfiguration;
using element::virtualcable::SharedMemory;

std::atomic<long> objectCount { 0 };
std::atomic<long> serverLocks { 0 };

void copyText (char* destination, std::size_t size, const std::string& source)
{
    if (destination == nullptr || size == 0)
        return;
    std::strncpy (destination, source.c_str(), size - 1);
    destination[size - 1] = '\0';
}

std::string narrow (const std::wstring& value)
{
    if (value.empty())
        return {};
    const auto count = WideCharToMultiByte (CP_UTF8, 0, value.data(), static_cast<int> (value.size()), nullptr, 0, nullptr, nullptr);
    std::string result (static_cast<std::size_t> (count), '\0');
    WideCharToMultiByte (CP_UTF8, 0, value.data(), static_cast<int> (value.size()), result.data(), count, nullptr, nullptr);
    return result;
}

std::int64_t fromAsio (const ASIOSamples& value)
{
    return (static_cast<std::int64_t> (value.hi) << 32) | value.lo;
}

std::int64_t fromAsio (const ASIOTimeStamp& value)
{
    return (static_cast<std::int64_t> (value.hi) << 32) | value.lo;
}

template <typename Value>
void toAsio (Value& destination, std::int64_t source)
{
    const auto bits = static_cast<std::uint64_t> (source);
    destination.hi = static_cast<unsigned long> (bits >> 32);
    destination.lo = static_cast<unsigned long> (bits & 0xffffffffu);
}

class VirtualCableDriver final : public IASIO
{
public:
    explicit VirtualCableDriver (const CableConfiguration& cableConfiguration)
        : configuration (cableConfiguration)
    {
        objectCount.fetch_add (1, std::memory_order_relaxed);
    }

    ~VirtualCableDriver()
    {
        disposeBuffers();
        memory.close();
        objectCount.fetch_sub (1, std::memory_order_relaxed);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface (REFIID riid, void** object) override
    {
        if (object == nullptr)
            return E_POINTER;
        if (riid == IID_IUnknown || IsEqualIID (riid, configuration.classId))
        {
            *object = static_cast<IASIO*> (this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return static_cast<ULONG> (references.fetch_add (1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const auto remaining = references.fetch_sub (1, std::memory_order_acq_rel) - 1;
        if (remaining == 0)
            delete this;
        return static_cast<ULONG> (remaining);
    }

    ASIOBool init (void* systemHandle) override
    {
        systemWindow = static_cast<HWND> (systemHandle);
        std::string error;
        if (! memory.open (configuration.identifier, configuration.channels, true, &error)
            || ! memory.connectClient (&error))
        {
            copyText (errorMessage, std::size (errorMessage), error);
            memory.close();
            return ASIOFalse;
        }

        memory.data()->sampleRate.store (static_cast<std::uint32_t> (std::lround (sampleRate)), std::memory_order_release);
        copyText (errorMessage, std::size (errorMessage), "Element Virtual Cable is ready");
        return ASIOTrue;
    }

    void getDriverName (char* name) override
    {
        copyText (name, 32, narrow (configuration.name));
    }

    long getDriverVersion() override
    {
        return 1;
    }

    void getErrorMessage (char* string) override
    {
        copyText (string, 124, errorMessage);
    }

    ASIOError start() override
    {
        if (running.load (std::memory_order_acquire))
            return ASE_OK;
        if (bufferInfos.empty() || callbacks.bufferSwitch == nullptr || ! memory.isOpen())
            return ASE_InvalidMode;

        stopEvent = CreateEventW (nullptr, TRUE, FALSE, nullptr);
        if (stopEvent == nullptr)
            return ASE_HWMalfunction;

        doubleBufferIndex = 0;
        samplePosition.store (0, std::memory_order_release);
        running.store (true, std::memory_order_release);
        worker = std::thread ([this] { run(); });
        return ASE_OK;
    }

    ASIOError stop() override
    {
        running.store (false, std::memory_order_release);
        if (stopEvent != nullptr)
            SetEvent (stopEvent);
        if (worker.joinable())
            worker.join();
        if (stopEvent != nullptr)
        {
            CloseHandle (stopEvent);
            stopEvent = nullptr;
        }
        return ASE_OK;
    }

    ASIOError getChannels (long* inputs, long* outputs) override
    {
        if (inputs == nullptr || outputs == nullptr)
            return ASE_InvalidParameter;
        *inputs = *outputs = static_cast<long> (configuration.channels);
        return ASE_OK;
    }

    ASIOError getLatencies (long* inputLatency, long* outputLatency) override
    {
        if (inputLatency == nullptr || outputLatency == nullptr)
            return ASE_InvalidParameter;
        *inputLatency = *outputLatency = bufferSize * 2;
        return ASE_OK;
    }

    ASIOError getBufferSize (long* minimum, long* maximum, long* preferred, long* granularity) override
    {
        if (minimum == nullptr || maximum == nullptr || preferred == nullptr || granularity == nullptr)
            return ASE_InvalidParameter;
        *minimum = 32;
        *maximum = 2048;
        *preferred = 256;
        *granularity = -1;
        return ASE_OK;
    }

    ASIOError canSampleRate (ASIOSampleRate requestedRate) override
    {
        static constexpr double rates[] { 22050.0, 32000.0, 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 };
        for (const auto rate : rates)
            if (std::abs (requestedRate - rate) < 0.5)
                return ASE_OK;
        return ASE_NotPresent;
    }

    ASIOError getSampleRate (ASIOSampleRate* currentRate) override
    {
        if (currentRate == nullptr)
            return ASE_InvalidParameter;
        *currentRate = sampleRate;
        return ASE_OK;
    }

    ASIOError setSampleRate (ASIOSampleRate requestedRate) override
    {
        if (running.load (std::memory_order_acquire))
            return ASE_InvalidMode;
        if (canSampleRate (requestedRate) != ASE_OK)
            return ASE_NotPresent;
        sampleRate = requestedRate;
        if (memory.isOpen())
            memory.data()->sampleRate.store (static_cast<std::uint32_t> (std::lround (sampleRate)), std::memory_order_release);
        return ASE_OK;
    }

    ASIOError getClockSources (ASIOClockSource* clocks, long* numSources) override
    {
        if (numSources == nullptr)
            return ASE_InvalidParameter;
        if (clocks != nullptr && *numSources > 0)
        {
            clocks[0].index = 0;
            clocks[0].associatedChannel = -1;
            clocks[0].associatedGroup = -1;
            clocks[0].isCurrentSource = ASIOTrue;
            copyText (clocks[0].name, std::size (clocks[0].name), "Internal");
        }
        *numSources = 1;
        return ASE_OK;
    }

    ASIOError setClockSource (long reference) override
    {
        return reference == 0 ? ASE_OK : ASE_NotPresent;
    }

    ASIOError getSamplePosition (ASIOSamples* position, ASIOTimeStamp* timestamp) override
    {
        if (position == nullptr || timestamp == nullptr)
            return ASE_InvalidParameter;
        toAsio (*position, samplePosition.load (std::memory_order_acquire));
        toAsio (*timestamp, timestampNanoseconds());
        return ASE_OK;
    }

    ASIOError getChannelInfo (ASIOChannelInfo* info) override
    {
        if (info == nullptr || info->channel < 0 || static_cast<std::uint32_t> (info->channel) >= configuration.channels)
            return ASE_InvalidParameter;
        info->channelGroup = 0;
        info->type = ASIOSTFloat32LSB;
        info->isActive = ASIOFalse;
        for (const auto& buffer : bufferInfos)
            if (buffer.channelNum == info->channel && buffer.isInput == info->isInput)
                info->isActive = ASIOTrue;
        const auto name = std::string (info->isInput ? "Input " : "Output ") + std::to_string (info->channel + 1);
        copyText (info->name, std::size (info->name), name);
        return ASE_OK;
    }

    ASIOError createBuffers (ASIOBufferInfo* infos, long numChannels, long requestedBufferSize, ASIOCallbacks* newCallbacks) override
    {
        if (infos == nullptr || newCallbacks == nullptr || newCallbacks->bufferSwitch == nullptr || numChannels <= 0)
            return ASE_InvalidParameter;
        if (requestedBufferSize < 32 || requestedBufferSize > 2048 || (requestedBufferSize & (requestedBufferSize - 1)) != 0)
            return ASE_InvalidMode;

        disposeBuffers();
        bufferSize = requestedBufferSize;
        callbacks = *newCallbacks;
        try
        {
            inputScratch.resize (static_cast<std::size_t> (configuration.channels) * bufferSize, 0.0f);
            outputScratch.resize (inputScratch.size(), 0.0f);
            inputPointers.resize (static_cast<std::size_t> (configuration.channels));
            outputPointers.resize (inputPointers.size());
            for (long index = 0; index < numChannels; ++index)
            {
                if (infos[index].channelNum < 0 || static_cast<std::uint32_t> (infos[index].channelNum) >= configuration.channels)
                {
                    disposeBuffers();
                    return ASE_InvalidParameter;
                }
                for (int half = 0; half < 2; ++half)
                {
                    auto buffer = std::make_unique<float[]> (static_cast<std::size_t> (bufferSize));
                    infos[index].buffers[half] = buffer.get();
                    allocations.push_back (std::move (buffer));
                }
                bufferInfos.push_back (infos[index]);
            }
        }
        catch (...)
        {
            disposeBuffers();
            return ASE_NoMemory;
        }

        timeInfoMode = callbacks.asioMessage != nullptr
                       && callbacks.bufferSwitchTimeInfo != nullptr
                       && callbacks.asioMessage (kAsioSupportsTimeInfo, 0, nullptr, nullptr) == 1;
        if (memory.isOpen())
            memory.data()->sampleRate.store (static_cast<std::uint32_t> (std::lround (sampleRate)), std::memory_order_release);
        return ASE_OK;
    }

    ASIOError disposeBuffers() override
    {
        stop();
        bufferInfos.clear();
        allocations.clear();
        inputScratch.clear();
        outputScratch.clear();
        timeInfoMode = false;
        return ASE_OK;
    }

    ASIOError controlPanel() override
    {
        return ASE_NotPresent;
    }

    ASIOError future (long selector, void*) override
    {
        return selector == kAsioCanTimeInfo ? ASE_SUCCESS : ASE_NotPresent;
    }

    ASIOError outputReady() override
    {
        return ASE_OK;
    }

private:
    CableConfiguration configuration;
    SharedMemory memory;
    HWND systemWindow = nullptr;
    std::atomic<long> references { 1 };
    char errorMessage[124] = "Element Virtual Cable is not initialized";

    ASIOCallbacks callbacks {};
    std::vector<ASIOBufferInfo> bufferInfos;
    std::vector<std::unique_ptr<float[]>> allocations;
    std::vector<float> inputScratch, outputScratch;
    std::vector<float*> inputPointers, outputPointers;
    double sampleRate = element::virtualcable::defaultSampleRate;
    long bufferSize = 256;
    bool timeInfoMode = false;
    long doubleBufferIndex = 0;
    std::atomic<std::int64_t> samplePosition { 0 };

    std::atomic<bool> running { false };
    std::thread worker;
    HANDLE stopEvent = nullptr;

    static std::int64_t timestampNanoseconds()
    {
        LARGE_INTEGER counter, frequency;
        QueryPerformanceCounter (&counter);
        QueryPerformanceFrequency (&frequency);
        const auto nanoseconds = static_cast<long double> (counter.QuadPart) * 1000000000.0L
                                 / static_cast<long double> (frequency.QuadPart);
        return static_cast<std::int64_t> (nanoseconds);
    }

    void run()
    {
        DWORD taskIndex = 0;
        auto* task = AvSetMmThreadCharacteristicsW (L"Pro Audio", &taskIndex);
        HANDLE timer = CreateWaitableTimerExW (nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (timer == nullptr)
            timer = CreateWaitableTimerW (nullptr, FALSE, nullptr);
        if (timer == nullptr)
        {
            running.store (false, std::memory_order_release);
            if (task != nullptr)
                AvRevertMmThreadCharacteristics (task);
            return;
        }

        HANDLE events[] { stopEvent, timer };
        while (running.load (std::memory_order_acquire))
        {
            const auto seconds = static_cast<double> (bufferSize) / sampleRate;
            LARGE_INTEGER due;
            due.QuadPart = -std::max<LONGLONG> (1, static_cast<LONGLONG> (seconds * 10000000.0));
            SetWaitableTimer (timer, &due, 0, nullptr, nullptr, FALSE);
            process();
            WaitForMultipleObjects (2, events, FALSE, INFINITE);
        }

        CloseHandle (timer);
        if (task != nullptr)
            AvRevertMmThreadCharacteristics (task);
    }

    void process() noexcept
    {
        auto* header = memory.data();
        if (header == nullptr)
            return;

        const auto channels = static_cast<int> (configuration.channels);
        for (int channel = 0; channel < channels; ++channel)
        {
            inputPointers[channel] = inputScratch.data() + static_cast<std::size_t> (channel) * bufferSize;
            outputPointers[channel] = outputScratch.data() + static_cast<std::size_t> (channel) * bufferSize;
        }

        const auto elementConnected = memory.isElementConnected();
        element::virtualcable::readRing (*header,
                                         header->elementToHost,
                                         element::virtualcable::elementToHostData (header),
                                         inputPointers.data(),
                                         channels,
                                         bufferSize);
        if (! elementConnected)
            std::fill (inputScratch.begin(), inputScratch.end(), 0.0f);

        for (const auto& info : bufferInfos)
            if (info.isInput)
                std::copy_n (inputPointers[info.channelNum], bufferSize, static_cast<float*> (info.buffers[doubleBufferIndex]));

        if (timeInfoMode)
        {
            ASIOTime time {};
            time.timeInfo.speed = 1.0;
            time.timeInfo.sampleRate = sampleRate;
            time.timeInfo.flags = kSystemTimeValid | kSamplePositionValid | kSampleRateValid;
            toAsio (time.timeInfo.systemTime, timestampNanoseconds());
            toAsio (time.timeInfo.samplePosition, samplePosition.load (std::memory_order_relaxed));
            callbacks.bufferSwitchTimeInfo (&time, doubleBufferIndex, ASIOFalse);
        }
        else
        {
            callbacks.bufferSwitch (doubleBufferIndex, ASIOFalse);
        }

        std::fill (outputScratch.begin(), outputScratch.end(), 0.0f);
        for (const auto& info : bufferInfos)
            if (! info.isInput)
                std::copy_n (static_cast<const float*> (info.buffers[doubleBufferIndex]), bufferSize, outputPointers[info.channelNum]);
        if (elementConnected)
            element::virtualcable::writeRing (*header,
                                              header->hostToElement,
                                              element::virtualcable::hostToElementData (header),
                                              outputPointers.data(),
                                              channels,
                                              bufferSize);

        samplePosition.fetch_add (bufferSize, std::memory_order_release);
        doubleBufferIndex = 1 - doubleBufferIndex;
    }
};

class DriverFactory final : public IClassFactory
{
public:
    explicit DriverFactory (const GUID& classId) : configuration (*element::virtualcable::asio::readConfiguration (classId))
    {
        objectCount.fetch_add (1, std::memory_order_relaxed);
    }

    ~DriverFactory()
    {
        objectCount.fetch_sub (1, std::memory_order_relaxed);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface (REFIID riid, void** object) override
    {
        if (object == nullptr)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IClassFactory)
        {
            *object = static_cast<IClassFactory*> (this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return static_cast<ULONG> (references.fetch_add (1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const auto remaining = references.fetch_sub (1, std::memory_order_acq_rel) - 1;
        if (remaining == 0)
            delete this;
        return static_cast<ULONG> (remaining);
    }

    HRESULT STDMETHODCALLTYPE CreateInstance (IUnknown* outer, REFIID riid, void** object) override
    {
        if (object == nullptr)
            return E_POINTER;
        *object = nullptr;
        if (outer != nullptr)
            return CLASS_E_NOAGGREGATION;
        auto* driver = new (std::nothrow) VirtualCableDriver (configuration);
        if (driver == nullptr)
            return E_OUTOFMEMORY;
        const auto result = driver->QueryInterface (riid, object);
        driver->Release();
        return result;
    }

    HRESULT STDMETHODCALLTYPE LockServer (BOOL lock) override
    {
        serverLocks.fetch_add (lock ? 1 : -1, std::memory_order_acq_rel);
        return S_OK;
    }

private:
    CableConfiguration configuration;
    std::atomic<long> references { 1 };
};

} // namespace

STDAPI DllGetClassObject (REFCLSID classId, REFIID interfaceId, void** object)
{
    if (object == nullptr)
        return E_POINTER;
    *object = nullptr;
    if (! element::virtualcable::asio::readConfiguration (classId).has_value())
        return CLASS_E_CLASSNOTAVAILABLE;

    auto* factory = new (std::nothrow) DriverFactory (classId);
    if (factory == nullptr)
        return E_OUTOFMEMORY;
    const auto result = factory->QueryInterface (interfaceId, object);
    factory->Release();
    return result;
}

STDAPI DllCanUnloadNow()
{
    return objectCount.load (std::memory_order_acquire) == 0 && serverLocks.load (std::memory_order_acquire) == 0 ? S_OK : S_FALSE;
}

BOOL WINAPI DllMain (HINSTANCE instance, DWORD reason, void*)
{
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls (instance);
    return TRUE;
}

#endif
