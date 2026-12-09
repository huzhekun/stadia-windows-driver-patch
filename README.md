# Stadia Controller Bluetooth Rumble on Windows

Over Bluetooth, the Google Stadia Controller works as a gamepad on Windows,
but rumble does not. This project builds a Stadia-only, patched copy of
Windows' own HID-over-GATT (HOGP) UMDF driver so that rumble works through
the standard `HidD_SetOutputReport` API. Games, Steam Input, DSX and other
HID apps can then drive the motors.

The rest of the Windows Bluetooth and HID stack is untouched, and other
Bluetooth devices keep using Microsoft's driver. The patch is built locally
from **your own** Windows DLL. This repository contains no Microsoft
binaries.

This branch also contains an experimental standalone UMDF transport built from
source. See the [StadiaHogpUmdf driver](drivers/StadiaHogpUmdf/README.md) for
its locally signed installation and verification record, the
[pairing and HID startup flow](docs/stadia-hogp-pairing-flow.md), and the
[private GATT ABI and public API probe](docs/stadia-hogp-private-gatt-abi.md).

> **Patched-clone workflow.** The instructions below build a modified Microsoft
> driver binary and describe testing it in Windows test mode. Anti-cheat
> software may refuse to run in test mode.

## Why The Patch Is Needed

The Stadia Controller exposes HID output report `0x05` (two 16-bit motor
magnitudes) on a GATT characteristic that supports:

```text
Read + Write With Response
```

Windows' HID-over-GATT discovery requires an output characteristic to
support:

```text
Read + Write With Response + Write Without Response
```

When `Write Without Response` is missing, Windows leaves the characteristic
out of its report map. Input still works, but every output report fails with
Win32 error `87`, so nothing can make the controller rumble. A wired USB
connection is not affected.

The patched clone changes that one property test from
`WriteWithoutResponse (0x04)` to `Write (0x08)`. That is a single byte in
`ValidateAndAddReportCharacteristicToMap`. Windows' existing
`HidD_SetOutputReport` path then sends a GATT write with response, which
the controller supports.

As of 2026-12-08, no released or Insider Windows build has relaxed this
check. See [docs/](docs/) for the symbol-backed analysis of each build.

> **Driver-free registry experiment (separate branch):** findings from
> trying a registry-only approach are kept on the
> [`docs/gatt-cache-registry-findings`](https://github.com/huzhekun/stadia-windows-driver-patch/tree/docs/gatt-cache-registry-findings)
> branch. The approach was adapted from the
> [Nefarius.Utilities.Bluetooth](https://github.com/nefarius/Nefarius.Utilities.Bluetooth)
> SDP patcher and edits Windows' cached GATT database instead of the
> driver. It gave rumble on the unmodified inbox driver, but Windows undid
> the edit when the controller reconnected. Read
> [GattCache-registry-experiment.md](https://github.com/huzhekun/stadia-windows-driver-patch/blob/docs/gatt-cache-registry-findings/docs/GattCache-registry-experiment.md)
> on that branch.

## Architecture

```text
HID application (game, Steam, DSX, ...)
    |
HidD_SetOutputReport, report 0x05
    |
mshidumdf.sys
    |
Stadia.HidOverGatt.dll   <- patched copy, Stadia controller only
    |
Windows Bluetooth LE / GATT stack
    |
Stadia Controller
```

The driver package binds only to the Stadia Controller's Bluetooth HOGP
service:

```text
BTHLEDevice\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&0218d1_PID&9400
```

The controller must already be switched to Bluetooth mode, using Google's
Stadia Bluetooth firmware update.

## Requirements

- Windows 11 x64 with one of the [supported HOGP DLL builds](#supported-source-builds)
- Visual Studio with the Windows Driver Kit (for `Inf2Cat`, `signtool` and `devcon`)
- An elevated PowerShell prompt
- A code-signing certificate in `Cert:\CurrentUser\My` (the scripts default to
  `CN=StadiaHogpTest`; see below)
- Test mode, or a boot with driver signature enforcement disabled

## Build And Install

1. Create and trust a local signing certificate (once per machine), from an
   elevated PowerShell prompt:

   ```powershell
   .\scripts\New-StadiaHogpTestCertificate.ps1
   ```

   This creates a self-signed certificate and trusts it on this machine only.
   Keep its private key to yourself, and never trust a certificate someone
   else sends you.

2. Turn on test mode and reboot:

   ```powershell
   bcdedit /set testsigning on
   ```

3. Pair the controller over Bluetooth, then run from an elevated PowerShell
   prompt:

   ```powershell
   .\scripts\Patch-And-Install-Current-StadiaHogp.ps1
   ```

This script:

1. Copies the current system HOGP DLL.
2. Requires exactly one known unpatched validator signature, and fails
   without installing anything if the signature does not match.
3. Patches only the copied DLL. The original Windows DLL is never modified.
4. Removes the copied DLL's now-invalid Microsoft signature.
5. Generates and signs a catalog for the clone package.
6. Stages the package in the Driver Store.
7. Force-binds the Stadia HOGP service to the package.
8. Verifies the selected driver after binding.

To build and stage without rebinding a connected controller:

```powershell
.\scripts\Patch-And-Install-Current-StadiaHogp.ps1 -StageOnly
```

Packages are written under `artifacts/`, which Git ignores. To install a
built package manually through Device Manager, use Update driver, Browse my
computer, Let me pick, Have Disk, then select the package's
`StadiaHogpPatchedClone.inf`. Don't use the plain browse search if Windows
says the best driver is already installed.

After a Windows update replaces the HOGP DLL, rerun the script to rebuild
from the new DLL.

## Build From Another DLL

To build from an extracted or preview-build DLL:

```powershell
.\scripts\Build-StadiaHogpPatchedClone.ps1 `
    -SourceDll C:\path\to\Microsoft.Bluetooth.Profiles.HidOverGatt.dll `
    -OutputDirectory .\artifacts\StadiaHogpPatchedClonePackage

.\scripts\Install-StadiaHogpPatchedClone.ps1
```

## Verify The Binding

```powershell
pnputil /enum-devices /connected /class HIDClass /drivers
```

The Stadia HOGP service should show:

```text
Device Description: Stadia Controller Patched HID over GATT
Driver Name:         oem*.inf
Status:              Started
```

## Supported Source Builds

| Build | Source SHA256 | Signature | Patch offset |
| --- | --- | --- | --- |
| Windows 11 26100.8521 HOGP | `9709118CEEC764E1B773AA3ABBBD5C060D92A78B953374DE2BB54DE32CDE3D38` | `HidOverGatt-26100` | `0x1CE86` |
| Windows 11 26100.8972 HOGP | `D628C3A9C6B34E51D79F91C204A787AD6A598F863BF24395E612FBFD3BBE0B87` | `HidOverGatt-26100-v2` | `0x1A9D8` |
| Windows 11 26100.9278 HOGP | `372C3628E3366C18152199EB8FB554D27BB4F02D1356B1F514F711328DF4A8D6` | `HidOverGatt-26100-v2` | `0x1A9D8` |
| Windows 11 26100.9549 HOGP | `09648A6511EEA778B3B72A149DDBC585422BED55AB35AC19769C6F065BBD61AD` | `HidOverGatt-26100-v2` | `0x1A9D8` |
| Windows 11 26100.9818 HOGP | `63633289822AA0157ADB32E0EC062BF0F3CB31DB25BDFC92EB8E39CEA0A5475A` | `HidOverGatt-26100-v2` | `0x1FE48` |
| Windows 11 Release Preview 28000.2179 HOGP | `CF80FE81F0BD89E8BDAED04D000339231461B7CA07FB80F62C4E9B8F3D113929` | `HidOverGatt-28000` | `0x1D91E` |
| Windows 11 26H1 28000.3614 HOGP | `404A1B1181C64C02B9B5CA69BBEB09A48D247378C5A249B6C72985273FCA0F9E` | `HidOverGatt-28000-v2` | `0x2022B` |
| Insider 28000.3382 HOGP | `74BA8266056D3F04C52185FBB71D27376873767B266D3C7B5DE3EFE06A14E54F` | `HidOverGatt-28000-v2` | `0x2022B` |
| Insider Future Platforms 29716.1001 HOGP | `4AB70625E5F26F8FB80B2DEAC74B9C291195BC139160E6B3EB39DAFB4253178B` | `HidOverGatt-28000-v2` | `0x228E7` |

The builder fails closed unless exactly one complete validator signature
matches. An unlisted source hash produces a warning, but the build is still
allowed when its full signature matches exactly once. Live test results for
specific builds are in [docs/verified-builds.md](docs/verified-builds.md).

## Capture Bluetooth Disconnect Diagnostics

If the controller cannot reconnect while Windows still reports it as
connected, start a trace before a play session:

```powershell
.\scripts\Start-StadiaBluetoothTrace.ps1
```

When the stale-connected state happens, stop the trace before resetting the
Bluetooth adapter or removing the device:

```powershell
.\scripts\Stop-StadiaBluetoothTrace.ps1
```

The scripts write an ETL trace and device snapshots under
`artifacts\diagnostics\stadia-bt-*`. The trace includes Bluetooth HCI/L2CAP,
BTHUSB, Bluetooth policy, HIDCLASS, UMDF and kernel PnP providers. The event
snapshot also includes Easy Anti-Cheat and Filter Manager markers. Traces
can contain device addresses and other machine details, so review them
before sharing.

## Roll Back

In Device Manager, select the controller's
`Stadia Controller Patched HID over GATT` device and choose Microsoft's
`Bluetooth Low Energy GATT compliant HID device` driver. Then remove the
clone package:

```powershell
pnputil /enum-drivers
pnputil /delete-driver oemNN.inf /uninstall
```

Replace `oemNN.inf` with the published name whose original name is
`stadiahogppatchedclone.inf`. To leave test mode, run
`bcdedit /set testsigning off` and reboot.

## Repository Layout

```text
drivers/StadiaHogpPatchedClone/   INF template and package notes
drivers/StadiaHogpUmdf/           Standalone UMDF source, INF and package builder
scripts/                          certificate, build, install and trace scripts
docs/                             per-build disassembly analysis and test records
```

## Disclaimer

This project is not affiliated with Google or Microsoft. Stadia is a
trademark of Google LLC. Windows is a trademark of Microsoft Corporation.
