# Stadia HID over GATT UMDF driver

`StadiaHogpUmdf.dll` is a source-built x64 UMDF 2 transport for the paired
Google Stadia Controller in Bluetooth mode. Windows handles BLE discovery,
pairing and bonding. The driver starts on the resulting `0x1812` service node
for VID `18D1` and PID `9400`. The INF uses the inbox `mshidumdf` and `WUDFRd`
services and loads one UMDF DLL from the Driver Store. [Package INF](StadiaHogpUmdf.inf)

- [Pairing and HID startup](../../docs/stadia-hogp-pairing-flow.md) covers the
  Windows Bluetooth bond, PnP binding, input, rumble and reconnect.
- [Private GATT ABI](../../docs/stadia-hogp-private-gatt-abi.md) lists the
  calls and callbacks, symbol evidence and results from testing public APIs.

## Build and test

Use Visual Studio with the x64 C++ tools and WDK integration, plus a matching
Windows SDK and WDK. From the repository root:

```powershell
.\drivers\StadiaHogpUmdf\Build.ps1
```

The builder produces `StadiaHogpUmdf.inf`, `StadiaHogpUmdf.dll` and an
unsigned `StadiaHogpUmdf.cat` under `artifacts\StadiaHogpUmdf\package`.
To create a locally trusted certificate and sign the catalog, run the next
two commands from an elevated PowerShell prompt.

```powershell
.\scripts\New-StadiaHogpTestCertificate.ps1
.\drivers\StadiaHogpUmdf\Build.ps1 -CertificateSubject 'CN=StadiaHogpTest'
```

The installed package needs a trusted catalog signature. It ships one
user-mode DLL and uses Windows' existing signed kernel components. On the
test PC, kernel Code Integrity enforcement was enabled and Windows test mode
was off when the locally signed package was staged and loaded. WinStadia
automates the same trust and catalog signing steps at install time and
deletes its one-use signing key. This repo retains its local development key
for repeat builds. [Certificate script](../../scripts/New-StadiaHogpTestCertificate.ps1) · [WinStadia installer](https://github.com/aisk/WinStadia/blob/v0.2.0/driver/install.ps1#L45-L72) · [Windows driver signing](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/driver-signing)

Pair the controller on Windows 11 x64, then use Device Manager → Update
driver → Let me pick → Have Disk on its Bluetooth LE HID service. Select
`StadiaHogpUmdf.inf` and confirm that the service starts. The package targets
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
bit counts, Push/Pop and malformed maps. On that boot,
`SystemCodeIntegrityInformation` reported options `0xE001`, with kernel
enforcement enabled, test mode off and user-mode Code Integrity enforcement
off. [Code Integrity flags](https://learn.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntquerysysteminformation)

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
