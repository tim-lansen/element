/*++

Copyright (c) Microsoft Corporation All Rights Reserved
Copyright 2026 Kushview, LLC

Module Name:

    cablecontext.h

Abstract:

    Per-device format descriptors and PCM transport for Element virtual cables.

--*/

#pragma once

#include "definitions.h"
#include "endpoints.h"
#include <virtualcable/pcmstream.hpp>

struct CABLE_DEVICE_CONTEXT
{
    ULONG Channels;
    KSPIN_LOCK PcmLock;
    element::virtualcable::PcmStreamState Pcm;
    element::virtualcable::PcmUInt32* PcmBuffer;
    ULONG RenderStreams;
    ULONG CaptureStreams;
    element::virtualcable::PcmStreamFormat RenderStreamFormat;
    element::virtualcable::PcmStreamFormat CaptureStreamFormat;

    ENDPOINT_MINIPAIR RenderPair;
    ENDPOINT_MINIPAIR CapturePair;

    PCFILTER_DESCRIPTOR RenderWaveFilter;
    PCFILTER_DESCRIPTOR CaptureWaveFilter;
    PCPIN_DESCRIPTOR RenderPins[2];
    PCPIN_DESCRIPTOR CapturePins[2];

    static const ULONG FormatCount = 12;
    KSDATAFORMAT_WAVEFORMATEXTENSIBLE RenderFormats[FormatCount];
    KSDATAFORMAT_WAVEFORMATEXTENSIBLE CaptureFormats[FormatCount];
    MODE_AND_DEFAULT_FORMAT RenderModes[2];
    MODE_AND_DEFAULT_FORMAT CaptureModes[2];
    PIN_DEVICE_FORMATS_AND_MODES RenderPinFormats[2];
    PIN_DEVICE_FORMATS_AND_MODES CapturePinFormats[2];

    KSDATARANGE_AUDIO RenderStreamRange;
    KSDATARANGE_AUDIO CaptureStreamRange;
    KSDATARANGE RenderBridgeRange;
    KSDATARANGE CaptureBridgeRange;
    PKSDATARANGE RenderStreamRanges[2];
    PKSDATARANGE CaptureStreamRanges[2];
    PKSDATARANGE RenderBridgeRanges[1];
    PKSDATARANGE CaptureBridgeRanges[1];
};

typedef CABLE_DEVICE_CONTEXT* PCABLE_DEVICE_CONTEXT;

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS CreateCableDeviceContext(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Out_ PCABLE_DEVICE_CONTEXT* Context);

_IRQL_requires_max_(PASSIVE_LEVEL)
VOID DestroyCableDeviceContext(_In_opt_ PCABLE_DEVICE_CONTEXT Context);

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS CableAcquirePcmFormat(
    _In_ PCABLE_DEVICE_CONTEXT Context,
    _In_ BOOLEAN Capture,
    _In_ const WAVEFORMATEXTENSIBLE* Format);

_IRQL_requires_max_(PASSIVE_LEVEL)
VOID CableReleasePcmFormat(
    _In_ PCABLE_DEVICE_CONTEXT Context,
    _In_ BOOLEAN Capture);

_IRQL_requires_max_(DISPATCH_LEVEL)
VOID CableWritePcm(
    _In_ PCABLE_DEVICE_CONTEXT Context,
    _In_reads_bytes_(Bytes) const BYTE* Source,
    _In_ ULONG Bytes,
    _In_ const WAVEFORMATEXTENSIBLE* Format);

_IRQL_requires_max_(DISPATCH_LEVEL)
VOID CableReadPcm(
    _In_ PCABLE_DEVICE_CONTEXT Context,
    _Out_writes_bytes_(Bytes) BYTE* Destination,
    _In_ ULONG Bytes,
    _In_ const WAVEFORMATEXTENSIBLE* Format);

_IRQL_requires_max_(DISPATCH_LEVEL)
VOID CableResetPcm(_In_ PCABLE_DEVICE_CONTEXT Context);
