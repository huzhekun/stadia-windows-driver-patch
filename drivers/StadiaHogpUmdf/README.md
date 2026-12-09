# Stadia HID over GATT UMDF driver

`StadiaHogpUmdf.dll` is a source-built x64 UMDF 2 transport for the paired
Google Stadia Controller in Bluetooth mode. Windows handles BLE discovery,
pairing and bonding. The driver starts on the resulting `0x1812` service node
for VID `18D1` and PID `9400`. The INF uses the inbox `mshidumdf` and `WUDFRd`
services and loads one UMDF DLL from the Driver Store. [Package INF](StadiaHogpUmdf.inf)

## Startup and report routing

1. Read the Bluetooth address, HID service handle, vendor ID, product ID and
   revision from the service node. These are the properties the inbox DLL
   reads through `HogpDevice::GetDeviceInformation` and `GetDeviceAddress`.
   Report the native VID, PID and revision to HIDClass.
2. Activate `Microsoft.Bluetooth.Profiles.Gatt.Interface.GattClientDevice`,
   create the client for the controller's random address, discover the HID
   service and open the service matching the PnP handle. The driver accepts a
   single matching HID service if the handle property is unavailable. Set
   connection mode `2` on the device client and HID service to hold the BLE
   link while the driver is in D0.
3. Read HID Information (`0x2A4A`) and the controller's Report Map (`0x2A4B`).
   Return the Report Map bytes to HIDClass. Use the numbered report lengths
   from the map to validate the GATT payloads.
4. Discover HID Report characteristics (`0x2A4D`) and read their Report
   Reference descriptors (`0x2908`). Route reports by ID and type. Register
   input notifications and enable each input's CCCD (`0x2902`). Prefix incoming
   payloads with their report ID before completing queued HID reads. Dispatch
   feature and direct input reads where the controller exposes those reports.
   [Bluetooth HID over GATT profile](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/HOGP_v1.0/out/en/index-en.html)
5. Accept output report `0x05` when its characteristic has the `Write` bit.
   `HidD_SetOutputReport` and HID writes queue a five-byte report, remove the
   ID byte and send the four motor bytes with response. Complete the HID
   request based on the GATT communication result. [UMDF HID report IOCTL](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/hidport/ni-hidport-ioctl_umdf_hid_set_output_report)

One worker owns the GATT session and serializes report operations. A service
status event triggers notification setup again on reconnect. On D0 exit, the
worker cancels its pending GATT wait, detaches the callbacks, removes their
registrations, and releases the session. The driver purges pending HID requests
and rediscovers the service and report handles on its next D0 entry.

## Private GATT ABI trace

The x64 vtable uses zero-based slots, including `IUnknown` and `IInspectable`.
These private calls are isolated in [PrivateGatt.cpp](PrivateGatt.cpp).
The trace used public Microsoft symbols for the inbox HOGP DLL `10.0.26100.9818`
and `Microsoft.Bluetooth.Service.dll` `10.0.26100.9974`.

| Inbox symbol | RVA | Operation |
| --- | --- | --- |
| `HogpDevice::DevicePrepareHardware` | `0xBD34` | Reads the device information before WinRT initialization and GATT startup |
| `HogpGattAdapter::CreateHidDevice` | `0x15984` | Activates the factory and calls slot 6 with random address type `1` |
| `HogpGattAdapter::CreateHidService` | `0x15D78` | Discovers and opens HID using device slots 11 and 14. Matches the service attribute handle |
| `HogpGattAdapter::ReadCharacteristicValue` | `0x1C380` | Reads a characteristic through slot 7 |
| `HogpGattAdapter::SubscribeToReportNotifications` | `0x1DC08` | Registers a value callback through characteristic slot 11 and writes the CCCD through slot 10 |
| `HogpGattAdapter::OnServiceStatusChanged` | `0x190FC` | Checks for connected status `1` and restores input subscriptions |
| `HogpGattAdapter::UpdateConnectionMode` | `0x1F848` | Sets connection mode through device slot 7 and service slot 8. `DevicePrepareHardware` selects mode `2` through the helper at `0xB86C` |
| `HogpIo::HidOverGattIoDeviceControl` | `0x275F4` | Passes write option `0` from the `HidD_SetOutputReport` case at `0x279C4` |
| `HogpGattAdapter::WriteReportCharacteristicValueAsync` | `0x203BC` | Passes that write option through to characteristic slot 8 at `0x206A1` |

The service DLL's characteristic vtable confirms read, write, descriptor read,
descriptor write and the add/remove notification pair at slots 7–12. Its
service vtable exposes status at slot 6 and the service status event at slots
13–14. WinStadia corroborates the shape of device creation, discovery, service
open and Report Reference reads. For the output write option this driver
follows the traced inbox `HidD_SetOutputReport` path that drove the motors
in the patched clone test. [WinStadia ABI reference](https://github.com/aisk/WinStadia/blob/v0.2.0/driver/private-gatt.cpp) · [Patched clone test](../../docs/verified-builds.md)

## Build and test

Use Visual Studio with the x64 C++ tools and WDK integration, plus a matching
Windows SDK and WDK. From the repository root:

```powershell
.\drivers\StadiaHogpUmdf\Build.ps1
```

The builder produces `StadiaHogpUmdf.inf`, `StadiaHogpUmdf.dll` and
`StadiaHogpUmdf.cat` under `artifacts\StadiaHogpUmdf\package`. To sign the
catalog with the local test certificate, run the build with
`-CertificateSubject 'CN=StadiaHogpTest'`. The repository's certificate script
can create and trust that certificate on a test machine.
[New-StadiaHogpTestCertificate.ps1](../../scripts/New-StadiaHogpTestCertificate.ps1)

On a Windows 11 x64 test machine configured to accept test-signed drivers,
pair the controller and use Device Manager → Update driver → Let me pick →
Have Disk on its Bluetooth LE HID service. Select `StadiaHogpUmdf.inf` and
confirm that the service starts with the new driver. The package targets
build `26100` and newer. The private GATT ABI still needs validation for each
Windows release used for testing.

With the driver bound, verify the native VID, PID and revision and the gamepad
collection's 11-byte input and 5-byte output reports. Press a button, then
use `HidD_SetOutputReport` to send `05 FF FF FF FF` briefly, immediately
followed by `05 00 00 00 00`. Confirm that the motors start and stop, then
repeat after reconnecting the controller. Choose the inbox **Bluetooth Low
Energy GATT compliant HID device** driver in Device Manager to return to the
inbox binding.

To trace binding and report I/O, use the driver ETW provider in an elevated
PowerShell session. The `Transport` event records the stage and HRESULT.
GATT completions include the communication status in `Detail`.

```powershell
logman start StadiaHogpUmdf -p '{8301c58b-3406-46c0-96c5-6034172f91f4}' -o StadiaHogpUmdf.etl -ets
# Bind the package and exercise input and rumble.
logman stop StadiaHogpUmdf -ets
tracerpt StadiaHogpUmdf.etl -of XML -o StadiaHogpUmdf.xml
```

## Verification record

On Windows 11 26H2 `26300.9974`, Visual Studio 18 and WDK `10.0.28000.0`
built the x64 DLL with export `FxDriverEntryUm`. InfVerif accepted the INF,
Inf2Cat generated the catalog with zero errors or warnings, and SignTool
verified the locally signed catalog for both the DLL and INF. A report map
parser probe covered numbered input, output and feature reports, cross-item
bit counts, Push/Pop and malformed maps.

The first live build opened the HID service and returned its Report Map to
HIDClass. Its link then dropped after startup. The trace showed the service
transitioning to disconnected and the rumble writes returning Win32 `1167`.
Removing the pairing and pairing again selected the older patched clone package
on this test machine. Its input and output results provided the comparison
for the standalone driver.

After adding the active connection mode, build `0.1.1.0` bound as `oem111.inf`
with problem code `0`. `WUDFHost` loaded the standalone DLL from the Driver
Store. HIDClass exposed VID `18D1`, PID `9400`, revision `0100`, an 11-byte
input report, a 5-byte output report, and no feature report. A button press
produced an 11-byte report with ID `0x03`. Both `HidD_SetOutputReport`
calls for the rumble pulse and stop succeeded on the standalone binding.
The trace recorded GATT communication status `0` for both writes with
response. After a controller disconnect and reconnect with the pairing
intact, Windows retained `oem111.inf`. The transport opened a new HID
session, read the 182-byte Report Map again and enabled input notifications.
Another button press produced an 11-byte report, and another pair of rumble
writes completed with GATT communication status `0`.
