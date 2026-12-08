# HID-over-GATT Check, 2026-12-08

The Stadia output characteristic offers `Read + Write`, without
`WriteWithoutResponse`. This check asks whether any Microsoft HOGP DLL
published after the 2026-09-30 analyses accepts that characteristic.

**Result: no.** Every newer build still requires `WriteWithoutResponse` for
output reports, so Bluetooth rumble still needs the patched clone.

## Builds Checked

The latest DLLs were found through the Winbindex release and Insider indexes
(fetched 2026-12-08). Each binary came from Microsoft's public symbol server,
its SHA256 matched the index, and CDB loaded its matching public PDB.

| DLL version | Ships in | SHA256 (prefix) | PDB GUID / age | Validator RVA |
| --- | --- | --- | --- | --- |
| `10.0.26100.9549` | 24H2/26H2 `26300.9550` to `26300.9725` | `09648A65` | `D8DEDB1D-C183-4E88-1FF9-E2D62C70FEAB` / 1 | `0x1A484` |
| `10.0.26100.9818` | 24H2/25H2/26H2 `26300.9818` to `26300.10248` (KB5135566, 2026-12-08) | `63633289` | `1FC9AE6C-5FAF-4119-4AC2-CD13AAC3265A` / 1 | `0x1F8F4` |
| `10.0.28000.3614` | 26H1 `28000.3620` and `28000.3779` (KB5135564, 2026-12-08) | `404A1B11` | `119D0D0E-51C0-ABED-30E8-E4CE6D753C35` / 1 | `0x1FCC4` |
| `10.0.28000.3382` | Insider `28020.3711` | `74BA8266` | `B0F798A4-59B2-8D2A-1212-97AB658853B4` / 1 | `0x1FCC4` |
| `10.0.29716.1001` | Insider Future Platforms `29716.1013` (newest indexed) | `4AB70625` | `47A50B92-1129-8110-22A5-0969A5417D78` / 1 | `0x22380` |

In each build, the validator is
`Microsoft::Bluetooth::Profiles::HidOverGatt::HogpGattAdapter::ValidateAndAddReportCharacteristicToMap`.

## 26100 Layout (`26100.9549`, `26100.9818`)

These builds are instruction-for-instruction the same as `26100.9278`;
only the code moved. In 9818, the output-report case (report type 2) runs:

```text
RVA       Instruction        Property
0x1FE3A   bt ecx, 1          Read (0x02)
0x1FE3E   jae fail
0x1FE40   bt ecx, 3          Write (0x08)
0x1FE44   jae fail
0x1FE46   test ecx, 4        WriteWithoutResponse (0x04)
0x1FE4C   jmp 0x1FE62
0x1FE62   je fail
0x1FE64   mov r15b, sil      Mark validated
```

The existing `HidOverGatt-26100-v2` signature matches exactly once. The patch
byte is at file offset `0x1FE48` in 9818 and `0x1A9D8` in 9549.

## 28000/29000 Layout (`28000.3382`, `28000.3614`, `29716.1001`)

These builds use the register-test layout first seen in Insider `29671`.
In `29716.1001`, the report type is decoded at `0x22814`. Type 2 (output)
branches to `0x228D0`:

```text
RVA       Instruction        Property
0x228D0   test r14b, 2       Read (0x02)
0x228D4   je fail
0x228DA   test r14b, 8       Write (0x08)
0x228DE   je fail
0x228E4   test r14b, 4       WriteWithoutResponse (0x04)
0x228E8   jmp 0x22840
0x22840   jne 0x22902        Success only if the bit is set
0x22902   mov [rsp+71h], sil Mark validated
```

Type 3 (feature) still needs only `Read + Write`. Type 1 (input) now tests
`Read` plus a flag held in `r13d`, rather than testing `Notify (0x10)`
inline. That change does not affect output reports.

A new `HidOverGatt-28000-v2` signature covers this layout. Its 57 bytes are
identical in all three builds, and in `29671.1000`. The patch byte is the
immediate of `test r14b, 4`:

| Build | Patch file offset |
| --- | --- |
| `28000.3382` | `0x2022B` |
| `28000.3614` | `0x2022B` |
| `29671.1000` | `0x1A407` (matches the RVA in the 29671 analysis) |
| `29716.1001` | `0x228E7` |

The older 26H1 `28000.2605` layout (`test al, 0x04`) has no signature and
remains unsupported. The builder still refuses that DLL.

## Builder Verification

`Build-StadiaHogpPatchedClone.ps1 -SkipCatalogSigning` was run against every
DLL above. Excluding the stripped Authenticode directory entry, each clone
differed from its source by exactly one byte, `0x04` to `0x08`, at the
offset listed. Inf2Cat reported no errors or warnings.

Test-signed packages were built for the two current published servicing
DLLs, `10.0.26100.9818` and `10.0.28000.3614`. All findings above are from
static disassembly. The 9818 clone was later installed and tested live; see
[verified-builds.md](verified-builds.md).
