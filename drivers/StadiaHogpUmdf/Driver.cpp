#define WIN32_NO_STATUS
#include <Windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <wdf.h>
#include <hidport.h>
#include <roapi.h>
#include <new>
#include <initguid.h>
#include <bthguid.h>

#include "PrivateGatt.h"

namespace {

using namespace stadia;

// The inbox DLL uses this property to select the service instance. The PnP
// node can also be identified unambiguously when exactly one HID service exists.
constexpr DEVPROPKEY ServiceAttributeHandle = {
    {0xaa4bcf1e, 0x88c7, 0x4342, {0xa6, 0x8a, 0x60, 0x4a, 0x26, 0x95, 0x23, 0xe0}}, 2};

constexpr UINT32 InputQueueSize = 32;

struct HidInput {
    size_t length;
    BYTE bytes[MaxAttributeBytes + 1];
};

struct Device {
    ~Device() noexcept;

    WDFQUEUE reads = nullptr;
    WDFQUEUE controls = nullptr;
    SRWLOCK ioLock = SRWLOCK_INIT;
    bool active = false;

    HANDLE stop = nullptr;
    HANDLE wake = nullptr;
    HANDLE ready = nullptr;
    HANDLE statusChanged = nullptr;
    HANDLE thread = nullptr;
    HRESULT startup = E_UNEXPECTED;

    UINT64 address = 0;
    USHORT serviceHandle = 0;
    HID_DEVICE_ATTRIBUTES attributes{};
    HidMetadata metadata{};
    ReportLengths lengths{};

    SRWLOCK inputLock = SRWLOCK_INIT;
    UINT32 inputHead = 0;
    UINT32 inputCount = 0;
    bool reportedInput = false;
    HidInput input[InputQueueSize]{};
};

struct DeviceContext { Device* state; };
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DeviceContext, GetDeviceContext)

NTSTATUS ToNtStatus(HRESULT hr) noexcept {
    if (SUCCEEDED(hr)) return STATUS_SUCCESS;
    if ((static_cast<ULONG>(hr) & FACILITY_NT_BIT) != 0) return hr & ~FACILITY_NT_BIT;
    switch (hr) {
    case E_OUTOFMEMORY: return STATUS_INSUFFICIENT_RESOURCES;
    case E_INVALIDARG: return STATUS_INVALID_PARAMETER;
    case E_ACCESSDENIED: return STATUS_ACCESS_DENIED;
    case HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED): return STATUS_NOT_SUPPORTED;
    case HRESULT_FROM_WIN32(ERROR_NOT_FOUND): return STATUS_NOT_FOUND;
    case HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED): return STATUS_DEVICE_NOT_CONNECTED;
    case HRESULT_FROM_WIN32(ERROR_TIMEOUT): return STATUS_IO_TIMEOUT;
    case HRESULT_FROM_WIN32(ERROR_CANCELLED): return STATUS_CANCELLED;
    case HRESULT_FROM_WIN32(ERROR_INVALID_DATA): return STATUS_DEVICE_DATA_ERROR;
    default: return STATUS_IO_DEVICE_ERROR;
    }
}

template<typename T>
NTSTATUS QueryProperty(WDFDEVICE device, const DEVPROPKEY& key, DEVPROPTYPE expected, T& value) noexcept {
    WDF_DEVICE_PROPERTY_DATA property;
    WDF_DEVICE_PROPERTY_DATA_INIT(&property, &key);
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    ULONG size = 0;
    const NTSTATUS status = WdfDeviceQueryPropertyEx(device, &property, sizeof(value), &value, &size, &type);
    if (!NT_SUCCESS(status)) return status;
    return type == expected && size == sizeof(value) ? STATUS_SUCCESS : STATUS_DEVICE_DATA_ERROR;
}

NTSTATUS ReadDeviceIdentity(WDFDEVICE device, Device& state) noexcept {
    WCHAR address[13]{};
    NTSTATUS status = QueryProperty(device, DEVPKEY_Bluetooth_DeviceAddress, DEVPROP_TYPE_STRING, address);
    if (!NT_SUCCESS(status)) return status;
    if (address[12] != L'\0') return STATUS_DEVICE_DATA_ERROR;
    state.address = 0;
    for (UINT32 i = 0; i < 12; ++i) {
        const WCHAR digit = address[i];
        UINT32 value;
        if (digit >= L'0' && digit <= L'9') value = digit - L'0';
        else if (digit >= L'A' && digit <= L'F') value = digit - L'A' + 10;
        else if (digit >= L'a' && digit <= L'f') value = digit - L'a' + 10;
        else return STATUS_DEVICE_DATA_ERROR;
        state.address = (state.address << 4) | value;
    }

    auto& attributes = state.attributes;
    attributes.Size = sizeof(attributes);
    status = QueryProperty(device, DEVPKEY_Bluetooth_DeviceVID, DEVPROP_TYPE_UINT16, attributes.VendorID);
    if (!NT_SUCCESS(status)) return status;
    status = QueryProperty(device, DEVPKEY_Bluetooth_DevicePID, DEVPROP_TYPE_UINT16, attributes.ProductID);
    if (!NT_SUCCESS(status)) return status;
    status = QueryProperty(device, DEVPKEY_Bluetooth_DeviceProductVersion, DEVPROP_TYPE_UINT16, attributes.VersionNumber);
    if (!NT_SUCCESS(status)) return status;
    if (!state.address || attributes.VendorID != VendorId || attributes.ProductID != ProductId) {
        return STATUS_NO_SUCH_DEVICE;
    }

    USHORT handle = 0;
    status = QueryProperty(device, ServiceAttributeHandle, DEVPROP_TYPE_UINT16, handle);
    state.serviceHandle = NT_SUCCESS(status) ? handle : 0;
    return STATUS_SUCCESS;
}

NTSTATUS CopyOutput(WDFREQUEST request, const void* bytes, size_t length) noexcept {
    void* output;
    const NTSTATUS status = WdfRequestRetrieveOutputBuffer(request, length, &output, nullptr);
    if (NT_SUCCESS(status)) {
        memcpy(output, bytes, length);
        WdfRequestSetInformation(request, length);
    }
    return status;
}

void QueueInput(void* context, BYTE id, const AttributeValue& value) noexcept {
    auto& state = *static_cast<Device*>(context);
    AcquireSRWLockExclusive(&state.inputLock);
    if (state.inputCount == InputQueueSize) {
        state.inputHead = (state.inputHead + 1) % InputQueueSize;
        --state.inputCount;
    }
    auto& report = state.input[(state.inputHead + state.inputCount) % InputQueueSize];
    report.length = value.length + 1;
    report.bytes[0] = id;
    memcpy(report.bytes + 1, value.bytes, value.length);
    ++state.inputCount;
    ReleaseSRWLockExclusive(&state.inputLock);
    SetEvent(state.wake);
}

void QueueStatusChange(void* context) noexcept {
    SetEvent(static_cast<Device*>(context)->statusChanged);
}

void ClearInput(Device& state) noexcept {
    AcquireSRWLockExclusive(&state.inputLock);
    state.inputHead = 0;
    state.inputCount = 0;
    ReleaseSRWLockExclusive(&state.inputLock);
}

bool DeliverInput(Device& state) noexcept {
    WDFREQUEST request = nullptr;
    HidInput report{};
    AcquireSRWLockExclusive(&state.inputLock);
    if (state.inputCount && NT_SUCCESS(WdfIoQueueRetrieveNextRequest(state.reads, &request))) {
        report = state.input[state.inputHead];
        state.inputHead = (state.inputHead + 1) % InputQueueSize;
        --state.inputCount;
    }
    ReleaseSRWLockExclusive(&state.inputLock);
    if (!request) return false;
    const NTSTATUS status = CopyOutput(request, report.bytes, report.length);
    if (!state.reportedInput && NT_SUCCESS(status)) {
        Trace("Deliver input report to HIDClass", S_OK, static_cast<UINT32>(report.length));
        state.reportedInput = true;
    }
    WdfRequestComplete(request, status);
    return true;
}

NTSTATUS GetReport(Device& state, GattSession& gatt, WDFREQUEST request, ReportType type) noexcept {
    void* input;
    NTSTATUS status = WdfRequestRetrieveInputBuffer(request, sizeof(BYTE), &input, nullptr);
    if (!NT_SUCCESS(status)) return status;
    const BYTE id = *static_cast<const BYTE*>(input);
    const USHORT length = state.lengths.Get(type, id);
    if (!length) return STATUS_INVALID_PARAMETER;

    size_t outputLength = 0;
    void* output;
    status = WdfRequestRetrieveOutputBuffer(request, 1u + length, &output, &outputLength);
    if (!NT_SUCCESS(status)) return status;

    AttributeValue value{};
    status = ToNtStatus(ReadReport(gatt, type, id, value));
    if (!NT_SUCCESS(status)) return status;
    if (value.length != length) return STATUS_DEVICE_DATA_ERROR;

    auto* bytes = static_cast<BYTE*>(output);
    memset(bytes, 0, outputLength);
    bytes[0] = id;
    memcpy(bytes + 1, value.bytes, length);
    WdfRequestSetInformation(request, length + 1u);
    return STATUS_SUCCESS;
}

NTSTATUS SetReport(Device& state, GattSession& gatt, WDFREQUEST request, ReportType type) noexcept {
    size_t size = 0;
    void* input;
    NTSTATUS status = WdfRequestRetrieveInputBuffer(request, 1, &input, &size);
    if (!NT_SUCCESS(status)) return status;
    const auto* bytes = static_cast<const BYTE*>(input);
    const BYTE id = bytes[0];
    const USHORT length = state.lengths.Get(type, id);
    if (!length || size < 1u + length ||
        (type == ReportType::Output && (id != RumbleId || size != RumbleBytes + 1))) {
        return STATUS_INVALID_PARAMETER;
    }

    status = ToNtStatus(WriteReport(gatt, type, id, bytes + 1, length));
    if (NT_SUCCESS(status)) WdfRequestSetInformation(request, 1u + length);
    return status;
}

bool DeliverControl(Device& state, GattSession& gatt) noexcept {
    WDFREQUEST request;
    if (!NT_SUCCESS(WdfIoQueueRetrieveNextRequest(state.controls, &request))) return false;
    if (WdfRequestIsCanceled(request) || WaitForSingleObject(state.stop, 0) == WAIT_OBJECT_0) {
        WdfRequestComplete(request, STATUS_CANCELLED);
        return true;
    }
    WDF_REQUEST_PARAMETERS parameters;
    WDF_REQUEST_PARAMETERS_INIT(&parameters);
    WdfRequestGetParameters(request, &parameters);
    const auto& control = parameters.Parameters.DeviceIoControl;
    NTSTATUS status;
    switch (control.IoControlCode) {
    case IOCTL_UMDF_HID_GET_INPUT_REPORT:
        status = GetReport(state, gatt, request, ReportType::Input);
        break;
    case IOCTL_UMDF_HID_GET_FEATURE:
        status = GetReport(state, gatt, request, ReportType::Feature);
        break;
    case IOCTL_UMDF_HID_SET_FEATURE:
        status = SetReport(state, gatt, request, ReportType::Feature);
        break;
    case IOCTL_UMDF_HID_SET_OUTPUT_REPORT:
    case IOCTL_HID_WRITE_REPORT:
        status = SetReport(state, gatt, request, ReportType::Output);
        break;
    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
    }
    WdfRequestComplete(request, status);
    return true;
}

DWORD WINAPI RunTransport(void* context) noexcept {
    auto& state = *static_cast<Device*>(context);
    const HRESULT apartment = RoInitialize(RO_INIT_MULTITHREADED);
    state.startup = apartment;
    GattSession* gatt = nullptr;
    if (SUCCEEDED(apartment)) {
        const GattEvents events{&state, QueueInput, QueueStatusChange};
        state.startup = OpenGatt(state.address, state.serviceHandle, state.stop, events,
                                 state.metadata, state.lengths, gatt);
    }
    SetEvent(state.ready);

    if (gatt) {
        const HANDLE events[] = {state.stop, state.statusChanged, state.wake};
        for (;;) {
            const DWORD wait = WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE, INFINITE);
            if (wait == WAIT_OBJECT_0 + 1) {
                bool connected;
                const HRESULT hr = RefreshNotifications(*gatt, connected);
                if (!connected) ClearInput(state);
                Trace("Refresh input notifications", hr);
            } else if (wait == WAIT_OBJECT_0 + 2) {
                const bool read = DeliverInput(state);
                const bool control = DeliverControl(state, *gatt);
                if (read || control) SetEvent(state.wake);
            } else {
                break;
            }
        }
        CloseGatt(gatt);
    }
    if (SUCCEEDED(apartment)) RoUninitialize();
    return 0;
}

void StopThread(Device& state) noexcept {
    if (state.thread) {
        SetEvent(state.stop);
        WaitForSingleObject(state.thread, INFINITE);
        CloseHandle(state.thread);
        state.thread = nullptr;
    }
}

Device::~Device() noexcept {
    StopThread(*this);
    if (statusChanged) CloseHandle(statusChanged);
    if (ready) CloseHandle(ready);
    if (wake) CloseHandle(wake);
    if (stop) CloseHandle(stop);
}

EVT_WDF_DEVICE_D0_ENTRY EnterD0;
NTSTATUS EnterD0(WDFDEVICE device, WDF_POWER_DEVICE_STATE) {
    auto& state = *GetDeviceContext(device)->state;
    const NTSTATUS status = ReadDeviceIdentity(device, state);
    Trace("Read Stadia PnP identity", NT_SUCCESS(status) ? S_OK : HRESULT_FROM_NT(status));
    if (!NT_SUCCESS(status)) return status;

    ResetEvent(state.stop);
    ResetEvent(state.wake);
    ResetEvent(state.ready);
    ResetEvent(state.statusChanged);
    state.metadata = {};
    state.lengths = {};
    state.reportedInput = false;
    state.thread = CreateThread(nullptr, 0, RunTransport, &state, 0, nullptr);
    if (!state.thread) return ToNtStatus(HRESULT_FROM_WIN32(GetLastError()));

    // HIDClass can request the descriptors as soon as the device starts.
    // Publish the report map before completing D0 entry.
    const DWORD ready = WaitForSingleObject(state.ready, 20000);
    const HRESULT hr = ready == WAIT_OBJECT_0 ? state.startup :
        ready == WAIT_FAILED ? HRESULT_FROM_WIN32(GetLastError()) : HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    Trace("Start Stadia transport", hr);
    if (FAILED(hr)) {
        StopThread(state);
        ClearInput(state);
        return ToNtStatus(hr);
    }
    WdfIoQueueStart(state.reads);
    WdfIoQueueStart(state.controls);
    AcquireSRWLockExclusive(&state.ioLock);
    state.active = true;
    ReleaseSRWLockExclusive(&state.ioLock);
    return STATUS_SUCCESS;
}

EVT_WDF_DEVICE_D0_EXIT ExitD0;
NTSTATUS ExitD0(WDFDEVICE device, WDF_POWER_DEVICE_STATE) {
    auto& state = *GetDeviceContext(device)->state;
    AcquireSRWLockExclusive(&state.ioLock);
    state.active = false;
    ReleaseSRWLockExclusive(&state.ioLock);
    StopThread(state);
    WdfIoQueuePurgeSynchronously(state.reads);
    WdfIoQueuePurgeSynchronously(state.controls);
    ClearInput(state);
    return STATUS_SUCCESS;
}

EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL HidIoControl;
void HidIoControl(WDFQUEUE queue, WDFREQUEST request, size_t, size_t, ULONG code) {
    auto& state = *GetDeviceContext(WdfIoQueueGetDevice(queue))->state;
    NTSTATUS status = STATUS_DEVICE_NOT_READY;
    WDFQUEUE forward = nullptr;
    AcquireSRWLockShared(&state.ioLock);
    if (state.active) {
        switch (code) {
        case IOCTL_HID_GET_DEVICE_DESCRIPTOR: {
            HID_DESCRIPTOR descriptor{};
            descriptor.bLength = sizeof(descriptor);
            descriptor.bDescriptorType = HID_HID_DESCRIPTOR_TYPE;
            descriptor.bcdHID = state.metadata.hidVersion;
            descriptor.bCountry = state.metadata.countryCode;
            descriptor.bNumDescriptors = 1;
            descriptor.DescriptorList[0].bReportType = HID_REPORT_DESCRIPTOR_TYPE;
            descriptor.DescriptorList[0].wReportLength = static_cast<USHORT>(state.metadata.reportMap.length);
            status = CopyOutput(request, &descriptor, sizeof(descriptor));
            break;
        }
        case IOCTL_HID_GET_REPORT_DESCRIPTOR:
            status = CopyOutput(request, state.metadata.reportMap.bytes, state.metadata.reportMap.length);
            Trace("Return Report Map to HIDClass", NT_SUCCESS(status) ? S_OK : HRESULT_FROM_NT(status),
                  state.metadata.reportMap.length);
            break;
        case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
            status = CopyOutput(request, &state.attributes, sizeof(state.attributes));
            break;
        case IOCTL_HID_READ_REPORT:
            forward = state.reads;
            break;
        case IOCTL_HID_WRITE_REPORT:
        case IOCTL_UMDF_HID_GET_INPUT_REPORT:
        case IOCTL_UMDF_HID_SET_OUTPUT_REPORT:
        case IOCTL_UMDF_HID_GET_FEATURE:
        case IOCTL_UMDF_HID_SET_FEATURE:
            forward = state.controls;
            break;
        default:
            status = STATUS_NOT_SUPPORTED;
            break;
        }
        if (forward) {
            status = WdfRequestForwardToIoQueue(request, forward);
            if (NT_SUCCESS(status)) SetEvent(state.wake);
        }
    }
    ReleaseSRWLockShared(&state.ioLock);
    if (!forward || !NT_SUCCESS(status)) WdfRequestComplete(request, status);
}

EVT_WDF_OBJECT_CONTEXT_CLEANUP CleanupDevice;
void CleanupDevice(WDFOBJECT object) {
    delete GetDeviceContext(object)->state;
}

EVT_WDF_DRIVER_DEVICE_ADD AddDevice;
NTSTATUS AddDevice(WDFDRIVER, PWDFDEVICE_INIT init) {
    WdfFdoInitSetFilter(init);
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDeviceD0Entry = EnterD0;
    pnp.EvtDeviceD0Exit = ExitD0;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);

    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, DeviceContext);
    attributes.EvtCleanupCallback = CleanupDevice;
    attributes.SynchronizationScope = WdfSynchronizationScopeNone;
    WDFDEVICE device;
    NTSTATUS status = WdfDeviceCreate(&init, &attributes, &device);
    if (!NT_SUCCESS(status)) return status;
    auto state = new (std::nothrow) Device;
    if (!state) return STATUS_INSUFFICIENT_RESOURCES;
    GetDeviceContext(device)->state = state;
    state->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    state->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    state->ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    state->statusChanged = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!state->stop || !state->wake || !state->ready || !state->statusChanged) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    WDF_IO_QUEUE_CONFIG config;
    WDF_IO_QUEUE_CONFIG_INIT(&config, WdfIoQueueDispatchManual);
    config.PowerManaged = WdfFalse;
    status = WdfIoQueueCreate(device, &config, WDF_NO_OBJECT_ATTRIBUTES, &state->reads);
    if (!NT_SUCCESS(status)) return status;
    status = WdfIoQueueCreate(device, &config, WDF_NO_OBJECT_ATTRIBUTES, &state->controls);
    if (!NT_SUCCESS(status)) return status;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&config, WdfIoQueueDispatchParallel);
    config.PowerManaged = WdfFalse;
    config.EvtIoDeviceControl = HidIoControl;
    return WdfIoQueueCreate(device, &config, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
}

EVT_WDF_DRIVER_UNLOAD UnloadDriver;
void UnloadDriver(WDFDRIVER) { UnregisterTrace(); }

} // namespace

extern "C" DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registryPath) {
    RegisterTrace();
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, AddDevice);
    config.EvtDriverUnload = UnloadDriver;
    const NTSTATUS status = WdfDriverCreate(driver, registryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) UnregisterTrace();
    return status;
}
