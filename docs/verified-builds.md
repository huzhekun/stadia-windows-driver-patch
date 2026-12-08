# Verified Builds

This is a record of patched clones built from specific Microsoft
`Microsoft.Bluetooth.Profiles.HidOverGatt.dll` versions, and of how far each
was tested. The patched binaries are not distributed. Build your own from
your system's DLL with `scripts/Patch-And-Install-Current-StadiaHogp.ps1`.
If your source DLL has the same SHA256 as below, your clone will have the
same SHA256 too.

Each clone differs from its source DLL by exactly one byte, the immediate of
the output-report `WriteWithoutResponse (0x04)` property test, which becomes
`Write (0x08)`. Building also strips the now-invalid Authenticode signature
from the copy.

| DLL version | Source SHA256 | Clone SHA256 | Signature | Patch offset | Tested |
| --- | --- | --- | --- | --- | --- |
| `10.0.26100.8521` | `9709118CEEC764E1B773AA3ABBBD5C060D92A78B953374DE2BB54DE32CDE3D38` | `08C5CF75B5B12D50444299E0A551E711088F75472FA1F9C3DE4A1AC2431CEC50` | `HidOverGatt-26100` | `0x1CE86` | Bluetooth input and physical rumble confirmed |
| `10.0.26100.8972` | `D628C3A9C6B34E51D79F91C204A787AD6A598F863BF24395E612FBFD3BBE0B87` | `CFD89D3F326760327DEE7624D281D5A0F5F4C917FC601BBDF9B4CC74907AE9CA` | `HidOverGatt-26100-v2` | `0x1A9D8` | Installed and used |
| `10.0.26100.9278` | `372C3628E3366C18152199EB8FB554D27BB4F02D1356B1F514F711328DF4A8D6` | `5B791382374CFF8C8A99D35BCFB526919BEE435156E47BF030AB03BB46217C56` | `HidOverGatt-26100-v2` | `0x1A9D8` | Installed; DLL load verified |
| `10.0.26100.9818` | `63633289822AA0157ADB32E0EC062BF0F3CB31DB25BDFC92EB8E39CEA0A5475A` | `985A295CF27809223C45C1138D351A7DBB80C3C391D837E5E6F862661F6D3DCD` | `HidOverGatt-26100-v2` | `0x1FE48` | Installed; DLL load and rumble writes verified (see below) |
| `10.0.28000.2179` | `CF80FE81F0BD89E8BDAED04D000339231461B7CA07FB80F62C4E9B8F3D113929` | `BA3A58298D68DBC2BDB5A79BB818CD31A97ACBA580478613064D39F3EFE04E02` | `HidOverGatt-28000` | `0x1D91E` | Built and catalog-verified only |
| `10.0.28000.3614` | `404A1B1181C64C02B9B5CA69BBEB09A48D247378C5A249B6C72985273FCA0F9E` | `7DDA0DBC29953C6561A4D89F587E0C986779274F0B3B88D68241DB1B356B012F` | `HidOverGatt-28000-v2` | `0x2022B` | Built and catalog-verified only |

Pick the build matching your system DLL:

```powershell
(Get-Item "$env:SystemRoot\System32\drivers\UMDF\Microsoft.Bluetooth.Profiles.HidOverGatt.dll").VersionInfo.FileVersionRaw
```

`10.0.26100.9818` is the shared 24H2/25H2/26H2 servicing DLL from KB5127936
(2026-10-28) through at least KB5135566 (2026-12-08). `10.0.28000.3614` ships
in 26H1 KB5132265 and KB5135564.

## 10.0.26100.9818 Live Test (2026-12-08)

After pairing, Windows selected the staged clone package for the Stadia HOGP
service without a forced bind:

```text
Device:       Stadia Controller Patched HID over GATT, status OK, problem 0
Loaded hash:  985A295CF27809223C45C1138D351A7DBB80C3C391D837E5E6F862661F6D3DCD
HID caps:     InputReportByteLength=11, OutputReportByteLength=5
```

`HidD_SetOutputReport` accepted `05 FF FF FF FF` (full rumble) and
`05 00 00 00 00` (stop) with no error.

With the same controller force-bound back to the inbox `hidbthle.inf`, both
writes failed with Win32 `87` (`The parameter is incorrect`). The HID caps
still reported a 5-byte output report, but Windows had no GATT
characteristic mapped behind it.

The clone loaded on a boot where `bcdedit` showed neither `testsigning` nor
`nointegritychecks`, with the signing certificate trusted in LocalMachine
`Root` and `TrustedPublisher`. Loading after a normal cold boot was not
rechecked, so plan on test mode as described in the README.

## DSX Comparison (2026-12-08)

DSX (Steam, v3 beta) lists Stadia controller support. With the controller on
the inbox `hidbthle.inf` driver, DSX produced no rumble over Bluetooth, even
after restarting DSX. DSX runs on top of the patched clone but does not
replace it for Bluetooth rumble.
