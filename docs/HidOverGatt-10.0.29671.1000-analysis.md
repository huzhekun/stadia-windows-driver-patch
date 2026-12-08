# Insider HID-over-GATT 10.0.29671.1000 Analysis

Checked on 2026-09-30. Microsoft's [Flight Hub](https://learn.microsoft.com/en-us/windows-insider/flight-hub/)
lists `29671.1000` (2026-09-18) as the latest public Experimental
(Future Platforms) build at the time of this check. This is a development
branch rather than the 26H2 servicing branch.

The x64 DLL was located through the [Winbindex Insider index](https://winbindex.m417z.com/?arch=insider&file=microsoft.bluetooth.profiles.hidovergatt.dll)
and downloaded from [Microsoft's symbol server](https://msdl.microsoft.com/download/symbols/microsoft.bluetooth.profiles.hidovergatt.dll/CC54604337000/microsoft.bluetooth.profiles.hidovergatt.dll).
Its SHA256 matches the index. CDB loaded its matching public PDB without
forcing a symbol mismatch.

```text
Version:       10.0.29671.1000
SHA256:        9AA2C74F084C5D0A67BC79F68165C78D3704B80DA69C6B2E50B11752A8379578
PDB GUID/age:  397D6B21-43FA-D92F-90F9-D158D7392AF5 / 1
PDB matched:   Yes, Microsoft public symbols
Function RVA:  0x19EA0
```

The discovery function is still
`Microsoft::Bluetooth::Profiles::HidOverGatt::HogpGattAdapter::ValidateAndAddReportCharacteristicToMap`.
The instruction layout changed, but the report-property requirements remain:

| Report type | Required properties |
| --- | --- |
| Input (1) | Read (0x02) + Notify (0x10) |
| Output (2) | Read (0x02) + Write (0x08) + WriteWithoutResponse (0x04) |
| Feature (3) | Read (0x02) + Write (0x08) |

The output case is selected at RVA `0x1A34B` and runs:

```text
RVA       Instruction                 Meaning
0x1A3F0   test r14b, 2                Require Read
0x1A3F4   je 0x1A366                 Failure
0x1A3FA   test r14b, 8                Require Write
0x1A3FE   je 0x1A366                 Failure
0x1A404   test r14b, 4                Require WriteWithoutResponse
0x1A408   jmp 0x1A360
0x1A360   jne 0x1A422                Set validation flag only if bit exists
```

The success flag is set at `0x1A422` and checked at `0x1A43A`.
Only the successful path enters report-map handling at `0x1A4FD` and reaches
the symbol-named `_Emplace` call at `0x1A5EF`. The failure path returns at
`0x1A4FC` without inserting the report.

Stadia's output characteristic supports Read + Write but lacks
WriteWithoutResponse, so this build still has the same rumble discovery
blocker as the current native `10.0.26100.9278` DLL. This conclusion is from
static disassembly; the Insider DLL was not installed or tested live.

The `HidOverGatt-28000-v2` signature, added on 2026-12-08, matches this build
exactly once and patches the `test r14b, 4` immediate at file offset
`0x1A407`.
