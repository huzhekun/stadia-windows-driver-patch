# StadiaHogpPatchedClone

This is a Stadia-specific, binary-only UMDF driver package. It installs a
renamed, pre-patched copy of Windows' normal HID-over-GATT transport instead
of applying the patch in WUDFHost memory.

The package has one revision-independent model entry and binds only to the
Stadia Controller HOGP service ID:

```text
BTHLEDevice\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&0218d1_PID&9400
```

Windows reports the controller's revision-specific ID as an additional
hardware ID, but this base ID matches the same service instance across
controller revisions and therefore needs only one Device Manager model entry.

The build script:

1. Copies the active Windows `Microsoft.Bluetooth.Profiles.HidOverGatt.dll`.
2. Requires exactly one supported output-validation signature.
3. Changes the output report's `WriteWithoutResponse` property test to
   `Write`.
4. Removes the invalidated embedded Microsoft Authenticode certificate.
5. Builds and optionally signs a catalog covering the patched clone.

To patch the current Windows HOGP DLL into a clone package, install it, and
force-bind any paired Stadia Controller, run from an elevated PowerShell
prompt:

```powershell
.\scripts\Patch-And-Install-Current-StadiaHogp.ps1
```

The script never modifies Microsoft's installed DLL. It copies the current
DLL, verifies a known signature, patches the copy, and fails without
installing anything if the current DLL is not recognized.

To build and stage the package without rebinding a connected controller:

```powershell
.\scripts\Patch-And-Install-Current-StadiaHogp.ps1 -StageOnly
```

The individual build and install steps are also available:

```powershell
.\scripts\Build-StadiaHogpPatchedClone.ps1
.\scripts\Install-StadiaHogpPatchedClone.ps1
```

The test-signed package still requires test mode or a boot with driver
signature enforcement disabled. A normal production boot requires a
Microsoft-accepted production-signed catalog.

The patched clone stays isolated in this package's Driver Store directory.
Windows updates do not overwrite it, but a Windows HOGP update may require
rebuilding this package from the updated system DLL. The builder fails closed
when it does not recognize the source binary.

## Verified source builds

| Build | Source SHA256 | Signature | Patch offset |
| --- | --- | --- | --- |
| Windows 11 26100 HOGP | `9709118CEEC764E1B773AA3ABBBD5C060D92A78B953374DE2BB54DE32CDE3D38` | `HidOverGatt-26100` | `0x1CE86` |
| Windows 11 26100.8972 HOGP | `D628C3A9C6B34E51D79F91C204A787AD6A598F863BF24395E612FBFD3BBE0B87` | `HidOverGatt-26100-v2` | `0x1A9D8` |
| Windows 11 26100.9278 HOGP | `372C3628E3366C18152199EB8FB554D27BB4F02D1356B1F514F711328DF4A8D6` | `HidOverGatt-26100-v2` | `0x1A9D8` |
| Windows 11 26100.9549 HOGP | `09648A6511EEA778B3B72A149DDBC585422BED55AB35AC19769C6F065BBD61AD` | `HidOverGatt-26100-v2` | `0x1A9D8` |
| Windows 11 26100.9818 HOGP | `63633289822AA0157ADB32E0EC062BF0F3CB31DB25BDFC92EB8E39CEA0A5475A` | `HidOverGatt-26100-v2` | `0x1FE48` |
| Windows 11 Release Preview 28000.2179 HOGP | `CF80FE81F0BD89E8BDAED04D000339231461B7CA07FB80F62C4E9B8F3D113929` | `HidOverGatt-28000` | `0x1D91E` |
| Windows 11 26H1 28000.3614 HOGP | `404A1B1181C64C02B9B5CA69BBEB09A48D247378C5A249B6C72985273FCA0F9E` | `HidOverGatt-28000-v2` | `0x2022B` |
| Insider 28000.3382 HOGP | `74BA8266056D3F04C52185FBB71D27376873767B266D3C7B5DE3EFE06A14E54F` | `HidOverGatt-28000-v2` | `0x2022B` |
| Insider Future Platforms 29716.1001 HOGP | `4AB70625E5F26F8FB80B2DEAC74B9C291195BC139160E6B3EB39DAFB4253178B` | `HidOverGatt-28000-v2` | `0x228E7` |
