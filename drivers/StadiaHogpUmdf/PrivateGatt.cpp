#ifndef WIN32_NO_STATUS
#define WIN32_NO_STATUS
#endif
#include "PrivateGatt.h"
#undef WIN32_NO_STATUS

#include <winternl.h>
#include <ntstatus.h>
#include <TraceLoggingProvider.h>
#include <asyncinfo.h>
#include <roapi.h>
#include <robuffer.h>
#include <windows.storage.streams.h>
#include <wrl.h>
#include <wrl/wrappers/corewrappers.h>
#include <new>

TRACELOGGING_DEFINE_PROVIDER(g_stadiaTrace, "StadiaHogpUmdf",
    (0x8301c58b, 0x3406, 0x46c0, 0x96, 0xc5, 0x60, 0x34, 0x17, 0x2f, 0x91, 0xf4));

namespace stadia {
namespace {

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HStringReference;
using ABI::Windows::Foundation::DateTime;
using ABI::Windows::Foundation::IAsyncInfo;
using ABI::Windows::Storage::Streams::IBuffer;
using ABI::Windows::Storage::Streams::IBufferFactory;
using Windows::Storage::Streams::IBufferByteAccess;

// Private WinRT ABI from x64 Windows 10.0.26100.9818. See README.md for
// the symbol and vtable references. Structs passed by value use the x64 ABI.
static_assert(sizeof(void*) == 8);

constexpr GUID DeviceFactoryId = {0xcbaa1a5f, 0xdcef, 0x508b, {0xac, 0xc6, 0x15, 0x8f, 0x1e, 0x16, 0x0c, 0x0f}};
constexpr GUID DeviceInterfaceId = {0x6bbede1f, 0x797f, 0x5c17, {0x8a, 0xc7, 0x3f, 0x34, 0x20, 0x37, 0xcb, 0x59}};
constexpr UINT32 RandomAddress = 1;
constexpr UINT64 HidServiceOptions = 0x0000000100000001ULL;
constexpr UINT32 MaintainConnection = 2;
constexpr UINT32 Cached = 0;
constexpr UINT32 Uncached = 1;
constexpr UINT32 DefaultSecurity = 0;
constexpr UINT32 Encrypted = 1;
// The inbox HidD_SetOutputReport path passes this value through to slot 8.
constexpr UINT32 WriteWithResponse = 0;
constexpr UINT32 ServiceConnected = 1;
constexpr UINT32 CanRead = 0x02;
constexpr UINT32 CanWrite = 0x08;
constexpr UINT32 CanNotify = 0x10;
constexpr UINT32 MaxDiscoveredAttributes = 64;
constexpr DWORD OperationTimeoutMs = 5000;

constexpr GUID BluetoothUuid(USHORT id) noexcept {
    return {id, 0, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};
}

constexpr auto HidServiceUuid = BluetoothUuid(0x1812);
constexpr auto HidInfoUuid = BluetoothUuid(0x2a4a);
constexpr auto ReportMapUuid = BluetoothUuid(0x2a4b);
constexpr auto ReportUuid = BluetoothUuid(0x2a4d);
constexpr auto NotifyConfigUuid = BluetoothUuid(0x2902);
constexpr auto ReportReferenceUuid = BluetoothUuid(0x2908);

struct RemoteAddress { UINT64 address; UINT32 type; UINT32 reserved; };
struct ServiceInfo { USHORT first, last; GUID uuid; UINT32 flags; USHORT handle; };
struct CharacteristicInfo { USHORT first, last; GUID uuid; UINT32 properties; USHORT handle, valueHandle; UINT32 reserved; };
struct DescriptorInfo { BYTE data[24]; };
static_assert(sizeof(RemoteAddress) == 16 && sizeof(ServiceInfo) == 28);
static_assert(sizeof(CharacteristicInfo) == 32 && sizeof(DescriptorInfo) == 24);

enum Slot : size_t {
    CreateDeviceAsync = 6, SetDeviceConnectionMode = 7, FindServicesAsync = 11, OpenService = 14,
    GetServiceStatus = 6, SetServiceConnectionMode = 8, GetDiscovery = 11, GetCharacteristic = 12,
    AddServiceStatusChanged = 13, RemoveServiceStatusChanged = 14,
    FindCharacteristicsAsync = 8, FindDescriptorsAsync = 11,
    ReadCharacteristicAsync = 7, WriteCharacteristicAsync = 8,
    ReadDescriptorAsync = 9, WriteDescriptorAsync = 10,
    AddValueChanged = 11, RemoveValueChanged = 12,
    AsyncResults = 8, ResultStatus = 6, ResultValue = 8, ResultList = 9,
    VectorAt = 6, VectorSize = 7,
};

template<Slot slot, typename... Args>
HRESULT Call(IInspectable* object, Args... args) noexcept {
    if (!object) {
        return E_POINTER;
    }
    using Method = HRESULT (STDMETHODCALLTYPE*)(IInspectable*, Args...);
    const auto table = *reinterpret_cast<void***>(object);
    return reinterpret_cast<Method>(table[slot])(object, args...);
}

HRESULT CopyValue(IBuffer* buffer, AttributeValue& value) noexcept {
    if (!buffer) {
        return E_POINTER;
    }
    HRESULT hr = buffer->get_Length(&value.length);
    if (FAILED(hr) || value.length > sizeof(value.bytes)) {
        return FAILED(hr) ? hr : HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    ComPtr<IBufferByteAccess> access;
    hr = buffer->QueryInterface(IID_PPV_ARGS(access.GetAddressOf()));
    BYTE* bytes = nullptr;
    if (SUCCEEDED(hr)) {
        hr = access->Buffer(&bytes);
    }
    if (SUCCEEDED(hr) && value.length) {
        if (!bytes) {
            return E_POINTER;
        }
        memcpy(value.bytes, bytes, value.length);
    }
    return hr;
}

HRESULT MakeBuffer(const BYTE* data, UINT32 length, ComPtr<IBuffer>& buffer) noexcept {
    ComPtr<IBufferFactory> factory;
    HRESULT hr = RoGetActivationFactory(HStringReference(L"Windows.Storage.Streams.Buffer").Get(),
                                        IID_PPV_ARGS(factory.GetAddressOf()));
    if (FAILED(hr)) return hr;
    hr = factory->Create(length, buffer.GetAddressOf());
    if (FAILED(hr)) return hr;
    hr = buffer->put_Length(length);
    if (FAILED(hr)) return hr;
    ComPtr<IBufferByteAccess> access;
    hr = buffer.As(&access);
    if (FAILED(hr)) return hr;
    BYTE* bytes = nullptr;
    hr = access->Buffer(&bytes);
    if (FAILED(hr)) return hr;
    if (!bytes) return E_POINTER;
    memcpy(bytes, data, length);
    return S_OK;
}

struct __declspec(uuid("66cb47b3-f9eb-5f67-b7a1-da7a96b7ab56")) IValueChanged : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable*, IBuffer*, DateTime) = 0;
};

struct __declspec(uuid("b4428465-1fc7-518c-8ff6-a43638872049")) IServiceStatusChanged : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable*, IInspectable*) = 0;
};

// Detach synchronizes with callbacks that have entered the driver's context.
// A late invocation can still release its own COM state after detachment.
template<class Interface>
class EventHandler : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, Interface,
    IFastRundown, Microsoft::WRL::FtmBase> {
public:
    explicit EventHandler(const GattEvents& events) noexcept : events_(events) {}

    void Detach() noexcept {
        AcquireSRWLockExclusive(&lock_);
        events_.context = nullptr;
        ReleaseSRWLockExclusive(&lock_);
    }

protected:
    SRWLOCK lock_ = SRWLOCK_INIT;
    GattEvents events_;
};

class InputHandler final : public EventHandler<IValueChanged> {
public:
    InputHandler(const GattEvents& events, BYTE id, USHORT length) noexcept
        : EventHandler(events), id_(id), length_(length) {}

    HRESULT STDMETHODCALLTYPE Invoke(IInspectable*, IBuffer* buffer, DateTime) noexcept override {
        AttributeValue value{};
        const HRESULT hr = CopyValue(buffer, value);
        if (FAILED(hr) || value.length != length_) {
            Trace("Input length", FAILED(hr) ? hr : HRESULT_FROM_WIN32(ERROR_INVALID_DATA), value.length);
            return S_OK;
        }
        AcquireSRWLockShared(&lock_);
        if (events_.context) {
            events_.input(events_.context, id_, value);
        }
        ReleaseSRWLockShared(&lock_);
        return S_OK;
    }

private:
    BYTE id_;
    USHORT length_;
};

class ServiceHandler final : public EventHandler<IServiceStatusChanged> {
public:
    explicit ServiceHandler(const GattEvents& events) noexcept : EventHandler(events) {}

    HRESULT STDMETHODCALLTYPE Invoke(IInspectable*, IInspectable*) noexcept override {
        AcquireSRWLockShared(&lock_);
        if (events_.context) {
            events_.statusChanged(events_.context);
        }
        ReleaseSRWLockShared(&lock_);
        return S_OK;
    }
};

struct Route {
    BYTE id;
    ReportType type;
    UINT32 properties;
    ComPtr<IInspectable> characteristic;
    DescriptorInfo cccd;
    ComPtr<InputHandler> handler;
    EventRegistrationToken token;
    bool subscribed;
};

} // namespace

class GattSession {
public:
    explicit GattSession(HANDLE stopEvent) noexcept : stop(stopEvent) {}
    ~GattSession() noexcept;

    HRESULT Start(UINT64 address, USHORT serviceHandle, const GattEvents& events,
                  HidMetadata& metadata, ReportLengths& lengths) noexcept;
    HRESULT SetNotifications() noexcept;
    Route* FindRoute(ReportType type, BYTE id) noexcept;
    HRESULT ReadValue(IInspectable* characteristic, UINT32 cache, const char* stage, AttributeValue& value) noexcept;
    HRESULT Complete(HRESULT start, IInspectable* operation, const char* stage, ComPtr<IInspectable>& result) noexcept;

private:
    HRESULT Await(IInspectable* operation, IInspectable** result) noexcept;
    HRESULT FindList(HRESULT start, IInspectable* operation, const char* stage,
                     ComPtr<IInspectable>& list, UINT32& count) noexcept;
    HRESULT ReadResult(HRESULT start, IInspectable* operation, const char* stage, AttributeValue& value) noexcept;
    HRESULT FindDescriptor(const CharacteristicInfo& info, GUID uuid, DescriptorInfo& descriptor) noexcept;
    HRESULT Connect(UINT64 address, USHORT serviceHandle) noexcept;
    HRESULT DiscoverReports(const GattEvents& events, HidMetadata& metadata, ReportLengths& lengths) noexcept;
    HRESULT AddRoute(const CharacteristicInfo& info, const GattEvents& events, const ReportLengths& lengths) noexcept;

    HANDLE stop;
    ULONGLONG startupDeadline = GetTickCount64() + 15000;
    ComPtr<IInspectable> device;
    ComPtr<IInspectable> service;
    ComPtr<IInspectable> discovery;
    ComPtr<ServiceHandler> serviceHandler;
    EventRegistrationToken serviceToken{};
    bool serviceSubscribed = false;
    UINT32 routeCount = 0;
    Route routes[MaxDiscoveredAttributes]{};

    friend HRESULT RefreshNotifications(GattSession&, bool&) noexcept;
};

void RegisterTrace() noexcept { TraceLoggingRegister(g_stadiaTrace); }
void UnregisterTrace() noexcept { TraceLoggingUnregister(g_stadiaTrace); }

void Trace(const char* stage, HRESULT result, UINT32 detail) noexcept {
    TraceLoggingWrite(g_stadiaTrace, "Transport", TraceLoggingString(stage, "Stage"),
                      TraceLoggingHResult(result, "Result"), TraceLoggingUInt32(detail, "Detail"));
}

HRESULT GattSession::Await(IInspectable* operation, IInspectable** result) noexcept {
    if (!operation) return E_POINTER;
    ComPtr<IAsyncInfo> info;
    HRESULT hr = operation->QueryInterface(IID_PPV_ARGS(info.GetAddressOf()));
    if (FAILED(hr)) return hr;

    // The operation's private completion delegate is unnecessary on this
    // worker. A bounded, interruptible wait keeps PnP stop independent of it.
    const auto deadline = GetTickCount64() + OperationTimeoutMs;
    for (;;) {
        AsyncStatus status;
        hr = info->get_Status(&status);
        if (FAILED(hr)) break;
        if (status == Completed) {
            hr = Call<AsyncResults>(operation, result);
            if (SUCCEEDED(hr) && !*result) hr = E_UNEXPECTED;
            break;
        }
        if (status == Error || status == Canceled) {
            HRESULT operationError = E_FAIL;
            hr = info->get_ErrorCode(&operationError);
            if (SUCCEEDED(hr)) {
                hr = FAILED(operationError) ? operationError : HRESULT_FROM_WIN32(ERROR_CANCELLED);
            }
            break;
        }
        const DWORD wait = WaitForSingleObject(stop, 10);
        const auto now = GetTickCount64();
        if (wait != WAIT_TIMEOUT || now >= deadline || (startupDeadline && now >= startupDeadline)) {
            hr = wait == WAIT_OBJECT_0 ? HRESULT_FROM_WIN32(ERROR_CANCELLED) :
                wait == WAIT_FAILED ? HRESULT_FROM_WIN32(GetLastError()) : HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            info->Cancel();
            break;
        }
    }
    info->Close();
    return hr;
}

HRESULT GattSession::Complete(HRESULT start, IInspectable* operation, const char* stage,
                              ComPtr<IInspectable>& result) noexcept {
    HRESULT hr = FAILED(start) ? start : Await(operation, result.GetAddressOf());
    UINT32 status = UINT32_MAX;
    if (SUCCEEDED(hr)) {
        hr = Call<ResultStatus>(result.Get(), &status);
        if (SUCCEEDED(hr)) {
            switch (status) {
            case 0: break;
            case 1: hr = HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED); break;
            case 3: hr = E_ACCESSDENIED; break;
            default: hr = HRESULT_FROM_WIN32(ERROR_GEN_FAILURE); break;
            }
        }
    }
    Trace(stage, hr, status);
    return hr;
}

HRESULT GattSession::FindList(HRESULT start, IInspectable* operation, const char* stage,
                              ComPtr<IInspectable>& list, UINT32& count) noexcept {
    ComPtr<IInspectable> result;
    HRESULT hr = Complete(start, operation, stage, result);
    if (FAILED(hr)) return hr;
    hr = Call<ResultList>(result.Get(), list.GetAddressOf());
    if (FAILED(hr)) return hr;
    hr = Call<VectorSize>(list.Get(), &count);
    if (SUCCEEDED(hr) && count > MaxDiscoveredAttributes) {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    Trace("GATT discovery result count", hr, count);
    return hr;
}

HRESULT GattSession::ReadResult(HRESULT start, IInspectable* operation, const char* stage,
                                AttributeValue& value) noexcept {
    ComPtr<IInspectable> result;
    HRESULT hr = Complete(start, operation, stage, result);
    if (FAILED(hr)) return hr;
    ComPtr<IBuffer> buffer;
    hr = Call<ResultValue>(result.Get(), buffer.GetAddressOf());
    return FAILED(hr) ? hr : CopyValue(buffer.Get(), value);
}

HRESULT GattSession::ReadValue(IInspectable* characteristic, UINT32 cache, const char* stage,
                               AttributeValue& value) noexcept {
    ComPtr<IInspectable> operation;
    const HRESULT hr = Call<ReadCharacteristicAsync>(characteristic, cache, Encrypted, operation.GetAddressOf());
    return ReadResult(hr, operation.Get(), stage, value);
}

HRESULT GattSession::FindDescriptor(const CharacteristicInfo& info, GUID uuid,
                                    DescriptorInfo& descriptor) noexcept {
    ComPtr<IInspectable> operation, list;
    UINT32 count = 0;
    HRESULT hr = Call<FindDescriptorsAsync>(discovery.Get(), info, uuid, Cached, operation.GetAddressOf());
    hr = FindList(hr, operation.Get(), "Discover descriptor", list, count);
    if (FAILED(hr)) return hr;
    if (count != 1) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    return Call<VectorAt>(list.Get(), UINT32{0}, &descriptor);
}

HRESULT GattSession::Connect(UINT64 address, USHORT serviceHandle) noexcept {
    ComPtr<IInspectable> factory, operation, created, services;
    HRESULT hr = RoGetActivationFactory(
        HStringReference(L"Microsoft.Bluetooth.Profiles.Gatt.Interface.GattClientDevice").Get(), DeviceFactoryId,
        reinterpret_cast<void**>(factory.GetAddressOf()));
    Trace("Activate GATT factory", hr);
    if (FAILED(hr)) return hr;

    hr = Call<CreateDeviceAsync>(factory.Get(), RemoteAddress{address, RandomAddress, 0},
                                 UINT32{0}, HSTRING{}, HSTRING{}, UINT32{0}, operation.GetAddressOf());
    if (SUCCEEDED(hr)) hr = Await(operation.Get(), created.GetAddressOf());
    if (SUCCEEDED(hr)) hr = created.CopyTo(DeviceInterfaceId, reinterpret_cast<void**>(device.GetAddressOf()));
    Trace("Create GATT device", hr);
    if (FAILED(hr)) return hr;

    hr = Call<FindServicesAsync>(device.Get(), HidServiceUuid, Cached, operation.ReleaseAndGetAddressOf());
    UINT32 count = 0;
    hr = FindList(hr, operation.Get(), "Discover HID service", services, count);
    if (FAILED(hr)) return hr;

    ServiceInfo selected{};
    for (UINT32 index = 0; index < count; ++index) {
        ServiceInfo candidate{};
        hr = Call<VectorAt>(services.Get(), index, &candidate);
        if (FAILED(hr)) return hr;
        if (candidate.uuid == HidServiceUuid &&
            (serviceHandle ? candidate.handle == serviceHandle : count == 1)) {
            selected = candidate;
            break;
        }
    }
    if (!selected.handle) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    hr = Call<OpenService>(device.Get(), selected, HidServiceOptions, UINT32{0}, service.GetAddressOf());
    if (SUCCEEDED(hr) && !service) hr = E_UNEXPECTED;
    Trace("Open HID service", hr, selected.handle);
    return hr;
}

HRESULT GattSession::AddRoute(const CharacteristicInfo& info, const GattEvents& events,
                              const ReportLengths& lengths) noexcept {
    ComPtr<IInspectable> characteristic, operation;
    HRESULT hr = Call<GetCharacteristic>(service.Get(), info, characteristic.GetAddressOf());
    if (FAILED(hr)) return hr;

    DescriptorInfo reference{};
    hr = FindDescriptor(info, ReportReferenceUuid, reference);
    if (FAILED(hr)) return hr;
    hr = Call<ReadDescriptorAsync>(characteristic.Get(), reference, Cached, DefaultSecurity, operation.GetAddressOf());
    AttributeValue value{};
    hr = ReadResult(hr, operation.Get(), "Read Report Reference", value);
    if (FAILED(hr)) return hr;
    if (value.length != 2 || value.bytes[1] < 1 || value.bytes[1] > 3) {
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }

    const BYTE id = value.bytes[0];
    const auto type = static_cast<ReportType>(value.bytes[1]);
    const USHORT length = lengths.Get(type, id);
    if (!length || (type == ReportType::Output && id != RumbleId)) return S_OK;
    if (FindRoute(type, id)) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    if ((type == ReportType::Input && !(info.properties & CanNotify)) ||
        (type == ReportType::Output && !(info.properties & CanWrite))) {
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }

    Route& route = routes[routeCount++];
    route.id = id;
    route.type = type;
    route.properties = info.properties;
    route.characteristic = std::move(characteristic);
    if (type == ReportType::Input) {
        hr = FindDescriptor(info, NotifyConfigUuid, route.cccd);
        if (FAILED(hr)) return hr;
        route.handler = Microsoft::WRL::Make<InputHandler>(events, id, length);
        if (!route.handler) return E_OUTOFMEMORY;
        hr = Call<AddValueChanged>(route.characteristic.Get(),
                                   static_cast<IValueChanged*>(route.handler.Get()), &route.token);
        Trace("Register input handler", hr, id);
        if (FAILED(hr)) return hr;
        route.subscribed = true;
    }
    Trace("Map Report", S_OK, (static_cast<UINT32>(type) << 8) | id);
    return S_OK;
}

HRESULT GattSession::DiscoverReports(const GattEvents& events, HidMetadata& metadata,
                                     ReportLengths& lengths) noexcept {
    HRESULT hr = Call<GetDiscovery>(service.Get(), discovery.GetAddressOf());
    if (FAILED(hr)) return hr;
    ComPtr<IInspectable> operation, list;
    UINT32 count = 0;
    hr = Call<FindCharacteristicsAsync>(discovery.Get(), Cached, operation.GetAddressOf());
    hr = FindList(hr, operation.Get(), "Discover HID characteristics", list, count);
    if (FAILED(hr)) return hr;

    CharacteristicInfo reports[MaxDiscoveredAttributes]{};
    UINT32 reportCount = 0;
    bool gotHidInfo = false;
    for (UINT32 index = 0; index < count; ++index) {
        CharacteristicInfo info{};
        hr = Call<VectorAt>(list.Get(), index, &info);
        if (FAILED(hr)) return hr;
        if (info.uuid == ReportUuid) {
            reports[reportCount++] = info;
        } else if (info.uuid == ReportMapUuid || info.uuid == HidInfoUuid) {
            ComPtr<IInspectable> characteristic;
            hr = Call<GetCharacteristic>(service.Get(), info, characteristic.GetAddressOf());
            if (FAILED(hr)) return hr;
            if (info.uuid == ReportMapUuid) {
                hr = ReadValue(characteristic.Get(), Uncached, "Read Report Map", metadata.reportMap);
                if (FAILED(hr)) return hr;
                Trace("Report Map bytes", S_OK, metadata.reportMap.length);
            } else {
                AttributeValue value{};
                hr = ReadValue(characteristic.Get(), Uncached, "Read HID Information", value);
                if (FAILED(hr)) return hr;
                if (value.length != 4) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                metadata.hidVersion = MAKEWORD(value.bytes[0], value.bytes[1]);
                metadata.countryCode = value.bytes[2];
                gotHidInfo = true;
            }
        }
    }
    if (!gotHidInfo || !ReadReportLengths(metadata.reportMap, lengths) ||
        lengths.Get(ReportType::Output, RumbleId) != RumbleBytes) {
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    for (UINT32 index = 0; index < reportCount; ++index) {
        hr = AddRoute(reports[index], events, lengths);
        if (FAILED(hr)) return hr;
    }
    bool hasInput = false;
    for (UINT32 id = 1; id < 256; ++id) {
        if (lengths.Get(ReportType::Input, static_cast<BYTE>(id))) {
            if (!FindRoute(ReportType::Input, static_cast<BYTE>(id))) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            hasInput = true;
        }
    }
    if (!hasInput || !FindRoute(ReportType::Output, RumbleId)) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    return S_OK;
}

Route* GattSession::FindRoute(ReportType type, BYTE id) noexcept {
    for (UINT32 index = 0; index < routeCount; ++index) {
        if (routes[index].type == type && routes[index].id == id) return &routes[index];
    }
    return nullptr;
}

HRESULT GattSession::SetNotifications() noexcept {
    constexpr BYTE enableNotify[] = {1, 0};
    ComPtr<IBuffer> value;
    HRESULT hr = MakeBuffer(enableNotify, sizeof(enableNotify), value);
    if (FAILED(hr)) return hr;
    for (UINT32 index = 0; index < routeCount; ++index) {
        const Route& route = routes[index];
        if (!route.subscribed) continue;
        ComPtr<IInspectable> operation, result;
        hr = Call<WriteDescriptorAsync>(route.characteristic.Get(), route.cccd, DefaultSecurity,
                                        value.Get(), operation.GetAddressOf());
        hr = Complete(hr, operation.Get(), "Enable input notifications", result);
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}

HRESULT GattSession::Start(UINT64 address, USHORT serviceHandle, const GattEvents& events,
                          HidMetadata& metadata, ReportLengths& lengths) noexcept {
    HRESULT hr = Connect(address, serviceHandle);
    if (FAILED(hr)) return hr;
    // Match the inbox driver's active HID mode. Otherwise bthserv can release
    // the link after completing discovery and the initial CCCD writes.
    hr = Call<SetDeviceConnectionMode>(device.Get(), MaintainConnection);
    Trace("Set GATT device connection mode", hr, MaintainConnection);
    if (FAILED(hr)) return hr;
    hr = Call<SetServiceConnectionMode>(service.Get(), MaintainConnection);
    Trace("Set HID service connection mode", hr, MaintainConnection);
    if (FAILED(hr)) return hr;
    hr = DiscoverReports(events, metadata, lengths);
    if (FAILED(hr)) return hr;

    serviceHandler = Microsoft::WRL::Make<ServiceHandler>(events);
    if (!serviceHandler) return E_OUTOFMEMORY;
    hr = Call<AddServiceStatusChanged>(service.Get(), static_cast<IServiceStatusChanged*>(serviceHandler.Get()),
                                       &serviceToken);
    Trace("Register service state handler", hr);
    if (FAILED(hr)) return hr;
    serviceSubscribed = true;
    hr = SetNotifications();
    if (FAILED(hr)) return hr;
    startupDeadline = 0;
    return S_OK;
}

GattSession::~GattSession() noexcept {
    if (serviceHandler) serviceHandler->Detach();
    if (serviceSubscribed) {
        Trace("Remove service state handler", Call<RemoveServiceStatusChanged>(service.Get(), serviceToken));
    }
    for (UINT32 index = 0; index < routeCount; ++index) {
        auto& route = routes[index];
        if (route.handler) route.handler->Detach();
        if (route.subscribed) {
            Trace("Remove input handler", Call<RemoveValueChanged>(route.characteristic.Get(), route.token), route.id);
        }
    }
}

HRESULT OpenGatt(UINT64 address, USHORT serviceHandle, HANDLE stop, const GattEvents& events,
                 HidMetadata& metadata, ReportLengths& lengths, GattSession*& session) noexcept {
    session = nullptr;
    auto candidate = new (std::nothrow) GattSession(stop);
    if (!candidate) return E_OUTOFMEMORY;
    const HRESULT hr = candidate->Start(address, serviceHandle, events, metadata, lengths);
    Trace("Initialize Stadia HOGP", hr);
    if (FAILED(hr)) {
        delete candidate;
    } else {
        session = candidate;
    }
    return hr;
}

HRESULT RefreshNotifications(GattSession& session, bool& connected) noexcept {
    UINT32 status = 0;
    HRESULT hr = Call<GetServiceStatus>(session.service.Get(), &status);
    Trace("HID service status", hr, status);
    connected = SUCCEEDED(hr) && status == ServiceConnected;
    if (connected) {
        hr = session.SetNotifications();
    }
    return hr;
}

HRESULT ReadReport(GattSession& session, ReportType type, BYTE id, AttributeValue& value) noexcept {
    const Route* route = session.FindRoute(type, id);
    if (!route || !(route->properties & CanRead)) return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    return session.ReadValue(route->characteristic.Get(), Uncached, "Read HID report", value);
}

HRESULT WriteReport(GattSession& session, ReportType type, BYTE id, const BYTE* data, UINT32 size) noexcept {
    const Route* route = session.FindRoute(type, id);
    if (!route || !(route->properties & CanWrite)) return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    ComPtr<IBuffer> value;
    HRESULT hr = MakeBuffer(data, size, value);
    if (FAILED(hr)) return hr;
    ComPtr<IInspectable> operation, result;
    hr = Call<WriteCharacteristicAsync>(route->characteristic.Get(), WriteWithResponse, Encrypted,
                                        value.Get(), operation.GetAddressOf());
    return session.Complete(hr, operation.Get(), "Write HID report with response", result);
}

void CloseGatt(GattSession* session) noexcept { delete session; }

} // namespace stadia
