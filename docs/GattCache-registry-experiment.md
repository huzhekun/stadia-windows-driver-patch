# GATT Cache Registry Experiment, 2026-12-08

This experiment asked whether Windows' persisted Bluetooth LE GATT cache
can be edited so that the **unmodified** inbox HOGP driver
(`hidbthle.inf`) accepts the Stadia output report. If it worked, no patched
DLL, test signing or test mode would be needed.

The idea came from
[Nefarius.Utilities.Bluetooth](https://github.com/nefarius/Nefarius.Utilities.Bluetooth),
which edits a device's cached **classic Bluetooth** SDP record in the
registry.

**Result: rumble works with the inbox driver, but the edit does not survive
a reconnect.** Windows reads the GATT database from the controller again
when it reconnects, and that overwrites the edit. The patched clone is
still the only persistent fix.

## Background: The Nefarius SDP Patcher

`Nefarius.Utilities.Bluetooth` is an MIT-licensed .NET library and NuGet
package for "unconventional Bluetooth tasks on Windows". It has:

- `HostRadio`: enable, disable or restart the radio. `RestartRadio()`
  sends the radio-state IOCTL `0x461` to turn the radio off and on.
  `RestartRadioDevice()` cycles the radio's USB port.
- `BthPort` and `BthPortDevice`: read and write a device's cached SDP
  record in
  `HKLM\SYSTEM\CurrentControlSet\Services\BTHPORT\Parameters\Devices\<addr>\CachedServices`
  (value `00010000` or `00010001`). The original record is kept in a
  `Nefarius-<value>-Backup` value.
- `SdpPatcher.AlterHidDeviceToVendorDefined`: rewrites the HID report
  descriptor inside the SDP record, turning each Usage Page into a vendor
  page so that the inbox HID stack no longer treats the device as a gamepad.
- `Patcher/`: a demo console app that applies or reverts the patch, then
  restarts the radio so that `bthport.sys` reloads the record.

Everything in it is classic Bluetooth (BR/EDR, SDP, HIDP). It has no
Bluetooth LE, GATT or HOGP code, and it does not touch
`Microsoft.Bluetooth.Profiles.HidOverGatt.dll`. The Stadia controller is
Bluetooth LE only, so the library cannot be used directly. The question
was whether an LE equivalent of the same idea exists.

## Where Windows Caches The LE GATT Database

The LE GATT client cache is not in `BTHPORT`. It belongs to the Bluetooth
Support Service (`bthserv`, `Microsoft.Bluetooth.Service.dll`). Strings in
that DLL include `gattcacheregistry.cpp`, `gattclientcache.cpp` and
`Software\Microsoft\Windows\CurrentVersion\Bluetooth\Gatt`. The cache is
stored at:

```text
HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Bluetooth\Gatt\<radio>\<device>\Cache
    PrimaryServices\<decl handle>     ServiceUuid, AttributeHandleStart/End, ...
    Characteristics\<decl handle>     CharacteristicUuid, CharacteristicProperties,
                                      ValueAttributeHandle, AttributeHandleStart/End
    Descriptors\<handle>              DescriptorUuid, DescriptorValue
    CharacteristicValues              cached values, by value handle
```

`<radio>` and `<device>` are 12-digit Bluetooth addresses, and subkey names
are decimal attribute handles. The access list on the `Gatt` key allows
only `SYSTEM`, `TrustedInstaller` and `NT SERVICE\bthserv`. Administrators
cannot read or write it, so the experiment used a one-shot scheduled task
running as `SYSTEM`.

The Stadia output report characteristic in the cache:

```text
Characteristics\67    (declaration handle 0x43, value handle 0x44)
  CharacteristicUuid       = {00002a4d-...}   HID Report
  CharacteristicProperties = 0x0a             Read | Write
Descriptors\70
  DescriptorUuid           = {00002908-...}   Report Reference
  DescriptorValue          = 05 02            report ID 5, output
```

## Why Faking The Property Is Enough

Symbol-backed disassembly of the HOGP DLL (`10.0.26100.9818`) shows:

- `HogpGattAdapter::ValidateAndAddReportCharacteristicToMap` reads the
  properties exactly as the GATT client reports them. Setting the bit for
  `WriteWithoutResponse (0x04)` passes the output-report check.
- The GATT write option does **not** come from the characteristic's
  properties. It is fixed by the HID request type in
  `HogpIo::HidOverGattIoDeviceControl` and `HogpIo::HidSetReport`:
  - `HidD_SetOutputReport` passes write option `0`. This path gives
    physical rumble on the Stadia controller, so it is most likely a write
    with response.
  - `WriteFile` (`IOCTL_HID_WRITE_REPORT`) passes write option `1`, most
    likely a write without response.
  - Set-feature requests pass write option `0`.

  The mapping of options `0` and `1` to ATT request types is inferred from
  disassembly; it was not observed on the wire.
- `HogpGattAdapter::DiscoverCharacteristicInfos` asks for characteristics
  in a fixed mode (`1`), and `bthserv` answers that request from its cache.

## Test Results

All tests ran on Windows 11 with the 26100.9818 HOGP DLL. The controller
was force-bound to the inbox `hidbthle.inf`. Rumble was tested with report
`05 FF FF FF FF` followed by `05 00 00 00 00`.

| Step | `HidD_SetOutputReport` | `WriteFile` |
| --- | --- | --- |
| Patched clone (control) | OK | OK |
| Inbox driver, original cache (`0x0a`) | Win32 `87` | Win32 `87` |
| Inbox driver: stop `bthserv`, set `0x0e`, start `bthserv`, restart HOGP devnode | **OK, physical rumble confirmed** | OK |
| Controller power-cycled and reconnected | Win32 `87` | Win32 `87` |
| Set `0x0e` with `bthserv` running, restart HOGP devnode only | Win32 `87` | Win32 `87` |

After the reconnect, the registry value was back to `0x0a`. The rest of the
device's cache was unchanged apart from a few cached characteristic values
(device name, appearance and battery level). The service, characteristic
and handle layout was identical. This shows that:

1. **The approach works** while the edited cache is the one `bthserv`
   serves. The stock Microsoft driver drives the motors, with no custom
   driver and no test mode.
2. **`bthserv` reads the registry only when it starts.** It serves the HOGP
   driver from memory, so an edit made while it runs has no effect until
   the service restarts.
3. **A reconnect makes `bthserv` read the characteristics from the
   controller again**, then flush them to the registry, which overwrites
   the edit. The cause has not been identified. Two candidates are a
   Service Changed indication from the controller and Windows' own
   revalidation policy. The controller exposes Service Changed (`0x2A05`)
   with indications enabled, and it has no Database Hash characteristic.
   `GattClientCacheImpl` has `NotifyStoredAttributeRangeChanged`,
   `CheckIfOldAttributesMustBeRemoved` and `IsAttributeDiscoveryNeeded`,
   which would be the places to look.

## Status And Possible Next Steps

This is **not** a usable replacement for the patched clone yet. Options:

- Find out whether the refresh happens on every connect or only on the
  first connect after `bthserv` starts. One way is to power-cycle again
  without restarting `bthserv` and reread the key. Another is to trace
  `GattClientCacheImpl` in the `bthserv` host process.
- Re-apply the edit after every connect: stop `bthserv`, set `0x0e`, start
  `bthserv`, restart the HOGP devnode. This needs no custom driver, but it
  is racy and briefly disconnects every other LE device on each connect.

To undo the experiment, set `CharacteristicProperties` back to `0x0a` as
`SYSTEM`, or unpair and pair the controller again so Windows rebuilds the
cache. Then bind the controller to whichever driver you want.
