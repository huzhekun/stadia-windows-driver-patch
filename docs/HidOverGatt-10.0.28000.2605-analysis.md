# HID-over-GATT 10.0.28000.2605 Analysis

The x64 DLL was retrieved from Microsoft's public Symbol Server using the
Winbindex-provided binary URL.

```text
Version:       10.0.28000.2605
SHA256:        9EAEEB448C31C4E284C0909C8456A757305A55361369F1B4081A1F94E62E6D8F
PDB GUID/age:  B3BF569A-3853-0D81-9BEB-14D9EE08F25D / 1
PDB matched:   Yes, Microsoft public symbols
```

The matching PDB identifies the discovery function as:

```text
Microsoft::Bluetooth::Profiles::HidOverGatt::HogpGattAdapter::
ValidateAndAddReportCharacteristicToMap
```

Its RVA is `0x1AD54`. The property validation at RVAs `0x1B28C` through
`0x1B2B6` still implements:

```text
Input report:   Read (0x02) + Notify (0x10)
Output report:  Read (0x02) + Write (0x08) + WriteWithoutResponse (0x04)
Feature report: Read (0x02) + Write (0x08)
```

Therefore an output characteristic such as the Stadia Controller's, which
offers `Read + Write` but not `WriteWithoutResponse`, is still rejected before
it can be added to the HOGP report map. The newer DLL has not fixed the Stadia
discovery problem.

The function name and validation semantics are unchanged from the previously
analyzed builds, but the machine-code signature is not byte-identical. The old
`HidOverGatt-28000` signature does not occur in this DLL. If this build is
supported later, its symbol-confirmed patch candidate is the immediate byte
`0x04` at file offset `0x1B2A5` in the instruction `test al, 0x04`.
