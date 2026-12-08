[CmdletBinding()]
param(
    [string]$SourceDll = "$env:SystemRoot\System32\drivers\UMDF\Microsoft.Bluetooth.Profiles.HidOverGatt.dll",
    [string]$OutputDirectory,
    [string]$CertificateSubject = "CN=StadiaHogpTest",
    [switch]$SkipCatalogSigning
)

$ErrorActionPreference = "Stop"

$knownSourceBuilds = @{
    "9709118CEEC764E1B773AA3ABBBD5C060D92A78B953374DE2BB54DE32CDE3D38" = "Windows 11 26100 HOGP"
    "D628C3A9C6B34E51D79F91C204A787AD6A598F863BF24395E612FBFD3BBE0B87" = "Windows 11 26100.8972 HOGP"
    "372C3628E3366C18152199EB8FB554D27BB4F02D1356B1F514F711328DF4A8D6" = "Windows 11 26100.9278 HOGP (26H2 shared servicing)"
    "09648A6511EEA778B3B72A149DDBC585422BED55AB35AC19769C6F065BBD61AD" = "Windows 11 26100.9549 HOGP"
    "63633289822AA0157ADB32E0EC062BF0F3CB31DB25BDFC92EB8E39CEA0A5475A" = "Windows 11 26100.9818 HOGP (24H2/25H2/26H2 shared servicing)"
    "CF80FE81F0BD89E8BDAED04D000339231461B7CA07FB80F62C4E9B8F3D113929" = "Windows 11 Release Preview 28000.2179 HOGP"
    "404A1B1181C64C02B9B5CA69BBEB09A48D247378C5A249B6C72985273FCA0F9E" = "Windows 11 26H1 28000.3614 HOGP"
    "74BA8266056D3F04C52185FBB71D27376873767B266D3C7B5DE3EFE06A14E54F" = "Windows Insider 28000.3382 HOGP"
    "4AB70625E5F26F8FB80B2DEAC74B9C291195BC139160E6B3EB39DAFB4253178B" = "Windows Insider Future Platforms 29716.1001 HOGP"
}

function Find-BytePattern {
    param(
        [byte[]]$Bytes,
        [byte[]]$Pattern
    )

    $matches = [System.Collections.Generic.List[int]]::new()
    for ($offset = 0; $offset -le $Bytes.Length - $Pattern.Length; $offset++) {
        $matched = $true
        for ($index = 0; $index -lt $Pattern.Length; $index++) {
            if ($Bytes[$offset + $index] -ne $Pattern[$index]) {
                $matched = $false
                break
            }
        }

        if ($matched) {
            $matches.Add($offset)
        }
    }

    return $matches.ToArray()
}

function Remove-PeAuthenticodeCertificate {
    param([byte[]]$Bytes)

    $peOffset = [BitConverter]::ToInt32($Bytes, 0x3c)
    if ([BitConverter]::ToUInt32($Bytes, $peOffset) -ne 0x00004550) {
        throw "Source is not a valid PE image."
    }

    $optionalHeader = $peOffset + 24
    $magic = [BitConverter]::ToUInt16($Bytes, $optionalHeader)
    $dataDirectory = switch ($magic) {
        0x10b { $optionalHeader + 96 }
        0x20b { $optionalHeader + 112 }
        default { throw ("Unsupported PE optional-header magic 0x{0:X}." -f $magic) }
    }

    $securityDirectory = $dataDirectory + (8 * 4)
    $certificateOffset = [BitConverter]::ToUInt32($Bytes, $securityDirectory)
    $certificateSize = [BitConverter]::ToUInt32($Bytes, $securityDirectory + 4)

    [Array]::Copy([BitConverter]::GetBytes([uint32]0), 0, $Bytes, $securityDirectory, 4)
    [Array]::Copy([BitConverter]::GetBytes([uint32]0), 0, $Bytes, $securityDirectory + 4, 4)

    if ($certificateOffset -gt 0 -and $certificateSize -gt 0 -and
        ($certificateOffset + $certificateSize) -eq $Bytes.Length) {
        $unsigned = [byte[]]::new($certificateOffset)
        [Array]::Copy($Bytes, $unsigned, $certificateOffset)
        return $unsigned
    }

    return $Bytes
}

function Find-WdkTool {
    param(
        [string]$Name,
        [string[]]$PreferredArchitectures = @("x64", "x86")
    )

    $kitBin = "${env:ProgramFiles(x86)}\Windows Kits\10\bin"
    $tools = Get-ChildItem $kitBin -Filter $Name -File -Recurse
    $tool = $null
    foreach ($architecture in $PreferredArchitectures) {
        $tool = $tools |
            Where-Object { $_.DirectoryName -match ("\\{0}$" -f [regex]::Escape($architecture)) } |
            Sort-Object FullName -Descending |
            Select-Object -First 1
        if ($tool) {
            break
        }
    }

    if (-not $tool) {
        throw "Could not find $Name in $kitBin."
    }

    return $tool.FullName
}

$signatures = @(
    @{
        Name = "HidOverGatt-26100"
        Original = [byte[]]@(
            0xE1,0x01,0x73,0x41,0xF7,0xC1,0x08,0x00,0x00,0x00,0xEB,0x30,0x48,0x8B,0x4D,0xE0,
            0x48,0xC1,0xE9,0x20,0x0F,0xBA,0xE1,0x01,0x73,0x2B,0x0F,0xBA,0xE1,0x03,0x73,0x25,
            0xF7,0xC1,0x04,0x00,0x00,0x00,0xEB,0x14,0x48,0x8B,0x4D,0xE0,0x48,0xC1,0xE9,0x20,
            0x0F,0xBA,0xE1,0x01,0x73,0x0F,0xF7,0xC1,0x10,0x00,0x00,0x00,0x74,0x07,0x40,0x88,
            0x74,0x24,0x70,0xEB,0x61,0x4D,0x3B,0xD3,0x74,0x13,0x41,0xF6,0x42,0x1C,0x10,0x74,
            0x0C,0x41,0x80,0x7A,0x19,0x03,0x72,0x05,0x44,0x8A,0xDE,0xEB,0x03,0x45,0x32,0xDB
        )
        PatchOffset = 34
    },
    @{
        Name = "HidOverGatt-26100-v2"
        Original = [byte[]]@(
            0xE1,0x01,0x73,0x3F,0xF7,0xC1,0x08,0x00,0x00,0x00,0xEB,0x30,0x48,0x8B,0x4D,0xE0,
            0x48,0xC1,0xE9,0x20,0x0F,0xBA,0xE1,0x01,0x73,0x29,0x0F,0xBA,0xE1,0x03,0x73,0x23,
            0xF7,0xC1,0x04,0x00,0x00,0x00,0xEB,0x14,0x48,0x8B,0x4D,0xE0,0x48,0xC1,0xE9,0x20,
            0x0F,0xBA,0xE1,0x01,0x73,0x0D,0xF7,0xC1,0x10,0x00,0x00,0x00,0x74,0x05,0x44,0x8A,
            0xFE,0xEB,0x61,0x4D,0x3B,0xD3,0x74,0x13,0x41,0xF6,0x42,0x1C,0x10,0x74,0x0C,0x41,
            0x80,0x7A,0x19,0x03,0x72,0x05,0x44,0x8A,0xDE,0xEB,0x03,0x45,0x32,0xDB,0x49,0x3B
        )
        PatchOffset = 34
    },
    @{
        Name = "HidOverGatt-28000"
        Original = [byte[]]@(
            0x48,0x8B,0x45,0xD0,0x48,0xC1,0xE8,0x20,0xA8,0x02,0x74,0x1F,0xA8,0x08,0x74,0x1B,
            0xA8,0x04,0xEB,0x0E,0x48,0x8B,0x45,0xD0,0x48,0xC1,0xE8,0x20,0xA8,0x02,0x74,0x0B,
            0xA8,0x10,0x74,0x07,0x40,0x88,0x74,0x24,0x70,0xEB,0x63,0x4C,0x3B,0xD2,0x74,0x13,
            0x41,0xF6,0x42,0x1C,0x10,0x74,0x0C,0x41,0x80,0x7A,0x19,0x03,0x72,0x05
        )
        PatchOffset = 17
    },
    @{
        # Output-report case (type 2) of ValidateAndAddReportCharacteristicToMap:
        # test r14b,2 / je fail / test r14b,8 / je fail / test r14b,4 / jmp success-if-set,
        # followed by the input-report case. Shared by 28000.3382+, 28000.3614 and 29716.1001.
        Name = "HidOverGatt-28000-v2"
        Original = [byte[]]@(
            0x41,0xF6,0xC6,0x02,0x0F,0x84,0x6C,0xFF,0xFF,0xFF,0x41,0xF6,0xC6,0x08,0x0F,0x84,
            0x62,0xFF,0xFF,0xFF,0x41,0xF6,0xC6,0x04,0xE9,0x53,0xFF,0xFF,0xFF,0x33,0xDB,0x41,
            0xF6,0xC6,0x02,0x0F,0x84,0x4F,0xFF,0xFF,0xFF,0x45,0x85,0xED,0x0F,0x84,0x46,0xFF,
            0xFF,0xFF,0x40,0x88,0x74,0x24,0x71,0xEB,0x9D
        )
        PatchOffset = 23
    }
)

$source = (Resolve-Path $SourceDll).Path
$sourceHash = (Get-FileHash $source -Algorithm SHA256).Hash
$knownSourceBuild = $knownSourceBuilds[$sourceHash]
$sourceVersion = (Get-Item $source).VersionInfo.FileVersionRaw.ToString()
if ($sourceVersion -notmatch '^\d+\.\d+\.\d+\.\d+$') {
    throw "Could not determine a four-part file version from '$source'."
}

$driverDirectory = Join-Path $PSScriptRoot "..\drivers\StadiaHogpPatchedClone"
if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path $PSScriptRoot "..\artifacts\StadiaHogpPatchedClonePackage-$sourceVersion"
}

$output = [System.IO.Path]::GetFullPath($OutputDirectory)
$clonePath = Join-Path $output "Stadia.HidOverGatt.dll"
$infPath = Join-Path $output "StadiaHogpPatchedClone.inf"

New-Item -ItemType Directory -Path $output -Force | Out-Null
Get-ChildItem $output -File | Remove-Item -Force
$infText = Get-Content (Join-Path $driverDirectory "StadiaHogpPatchedClone.inf") -Raw
$infText = $infText -replace '(?m)^DriverVer=.+$', ("DriverVer={0},{1}" -f (Get-Date -Format "MM/dd/yyyy"), $sourceVersion)
[System.IO.File]::WriteAllText($infPath, $infText, [System.Text.UTF8Encoding]::new($false))

$bytes = [System.IO.File]::ReadAllBytes($source)
$allMatches = @()
foreach ($signature in $signatures) {
    foreach ($offset in (Find-BytePattern -Bytes $bytes -Pattern $signature.Original)) {
        $allMatches += [pscustomobject]@{
            Signature = $signature
            Offset = $offset
        }
    }
}

if ($allMatches.Count -ne 1) {
    throw "Expected exactly one supported unpatched signature in '$source'; found $($allMatches.Count)."
}

$match = $allMatches[0]
$patchOffset = $match.Offset + $match.Signature.PatchOffset
if ($bytes[$patchOffset] -ne 0x04) {
    throw ("Unexpected patch byte 0x{0:X2} at file offset 0x{1:X}." -f $bytes[$patchOffset], $patchOffset)
}

$bytes[$patchOffset] = 0x08
$bytes = Remove-PeAuthenticodeCertificate -Bytes $bytes
[System.IO.File]::WriteAllBytes($clonePath, $bytes)

$patchedMatches = 0
foreach ($signature in $signatures) {
    $patched = [byte[]]$signature.Original.Clone()
    $patched[$signature.PatchOffset] = 0x08
    $patchedMatches += (Find-BytePattern -Bytes $bytes -Pattern $patched).Count
}

if ($patchedMatches -ne 1) {
    throw "Patched clone verification failed; found $patchedMatches patched signatures."
}

$inf2cat = Find-WdkTool "Inf2Cat.exe" @("x86", "x64")
& $inf2cat "/driver:$output" /os:10_X64
if ($LASTEXITCODE -ne 0) {
    throw "Inf2Cat failed with exit code $LASTEXITCODE."
}

if (-not $SkipCatalogSigning) {
    $certificate = Get-ChildItem Cert:\CurrentUser\My |
        Where-Object { $_.Subject -eq $CertificateSubject -and $_.HasPrivateKey } |
        Sort-Object NotAfter -Descending |
        Select-Object -First 1
    if (-not $certificate) {
        throw "No current-user signing certificate with subject '$CertificateSubject' and a private key was found."
    }

    $signtool = Find-WdkTool "signtool.exe"
    & $signtool sign /v /fd SHA256 /sha1 $certificate.Thumbprint (Join-Path $output "StadiaHogpPatchedClone.cat")
    if ($LASTEXITCODE -ne 0) {
        throw "SignTool failed with exit code $LASTEXITCODE."
    }
}

$cloneHash = (Get-FileHash $clonePath -Algorithm SHA256).Hash
Write-Host ("Built {0}" -f $output)
Write-Host ("Source: {0}" -f $source)
Write-Host ("Source version: {0}" -f $sourceVersion)
Write-Host ("Source SHA256: {0}" -f $sourceHash)
if ($knownSourceBuild) {
    Write-Host ("Known source build: {0}" -f $knownSourceBuild)
} else {
    Write-Warning "The source hash is not in the known-build list; installation is allowed because its full validator signature matched exactly once."
}
Write-Host ("Signature: {0}" -f $match.Signature.Name)
Write-Host ("Patched file offset: 0x{0:X}" -f $patchOffset)
Write-Host ("Clone SHA256: {0}" -f $cloneHash)
