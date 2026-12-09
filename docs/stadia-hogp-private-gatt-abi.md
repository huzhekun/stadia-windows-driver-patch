# Private GATT ABI used by StadiaHogpUmdf

The driver calls the Windows Bluetooth Support Service (`bthserv`) through the
private WinRT class `Microsoft.Bluetooth.Profiles.Gatt.Interface.GattClientDevice`.
The WDF driver lifecycle, HID IOCTLs, COM activation and WinRT buffers use public
interfaces. The GATT client methods, result types and event delegates below are
the undocumented part of the transport. [PrivateGatt.cpp](../drivers/StadiaHogpUmdf/PrivateGatt.cpp) · [WDF HID minidrivers](https://learn.microsoft.com/en-us/windows-hardware/drivers/wdf/creating-umdf-hid-minidrivers)

The ABI was traced on x64 using public Microsoft symbols for
`Microsoft.Bluetooth.Profiles.HidOverGatt.dll` `10.0.26100.9818` and
`Microsoft.Bluetooth.Service.dll` `10.0.26100.9974`. Binding, input and output
were exercised on Windows 11 26H2 `26300.9974`. The INF's minimum build is a
PnP selection rule. Compatibility with later builds depends on this private
ABI. [Live verification record](../drivers/StadiaHogpUmdf/README.md#verification-record)

## Calling convention and activation

`Call<Slot>` calls an x64 COM method that returns `HRESULT`. The signatures
below omit the implicit object pointer. Slots are zero-based. `IUnknown`
occupies slots 0–2 and `IInspectable` occupies slots 3–5. The tables name
the actual slot and the alias used by this driver's source. `operation**`
and similar shorthand identify the object returned through an out-parameter.
The driver stores the returned interfaces in `ComPtr<IInspectable>`.

| Operation | Identity |
| --- | --- |
| `RoGetActivationFactory` | `IGattClientDeviceStatics` IID `cbaa1a5f-dcef-508b-acc6-158f1e160c0f` on the runtime class above |
| Device creation result `QueryInterface` | `IGattClientDevice` IID `6bbede1f-797f-5c17-8ac7-3f342037cb59` |

### Factory and device

| Slot | Symbol and driver alias | Arguments and use |
| --- | --- | --- |
| 6 | Factory `CreateAsync` (`CreateDeviceAsync`) | `RemoteAddress, UINT32, HSTRING, HSTRING, UINT32, operation**`. The driver passes the PnP Bluetooth address with random address type `1`, followed by `0, nullptr, nullptr, 0`. |
| 7 | Device `put_ConnectionMode` (`SetDeviceConnectionMode`) | `UINT32 mode`. Sets `2` after the HID service is opened. |
| 11 | Device `GetPrimaryServicesByUuidAsync` (`FindServicesAsync`) | `GUID uuid, UINT32 cache, operation**`. Discovers primary service `0x1812` with cache option `0`. |
| 14 | Device `CreateClientService` (`OpenService`) | `ServiceInfo, UINT64 sharingOptions, UINT32 mode, service**`. Opens the matching service with the `GattClientServiceSharingOptions` aggregate passed as `0x0000000100000001` and initial mode `0`. |

### Service and service discovery

| Slot | Symbol and driver alias | Arguments and use |
| --- | --- | --- |
| 6 | Service `get_Status` (`GetServiceStatus`) | `UINT32* status`. The driver treats `1` as connected. |
| 8 | Service `put_ConnectionMode` (`SetServiceConnectionMode`) | `UINT32 mode`. Sets `2` together with the device setting. |
| 11 | Service `GetServiceDiscovery` (`GetDiscovery`) | `discovery**`. Gets the discovery interface for the opened service. |
| 12 | Service `GetCharacteristic` | `CharacteristicInfo, characteristic**`. Opens each relevant characteristic from its discovery record. |
| 13 | Service `add_ServiceStatusChanged` (`AddServiceStatusChanged`) | `IServiceStatusChanged*, EventRegistrationToken*`. Registers the service status delegate and returns its removal token. |
| 14 | Service `remove_ServiceStatusChanged` (`RemoveServiceStatusChanged`) | `EventRegistrationToken`. Removes the service status registration during session teardown. |
| 8 | Discovery `GetCharacteristicsAsync` (`FindCharacteristicsAsync`) | `UINT32 cache, operation**`. Lists characteristics in the HID service with cache option `0`. |
| 11 | Discovery `GetDescriptorsByUuidAsync` (`FindDescriptorsAsync`) | `CharacteristicInfo, GUID uuid, UINT32 cache, operation**`. Finds one Report Reference (`0x2908`) or Client Characteristic Configuration Descriptor (CCCD, `0x2902`) with cache option `0`. |

### Characteristic

| Slot | Symbol and driver alias | Arguments and use |
| --- | --- | --- |
| 7 | `ReadCharacteristicValueAsync` (`ReadCharacteristicAsync`) | `UINT32 cache, UINT32 security, operation**`. Reads HID Information, the Report Map and requested HID report values with cache option `1` and security flag `1`. |
| 8 | `WriteCharacteristicValueAsync` (`WriteCharacteristicAsync`) | `UINT32 writeOption, UINT32 security, IBuffer*, operation**`. Writes output or feature payloads with response using option `0` and security flag `1`. |
| 9 | `ReadDescriptorValueAsync` (`ReadDescriptorAsync`) | `DescriptorInfo, UINT32 cache, UINT32 security, operation**`. Reads the two-byte Report Reference with cache and security options `0`. |
| 10 | `WriteDescriptorValueAsync` (`WriteDescriptorAsync`) | `DescriptorInfo, UINT32 security, IBuffer*, operation**`. Writes `01 00` to the input CCCD with security option `0`. |
| 11 | `add_CharacteristicValueChanged` (`AddValueChanged`) | `IValueChanged*, EventRegistrationToken*`. Registers the input delegate before the CCCD write. |
| 12 | `remove_CharacteristicValueChanged` (`RemoveValueChanged`) | `EventRegistrationToken`. Removes the registration during session teardown. |

The implementation uses cache option `0` for cached discovery and Report
Reference reads, cache option `1` for uncached characteristic values, and
security flags `0` and `1` for default and encrypted operations respectively.
These values belong to the private ABI. In particular, the write option `0`
comes from tracing the inbox `HidD_SetOutputReport` case through the actual
characteristic call and observing successful acknowledged writes on the live
driver.

### Async results and vectors

| Object and slot | Method and driver alias | Use |
| --- | --- | --- |
| Private `IAsyncOperation<T>`, 8 | `GetResults` (`AsyncResults`) | Returns a device or a GATT result via `IInspectable**`. |
| Discovery, read or write result, 6 | `get_CommunicationStatus` (`ResultStatus`) | Returns a `UINT32` GATT communication status. |
| `GattClientReadResult`, 8 | `get_Value` (`ResultValue`) | Returns the characteristic or descriptor value via `IBuffer**`. |
| Discovery result, 9 | `get_Services`, `get_Characteristics` or `get_Descriptors` (`ResultList`) | Returns the appropriate vector view via `IInspectable**`. |
| Vector view, 6 | `GetAt` (`VectorAt`) | Takes `UINT32 index, T* output`. `T` is the service, characteristic or descriptor record expected by that vector. |
| Vector view, 7 | `get_Size` (`VectorSize`) | Returns the item count via `UINT32*`. The driver caps each discovery list at 64 entries. |

The worker queries public `IAsyncInfo` on each operation and polls its status
with 10 ms waits that the stop event can interrupt. When the operation completes,
it gets the result from slot 8. On error it uses the async HRESULT. On stop or
timeout it requests cancellation. It calls `Close` before releasing the async
operation. The polling deadline is 5 seconds per operation, with a 15-second
startup deadline shared between operations during initialization.
[IAsyncInfo documentation](https://learn.microsoft.com/en-us/uwp/api/windows.foundation.iasyncinfo)

A successful async HRESULT is followed by a GATT result check. The driver
maps communication status `0` to success, `1` to device disconnected, `3` to
access denied, and other values to generic I/O failure. The ETW `Transport`
event logs the HRESULT as `Result` and the raw GATT status as `Detail` on
GATT completion records. `Detail` is `UINT32_MAX` if a status could not be
read. Public `IBuffer`, `IBufferFactory` and `IBufferByteAccess` handle the
value bytes. The driver caps an attribute value at 512 bytes.

### Event delegates

These interfaces derive from `IUnknown`. In both cases `Invoke` is slot 3
and returns `HRESULT`. WRL supplies `IFastRundown` and free-threaded marshaling.
Registration returns an `EventRegistrationToken` specific to the subscribing
object. Teardown detaches the driver context before removing the registrations.

| Delegate | IID | `Invoke` arguments and handling |
| --- | --- | --- |
| `IValueChanged` | `66cb47b3-f9eb-5f67-b7a1-da7a96b7ab56` | `IInspectable* sender, IBuffer* value, DateTime timestamp`. Copies and validates the value, then queues the input report with the route's report ID. |
| `IServiceStatusChanged` | `b4428465-1fc7-518c-8ff6-a43638872049` | `IInspectable* sender, IInspectable* args`. Signals the worker to query the service's current status. |

### Record layouts and PnP handle

The records below are passed by value where indicated above. Aggregates larger
than 8 bytes use the x64 indirect argument convention. The vector's `GetAt`
writes into a record supplied by the driver.

| Record | Size | Byte offsets in this implementation |
| --- | --- | --- |
| `RemoteAddress` | 16 | `0` address (`UINT64`), `8` type (`UINT32`), `12` zero-initialized reserved field |
| `ServiceInfo` | 28 | `0` / `2` first and last handles, `4` UUID, `20` flags, `24` service handle |
| `CharacteristicInfo` | 32 | `0` / `2` first and last handles, `4` UUID, `20` property bits, `24` declaration handle, `26` value handle, `28` reserved field |
| `DescriptorInfo` | 24 | Opaque record copied from the discovery result and passed back to the characteristic's descriptor methods |

The HID service node provides the attribute handle as a `DEVPROP_TYPE_UINT16`
property. The inbox DLL exposes its symbol as
`DEVPKEY_Bluetooth_GattService_AttributeHandle`. The property key is
`{AA4BCF1E-88C7-4342-A68A-604A269523E0}`, PID `2`. The driver queries it with
public `WdfDeviceQueryPropertyEx` and matches the value against `ServiceInfo`.
It accepts a unique matching HID service when the property is absent.
[ReadDeviceIdentity](../drivers/StadiaHogpUmdf/Driver.cpp)

## Inbox trace anchors

The addresses in this table are RVAs in the x64 HOGP DLL `10.0.26100.9818`.
Method names in the ABI tables also come from the Bluetooth Service DLL's
public PDB. The slots can be checked against the symbolized vtables for
`GattClientDevice`, `GattClientService`, `GattClientServiceDiscovery`,
`GattClientCharacteristic`, and the result classes.

| Inbox symbol | RVA | Observation |
| --- | --- | --- |
| `HogpDevice::DevicePrepareHardware` | `0xBD34` | Reads the device identity and starts the GATT client. The helper at `0xB86C` selects connection mode `2`. |
| `HogpGattAdapter::CreateHidDevice` | `0x15984` | Activates the factory and calls slot 6 with random address type `1`. |
| `HogpGattAdapter::CreateHidService` | `0x15D78` | Selects the HID service by attribute handle and uses device slots 11 and 14. |
| `HogpGattAdapter::ReadCharacteristicValue` | `0x1C380` | Reads through characteristic slot 7. |
| `HogpGattAdapter::SubscribeToReportNotifications` | `0x1DC08` | Registers the delegate through characteristic slot 11 and writes the CCCD through slot 10. |
| `HogpGattAdapter::OnServiceStatusChanged` | `0x190FC` | Tests for connected state `1` and restores input notifications. |
| `HogpGattAdapter::UpdateConnectionMode` | `0x1F848` | Updates the device at slot 7 and the service at slot 8. |
| `HogpIo::HidOverGattIoDeviceControl` | `0x275F4` | The `HidD_SetOutputReport` case at `0x279C4` passes write option `0`. |
| `HogpGattAdapter::WriteReportCharacteristicValueAsync` | `0x203BC` | Forwards the write option to characteristic slot 8 at `0x206A1`. |

## Documented alternatives and related drivers

Microsoft documents both the WDF HID transport boundary and general-purpose
WinRT and Win32 GATT clients. Its published HID transport guidance points
Bluetooth LE devices at the inbox minidriver. A public replacement for the
Stadia transport would need to open this controller's `0x1812` service, read
`0x2A4B`, subscribe to input and write the rumble characteristic with response
from `WUDFHost`. [Microsoft HID transport guidance](https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/transport-minidrivers) · [Public WinRT GATT client](https://learn.microsoft.com/en-us/windows/apps/develop/devices-sensors/gatt-client) · [Win32 GATT writes](https://learn.microsoft.com/en-us/windows/win32/api/bluetoothleapis/nf-bluetoothleapis-bluetoothgattsetcharacteristicvalue)

| Project | Approach |
| --- | --- |
| [WinStadia](https://github.com/aisk/WinStadia#how-it-works) | Keeps inbox HOGP for Bluetooth input, presents an Xbox/XInput device and sends rumble through the same private GATT runtime class. Its source records public WinRT `DeniedBySystem` / `AccessDenied` on the HID service and failed Win32 service opens, including attempts in the UMDF host. [Public API experiments](https://github.com/aisk/WinStadia/blob/v0.2.0/driver/bluetooth.c#L109-L135) |
| [StadiaLink](https://github.com/minysito/StadiaLink) and [StadiaRumble](https://github.com/wizardwiener/StadiaRumble) | WinStadia derivatives with Xbox/XInput presentation. StadiaLink documents its private Bluetooth transport. StadiaRumble's GATT code still uses the private class and includes version-specific slot handling. [StadiaRumble GATT source](https://github.com/wizardwiener/StadiaRumble/blob/v1.1.1/driver/private-gatt.cpp) |
| [Linux `hid-google-stadiaff`](https://github.com/torvalds/linux/blob/master/drivers/hid/hid-google-stadiaff.c) | In-kernel force-feedback driver for Stadia USB and Bluetooth. It passes output report `0x05` to the Linux HID layer via `hid_hw_request`. |
| [Stadia dongle passthrough](https://github.com/huzhekun/stadia-dongle-passthrough) | Moves the BLE host to an external adapter and presents a USB Xbox controller to Windows. Its direct WinRT tests reported denied access while Windows owned the HID service. |

An x64 desktop probe on Windows `26300.9974` tested the documented APIs with
the controller connected and `StadiaHogpUmdf` `0.1.1.0` bound. It used the
controller's Device Information Service (`0x180A`) as a positive control.

| Public API | Stadia HID service (`0x1812`) | Device Information Service (`0x180A`) |
| --- | --- | --- |
| WinRT `GetGattServicesForUuidAsync` | Found one service | Found one service |
| WinRT `DeviceAccessInformation.CurrentStatus` | `DeniedBySystem` | `Allowed` |
| WinRT `GetCharacteristicsAsync` | `AccessDenied`, zero characteristics | `Success`, five characteristics |
| WinRT `GattDeviceService.FromIdAsync` | Returned null | Opened and listed five characteristics |
| Win32 `CreateFileW` on the enabled GATT service interface | Failed with Win32 `31` (`ERROR_GEN_FAILURE`) | Opened. The `BluetoothGATTGetCharacteristics` buffer-size query reported five characteristics. |

These results establish the access limit for the tested desktop process.
WinStadia's separate tests cover its UMDF host. The reviewed Windows drivers
use the private GATT path for Stadia BLE rumble, and a supported backend for
this native Windows service node remains unverified. The documented Windows
HID APIs already work above the standalone transport. An inbox fix that
accepts the Stadia output characteristic would make the same application
path work through Microsoft's transport. [Inbox validator trace](HidOverGatt-2026-12-08-analysis.md)
