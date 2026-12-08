[CmdletBinding()]
param(
    [string]$PackageDirectory = "$PSScriptRoot\..\artifacts\StadiaHogpPatchedClonePackage",
    [switch]$StageOnly
)

$ErrorActionPreference = "Stop"

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = [Security.Principal.WindowsPrincipal]::new($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw "Run this script from an elevated PowerShell prompt."
}

$package = [System.IO.Path]::GetFullPath($PackageDirectory)
$inf = Join-Path $package "StadiaHogpPatchedClone.inf"
if (-not (Test-Path $inf)) {
    throw "Package INF not found: $inf"
}

& pnputil.exe /add-driver $inf /install
if ($LASTEXITCODE -ne 0) {
    throw "PnPUtil failed with exit code $LASTEXITCODE."
}

if ($StageOnly) {
    Write-Host "Staged the Stadia-specific patched HOGP clone package."
    return
}

$devices = Get-PnpDevice |
    Where-Object { $_.InstanceId -like "BTHLEDevice\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&0218d1_PID&9400*" }

if (-not $devices) {
    Write-Warning "Package was staged, but no paired Stadia HOGP service instance is currently present."
    return
}

$kitTools = "${env:ProgramFiles(x86)}\Windows Kits\10\Tools"
$devcon = Get-ChildItem $kitTools -Filter devcon.exe -File -Recurse -ErrorAction SilentlyContinue |
    Where-Object { $_.DirectoryName -match "\\x64$" } |
    Sort-Object FullName -Descending |
    Select-Object -First 1
if (-not $devcon) {
    throw "Could not find the x64 WDK devcon.exe under '$kitTools'."
}

$hardwareId = "BTHLEDevice\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&0218d1_PID&9400"
Write-Host ("Force binding patched clone to {0}" -f $hardwareId)
& $devcon.FullName update $inf $hardwareId
if ($LASTEXITCODE -ne 0) {
    throw "DevCon failed to bind '$hardwareId' with exit code $LASTEXITCODE."
}

foreach ($device in (Get-PnpDevice | Where-Object { $_.InstanceId -like "BTHLEDevice\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&0218d1_PID&9400*" })) {
    $properties = @{}
    foreach ($property in (Get-PnpDeviceProperty -InstanceId $device.InstanceId -ErrorAction SilentlyContinue)) {
        $properties[$property.KeyName] = $property.Data
    }

    [pscustomobject]@{
        InstanceId = $device.InstanceId
        Status = (Get-PnpDevice -InstanceId $device.InstanceId).Status
        DriverInf = $properties["DEVPKEY_Device_DriverInfPath"]
        DriverDescription = $properties["DEVPKEY_Device_DriverDesc"]
        Service = $properties["DEVPKEY_Device_Service"]
    } | Format-List

    if ($properties["DEVPKEY_Device_DriverInfPath"] -notlike "oem*.inf" -or
        $properties["DEVPKEY_Device_DriverDesc"] -ne "Stadia Controller Patched HID over GATT") {
        throw "The Stadia HOGP device did not bind to the patched clone package."
    }
}

Write-Host "Installed the Stadia-specific patched HOGP clone package."
