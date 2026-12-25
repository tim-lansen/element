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
#include <virtualcable/pcmring.hpp>

struct CABLE_DEVICE_CONTEXT
{
    ULONG Channels;
    KSPIN_LOCK PcmLock;
    element::virtualcable::PcmRingState Pcm;
    PBYTE PcmBuffer;

    ENDPOINT_MINIPAIR RenderPair;
    ENDPOINT_MINIPAIR CapturePair;

    PCFILTER_DESCRIPTOR RenderWaveFilter;
    PCFILTER_DESCRIPTOR CaptureWaveFilter;
    PCPIN_DESCRIPTOR RenderPins[2];
    PCPIN_DESCRIPTOR CapturePins[2];

    KSDATAFORMAT_WAVEFORMATEXTENSIBLE RenderFormat;
    KSDATAFORMAT_WAVEFORMATEXTENSIBLE CaptureFormat;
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

_IRQL_requires_max_(DISPATCH_LEVEL)
VOID CableWritePcm(
    _In_ PCABLE_DEVICE_CONTEXT Context,
    _In_reads_bytes_(Bytes) const BYTE* Source,
    _In_ ULONG Bytes);

_IRQL_requires_max_(DISPATCH_LEVEL)
VOID CableReadPcm(
    _In_ PCABLE_DEVICE_CONTEXT Context,
    _Out_writes_bytes_(Bytes) BYTE* Destination,
    _In_ ULONG Bytes);

_IRQL_requires_max_(DISPATCH_LEVEL)
VOID CableResetPcm(_In_ PCABLE_DEVICE_CONTEXT Context);
