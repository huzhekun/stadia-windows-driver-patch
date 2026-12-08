# Native HID-over-GATT 10.0.26100.9278 Analysis

Checked on 2026-09-30 on a Windows 11 test system that reported
`DisplayVersion=25H2`, build `26200.9457`. It was rechecked after the next
update, when the system reported `DisplayVersion=26H2`, build `26300.9457`.
Both builds ship the same native INF and DLL, with the version and SHA256
below. A symbol-backed disassembly confirms the same output-property checks
and report-map gate, so the discovery blocker remains present on 26H2.

The native `hidbthle.inf` advertises version `10.0.26100.9278` and uses
`%12%\UMDF\Microsoft.Bluetooth.Profiles.HidOverGatt.dll`. That installed
DLL and the native Driver Store copy are byte-identical:

```text
DLL version:   10.0.26100.9278 (confirmed from PE resources by CDB)
SHA256:        372C3628E3366C18152199EB8FB554D27BB4F02D1356B1F514F711328DF4A8D6
PDB GUID/age:  BE2FD718-B894-9B6D-E902-2A4741666D85 / 1
PDB matched:   Yes, Microsoft public symbols
Function RVA:  0x1A484
```

The matched symbols identify
`Microsoft::Bluetooth::Profiles::HidOverGatt::HogpGattAdapter::ValidateAndAddReportCharacteristicToMap`.
The output-report case (report type 2) still requires all three properties:

```text
RVA       Instruction                 Property
0x1A9CA   bt ecx, 1                   Read (0x02)
0x1A9CE   jae 0x1A9F9                 Fail if absent
0x1A9D0   bt ecx, 3                   Write (0x08)
0x1A9D4   jae 0x1A9F9                 Fail if absent
0x1A9D6   test ecx, 4                 WriteWithoutResponse (0x04)
0x1A9DC   jmp 0x1A9F2
0x1A9F2   je 0x1A9F9                  Fail if absent
0x1A9F4   mov r15b, sil               Mark validated
```

The validation flag starts false. With the Stadia output characteristic's
`Read + Write` properties, the final test fails and leaves it false.
At RVA `0x1AA9B`, the flag gates the report-map path at `0x1AB54`.
Failure instead follows cleanup and returns at `0x1AB52`, before adding
the characteristic to the map. This is rejection, not an alternate
write-with-response route.

The existing 96-byte `HidOverGatt-26100-v2` signature matches exactly once
in each native copy, at file offset `0x1A9B6`. Its patch candidate remains
the `0x04` immediate at file offset `0x1A9D8`. No patch or installation was
performed during this check.

At the time of this analysis, the test controller was still bound to the
earlier `10.0.26100.8972` clone package rather than the native driver. These
findings are from static disassembly, not a live native-driver rumble test.

## Subsequent Package Build And Installation

Later on 2026-09-30, a clone package was built from this DLL and installed.
Byte comparison confirmed exactly one change, `0x04` to `0x08` at file offset
`0x1A9D8`. Inf2Cat reported no errors or warnings, and the test-signed
catalog validated.

```text
Clone SHA256: 5B791382374CFF8C8A99D35BCFB526919BEE435156E47BF030AB03BB46217C56
Device:       Started, problem code 0
Driver:       Stadia clone package, version 10.0.26100.9278
Loaded DLL:   Stadia.HidOverGatt.dll from the package's isolated Driver Store folder
```

An elevated inspection confirmed the new DLL loaded in WUDFHost. Live rumble
was not tested during this installation.
