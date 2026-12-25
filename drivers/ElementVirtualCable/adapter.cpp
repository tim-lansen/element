/*++

Copyright (c) Microsoft Corporation All Rights Reserved
Copyright 2026 Kushview, LLC

Module Name:

    adapter.cpp

Abstract:

    Root-enumerated PortCls adapter for Element virtual WASAPI cables.
    Based on the Microsoft SysVAD sample.

--*/

#pragma warning(disable : 4127)

// Keep every miniport GUID definition in this object, as in the SysVAD sample.
#define PUT_GUIDS_HERE
#include <sysvad.h>
#include <ContosoKeywordDetector.h>
#include "cablecontext.h"
#include "simple.h"
#include "micintoptable.h"

extern "C" DRIVER_UNLOAD DriverUnload;
extern "C" DRIVER_INITIALIZE DriverEntry;

DRIVER_ADD_DEVICE AddDevice;
_Dispatch_type_(IRP_MJ_PNP) DRIVER_DISPATCH PnpHandler;

namespace {

typedef void (*fnPcDriverUnload)(PDRIVER_OBJECT);
fnPcDriverUnload gPCDriverUnloadRoutine = NULL;
constexpr ULONG CableMiniportCount = 4; // Wave and topology for render and capture.

NTSTATUS StartDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PRESOURCELIST ResourceList);

} // namespace

DWORD g_DoNotCreateDataFiles = 1;
DWORD g_DisableToneGenerator = 1;
DWORD g_DisableBthScoBypass = 1;
UNICODE_STRING g_RegistryPath = {};

extern "C" VOID DriverUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    PAGED_CODE();
    if (gPCDriverUnloadRoutine != NULL)
        gPCDriverUnloadRoutine(DriverObject);
    if (WdfGetDriver() != NULL)
        WdfDriverMiniportUnload(WdfGetDriver());
}

extern "C" NTSTATUS DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPathName)
{
    PAGED_CODE();

    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, WDF_NO_EVENT_CALLBACK);
    config.DriverInitFlags |= WdfDriverInitNoDispatchOverride;
    config.DriverPoolTag = MINADAPTER_POOLTAG;

    auto status = WdfDriverCreate(
        DriverObject, RegistryPathName, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status))
        return status;

    status = PcInitializeAdapterDriver(DriverObject, RegistryPathName, AddDevice);
    if (!NT_SUCCESS(status))
    {
        WdfDriverMiniportUnload(WdfGetDriver());
        return status;
    }

    DriverObject->MajorFunction[IRP_MJ_PNP] = PnpHandler;
    gPCDriverUnloadRoutine = DriverObject->DriverUnload;
    DriverObject->DriverUnload = DriverUnload;
    return STATUS_SUCCESS;
}

NTSTATUS AddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PAGED_CODE();
#pragma warning(suppress : 28152)
    return PcAddAdapterDevice(
        DriverObject, PhysicalDeviceObject, PCPFNSTARTDEVICE(StartDevice), CableMiniportCount, 0);
}

namespace {

NTSTATUS StartDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PRESOURCELIST ResourceList)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(ResourceList);

    auto extension = static_cast<PortClassDeviceContext*>(DeviceObject->DeviceExtension);
    PUNKNOWN unknownCommon = NULL;
    PADAPTERCOMMON adapterCommon = NULL;
    PCABLE_DEVICE_CONTEXT cable = NULL;

    auto status = NewAdapterCommon(
        &unknownCommon, IID_IAdapterCommon, NULL, POOL_FLAG_NON_PAGED);
    if (NT_SUCCESS(status))
        status = unknownCommon->QueryInterface(IID_IAdapterCommon, (PVOID*)&adapterCommon);
    if (NT_SUCCESS(status))
        status = adapterCommon->Init(DeviceObject);
    if (NT_SUCCESS(status))
        status = PcRegisterAdapterPowerManagement(PUNKNOWN(adapterCommon), DeviceObject);
    if (NT_SUCCESS(status))
        status = CreateCableDeviceContext(DeviceObject, &cable);

    if (NT_SUCCESS(status))
        status = adapterCommon->InstallEndpointFilters(
            Irp, &cable->RenderPair, cable, NULL, NULL, NULL, NULL);
    if (NT_SUCCESS(status))
        status = adapterCommon->InstallEndpointFilters(
            Irp, &cable->CapturePair, cable, NULL, NULL, NULL, NULL);

    if (adapterCommon != NULL)
        extension->m_pCommon = adapterCommon;
    if (NT_SUCCESS(status))
        extension->m_pvUnused2 = cable;
    else
        DestroyCableDeviceContext(cable);

    SAFE_RELEASE(unknownCommon);
    return status;
}

} // namespace

NTSTATUS PnpHandler(_In_ PDEVICE_OBJECT DeviceObject, _Inout_ PIRP Irp)
{
    PAGED_CODE();

    auto extension = static_cast<PortClassDeviceContext*>(DeviceObject->DeviceExtension);
    auto stack = IoGetCurrentIrpStackLocation(Irp);
    const auto minor = stack->MinorFunction;
    const auto closing = minor == IRP_MN_REMOVE_DEVICE
                         || minor == IRP_MN_SURPRISE_REMOVAL
                         || minor == IRP_MN_STOP_DEVICE;

    if (closing)
    {
        auto cable = static_cast<PCABLE_DEVICE_CONTEXT>(extension->m_pvUnused2);
        if (cable != NULL)
            CableResetPcm(cable);
        if (extension->m_pCommon != NULL)
        {
            extension->m_pCommon->Cleanup();
            extension->m_pCommon->Release();
            extension->m_pCommon = NULL;
        }
    }

    const auto status = PcDispatchIrp(DeviceObject, Irp);
    if (closing)
    {
        DestroyCableDeviceContext(static_cast<PCABLE_DEVICE_CONTEXT>(extension->m_pvUnused2));
        extension->m_pvUnused2 = NULL;
    }
    return status;
}
