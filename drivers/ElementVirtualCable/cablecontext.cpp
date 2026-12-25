/*++

Copyright (c) Microsoft Corporation All Rights Reserved
Copyright 2026 Kushview, LLC

Module Name:

    cablecontext.cpp

Abstract:

    Per-device format descriptors and PCM transport for Element virtual cables.
    Based on the Microsoft Simple Audio Sample.

--*/

#include "definitions.h"
#include "endpoints.h"
#include "baseline/Inc/basetopo.h"
#include "minipairs.h"
#include "cablecontext.h"

namespace {

constexpr ULONG CableSampleRate = 48000;
constexpr ULONG CableBytesPerSample = 4;
constexpr USHORT CableContainerBitsPerSample = 32;
constexpr USHORT CableValidBitsPerSample = 32;
constexpr ULONG CableBufferMilliseconds = 50;

DWORD CableChannelMask(_In_ USHORT Channels)
{
    if (Channels == 1)
        return KSAUDIO_SPEAKER_MONO;
    if (Channels == 2)
        return KSAUDIO_SPEAKER_STEREO;
    if (Channels <= 32)
        return static_cast<DWORD>((1ULL << Channels) - 1);
    return KSAUDIO_SPEAKER_DIRECTOUT;
}

VOID InitializeCableFormat(
    _Out_ PKSDATAFORMAT_WAVEFORMATEXTENSIBLE Format,
    _In_ USHORT Channels)
{
    RtlZeroMemory(Format, sizeof(*Format));
    Format->DataFormat.FormatSize = sizeof(*Format);
    Format->DataFormat.MajorFormat = KSDATAFORMAT_TYPE_AUDIO;
    Format->DataFormat.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
    Format->DataFormat.Specifier = KSDATAFORMAT_SPECIFIER_WAVEFORMATEX;
    Format->WaveFormatExt.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    Format->WaveFormatExt.Format.nChannels = Channels;
    Format->WaveFormatExt.Format.nSamplesPerSec = CableSampleRate;
    Format->WaveFormatExt.Format.nBlockAlign = static_cast<USHORT>(Channels * CableBytesPerSample);
    Format->WaveFormatExt.Format.nAvgBytesPerSec = CableSampleRate * Format->WaveFormatExt.Format.nBlockAlign;
    Format->WaveFormatExt.Format.wBitsPerSample = CableContainerBitsPerSample;
    Format->WaveFormatExt.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    Format->WaveFormatExt.Samples.wValidBitsPerSample = CableValidBitsPerSample;
    Format->WaveFormatExt.dwChannelMask = CableChannelMask(Channels);
    Format->WaveFormatExt.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
}

VOID InitializePairs(_Inout_ PCABLE_DEVICE_CONTEXT Context)
{
    // Start with the exact descriptors used by the working Microsoft sample,
    // then rewire their storage to this device and adjust only channel counts.
    RtlCopyMemory(&Context->RenderWaveFilter, &SpeakerWaveMiniportFilterDescriptor,
                  sizeof(Context->RenderWaveFilter));
    RtlCopyMemory(&Context->CaptureWaveFilter, &MicArrayWaveMiniportFilterDescriptor,
                  sizeof(Context->CaptureWaveFilter));
    RtlCopyMemory(Context->RenderPins, SpeakerWaveMiniportPins, sizeof(Context->RenderPins));
    RtlCopyMemory(Context->CapturePins, MicArrayWaveMiniportPins, sizeof(Context->CapturePins));
    RtlCopyMemory(Context->RenderModes, SpeakerHostPinSupportedDeviceModes,
                  sizeof(Context->RenderModes));
    RtlCopyMemory(Context->CaptureModes, MicArrayPinSupportedDeviceModes,
                  sizeof(Context->CaptureModes));
    RtlCopyMemory(Context->RenderPinFormats, SpeakerPinDeviceFormatsAndModes,
                  sizeof(Context->RenderPinFormats));
    RtlCopyMemory(Context->CapturePinFormats, MicArrayPinDeviceFormatsAndModes,
                  sizeof(Context->CapturePinFormats));
    RtlCopyMemory(&Context->RenderStreamRange, SpeakerPinDataRangesStream,
                  sizeof(Context->RenderStreamRange));
    RtlCopyMemory(&Context->CaptureStreamRange, MicArrayPinDataRangesRawStream,
                  sizeof(Context->CaptureStreamRange));
    RtlCopyMemory(&Context->RenderBridgeRange, SpeakerPinDataRangesBridge,
                  sizeof(Context->RenderBridgeRange));
    RtlCopyMemory(&Context->CaptureBridgeRange, MicArrayPinDataRangesBridge,
                  sizeof(Context->CaptureBridgeRange));

    const auto channels = static_cast<USHORT>(Context->Channels);
    InitializeCableFormat(&Context->RenderFormat, channels);
    InitializeCableFormat(&Context->CaptureFormat, channels);
    Context->RenderStreamRange.MaximumChannels = Context->Channels;
    Context->CaptureStreamRange.MaximumChannels = Context->Channels;

    Context->RenderStreamRanges[0] = PKSDATARANGE(&Context->RenderStreamRange);
    Context->RenderStreamRanges[1] = PKSDATARANGE(&PinDataRangeAttributeList);
    Context->CaptureStreamRanges[0] = PKSDATARANGE(&Context->CaptureStreamRange);
    Context->CaptureStreamRanges[1] = PKSDATARANGE(&PinDataRangeAttributeList);
    Context->RenderBridgeRanges[0] = &Context->RenderBridgeRange;
    Context->CaptureBridgeRanges[0] = &Context->CaptureBridgeRange;

    Context->RenderWaveFilter.Pins = Context->RenderPins;
    Context->CaptureWaveFilter.Pins = Context->CapturePins;
    Context->RenderPins[KSPIN_WAVE_RENDER3_SINK_SYSTEM].KsPinDescriptor.DataRanges =
        Context->RenderStreamRanges;
    Context->RenderPins[KSPIN_WAVE_RENDER3_SOURCE].KsPinDescriptor.DataRanges =
        Context->RenderBridgeRanges;
    Context->CapturePins[KSPIN_WAVE_BRIDGE].KsPinDescriptor.DataRanges =
        Context->CaptureBridgeRanges;
    Context->CapturePins[KSPIN_WAVEIN_HOST].KsPinDescriptor.DataRanges =
        Context->CaptureStreamRanges;

    for (ULONG i = 0; i < SIZEOF_ARRAY(Context->RenderModes); ++i)
    {
        Context->RenderModes[i].DefaultFormat = &Context->RenderFormat.DataFormat;
        Context->CaptureModes[i].DefaultFormat = &Context->CaptureFormat.DataFormat;
    }
    Context->RenderPinFormats[KSPIN_WAVE_RENDER3_SINK_SYSTEM].WaveFormats =
        &Context->RenderFormat;
    Context->RenderPinFormats[KSPIN_WAVE_RENDER3_SINK_SYSTEM].ModeAndDefaultFormat =
        Context->RenderModes;
    Context->CapturePinFormats[KSPIN_WAVEIN_HOST].WaveFormats = &Context->CaptureFormat;
    Context->CapturePinFormats[KSPIN_WAVEIN_HOST].ModeAndDefaultFormat = Context->CaptureModes;

    Context->RenderPair = SpeakerMiniports;
    Context->RenderPair.WaveDescriptor = &Context->RenderWaveFilter;
    Context->RenderPair.DeviceMaxChannels = channels;
    Context->RenderPair.PinDeviceFormatsAndModes = Context->RenderPinFormats;

    Context->CapturePair = MicArray1Miniports;
    Context->CapturePair.WaveDescriptor = &Context->CaptureWaveFilter;
    Context->CapturePair.DeviceMaxChannels = channels;
    Context->CapturePair.PinDeviceFormatsAndModes = Context->CapturePinFormats;
}

ULONG ReadChannelCount(_In_ PDEVICE_OBJECT DeviceObject)
{
    PDEVICE_OBJECT pdo = NULL;
    if (!NT_SUCCESS(PcGetPhysicalDeviceObject(DeviceObject, &pdo)))
        return 2;

    HANDLE key = NULL;
    if (!NT_SUCCESS(IoOpenDeviceRegistryKey(pdo, PLUGPLAY_REGKEY_DEVICE, KEY_READ, &key)))
        return 2;

    UNICODE_STRING valueName;
    RtlInitUnicodeString(&valueName, L"Channels");
    struct
    {
        KEY_VALUE_PARTIAL_INFORMATION Info;
        UCHAR Extra[sizeof(ULONG)];
    } value = {};
    ULONG length = 0;
    const auto status = ZwQueryValueKey(
        key, &valueName, KeyValuePartialInformation, &value, sizeof(value), &length);
    ZwClose(key);

    ULONG channels = 2;
    if (NT_SUCCESS(status) && value.Info.Type == REG_DWORD && value.Info.DataLength >= sizeof(ULONG))
        RtlCopyMemory(&channels, value.Info.Data, sizeof(channels));
    return channels >= 1 && channels <= 256 ? channels : 2;
}

} // namespace

NTSTATUS CreateCableDeviceContext(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Out_ PCABLE_DEVICE_CONTEXT* Output)
{
    PAGED_CODE();
    *Output = NULL;

    auto context = new (POOL_FLAG_NON_PAGED, SIMPLEAUDIOSAMPLE_POOLTAG) CABLE_DEVICE_CONTEXT();
    if (context == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    context->Channels = ReadChannelCount(DeviceObject);
    KeInitializeSpinLock(&context->PcmLock);
    const auto bufferBytes = context->Channels * CableSampleRate * CableBytesPerSample
                             * CableBufferMilliseconds / 1000;
    context->PcmBuffer = static_cast<PBYTE>(
        ExAllocatePool2(POOL_FLAG_NON_PAGED, bufferBytes, SIMPLEAUDIOSAMPLE_POOLTAG));
    if (context->PcmBuffer == NULL)
    {
        delete context;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    element::virtualcable::resetPcmRing(context->Pcm, bufferBytes);

    InitializePairs(context);
    *Output = context;
    return STATUS_SUCCESS;
}

VOID DestroyCableDeviceContext(_In_opt_ PCABLE_DEVICE_CONTEXT Context)
{
    PAGED_CODE();
    if (Context == NULL)
        return;
    if (Context->PcmBuffer != NULL)
        ExFreePoolWithTag(Context->PcmBuffer, SIMPLEAUDIOSAMPLE_POOLTAG);
    Context->PcmBuffer = NULL;
    delete Context;
}

VOID CableWritePcm(
    _In_ PCABLE_DEVICE_CONTEXT Context,
    _In_reads_bytes_(Bytes) const BYTE* Source,
    _In_ ULONG Bytes)
{
    KIRQL irql;
    KeAcquireSpinLock(&Context->PcmLock, &irql);
    const auto plan = element::virtualcable::planPcmRingWrite(Context->Pcm, Bytes);
    ULONG copied = 0;
    for (const auto& chunk : plan.chunks)
    {
        if (chunk.size == 0)
            continue;
        RtlCopyMemory(
            Context->PcmBuffer + chunk.offset,
            Source + plan.sourceOffset + copied,
            chunk.size);
        copied += chunk.size;
    }
    KeReleaseSpinLock(&Context->PcmLock, irql);
}

VOID CableReadPcm(
    _In_ PCABLE_DEVICE_CONTEXT Context,
    _Out_writes_bytes_(Bytes) BYTE* Destination,
    _In_ ULONG Bytes)
{
    KIRQL irql;
    KeAcquireSpinLock(&Context->PcmLock, &irql);
    const auto plan = element::virtualcable::planPcmRingRead(Context->Pcm, Bytes);
    ULONG copied = 0;
    for (const auto& chunk : plan.chunks)
    {
        if (chunk.size == 0)
            continue;
        RtlCopyMemory(Destination + copied, Context->PcmBuffer + chunk.offset, chunk.size);
        copied += chunk.size;
    }
    if (plan.missing != 0)
        RtlZeroMemory(Destination + plan.copied, plan.missing);
    KeReleaseSpinLock(&Context->PcmLock, irql);
}

VOID CableResetPcm(_In_ PCABLE_DEVICE_CONTEXT Context)
{
    KIRQL irql;
    KeAcquireSpinLock(&Context->PcmLock, &irql);
    element::virtualcable::clearPcmRing(Context->Pcm);
    KeReleaseSpinLock(&Context->PcmLock, irql);
}
