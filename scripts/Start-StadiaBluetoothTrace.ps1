param(
    [string] $OutputDirectory = ".\artifacts\diagnostics",
    [string] $SessionName = "StadiaBluetoothTrace",
    [int] $MaxSizeMB = 512
)

$ErrorActionPreference = "Stop"

function Assert-Administrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw "Run this script from an elevated PowerShell prompt. Bluetooth ETW tracing requires Administrator."
    }
}

function Write-Snapshot {
    param([string] $Path)

    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add("Timestamp: $(Get-Date -Format o)")
    $lines.Add("")
    $lines.Add("=== Stadia / Bluetooth devices ===")
    $devices = Get-PnpDevice | Where-Object {
        $_.InstanceId -match '00001812.*18D1.*9400|VID_18D1&PID_9400' -or
        $_.FriendlyName -match 'Stadia'
    } | Sort-Object Present, Class, FriendlyName
    $lines.Add(($devices | Format-Table -AutoSize Present, Class, FriendlyName, Status, Problem, InstanceId | Out-String))

    $lines.Add("")
    $lines.Add("=== Key Stadia properties ===")
    foreach ($device in $devices) {
        $lines.Add("")
        $lines.Add("### $($device.FriendlyName) [$($device.Class)]")
        $lines.Add($device.InstanceId)
        $props = Get-PnpDeviceProperty -InstanceId $device.InstanceId -ErrorAction SilentlyContinue |
            Where-Object {
                $_.KeyName -in @(
                    'DEVPKEY_Bluetooth_DeviceAddress',
                    'DEVPKEY_Bluetooth_LastConnectedTime',
                    'DEVPKEY_DeviceContainer_AlwaysShowDeviceAsConnected',
                    'DEVPKEY_Device_Children',
                    'DEVPKEY_Device_IsPresent',
                    'DEVPKEY_Device_Parent',
                    'DEVPKEY_Device_ProblemCode',
                    'DEVPKEY_Device_Service'
                )
            } |
            Sort-Object KeyName
        $lines.Add(($props | Format-Table -AutoSize KeyName, Data | Out-String))
    }

    $lines.Add("")
    $lines.Add("=== Bluetooth adapter ===")
    $adapter = Get-PnpDevice -PresentOnly |
        Where-Object { $_.FriendlyName -match 'Intel\(R\) Wireless Bluetooth|Bluetooth' -and $_.InstanceId -match '^USB\\VID_8087&PID_0032' } |
        Select-Object -First 1
    if ($adapter) {
        $lines.Add(($adapter | Format-List * | Out-String))
        $adapterRegPath = "HKLM:\SYSTEM\CurrentControlSet\Enum\$($adapter.InstanceId)\Device Parameters"
        if (Test-Path -LiteralPath $adapterRegPath) {
            $lines.Add((Get-ItemProperty -LiteralPath $adapterRegPath | Format-List * | Out-String))
        }
    }

    Set-Content -LiteralPath $Path -Value $lines -Encoding UTF8
}

Assert-Administrator

$rootItem = New-Item -ItemType Directory -Force -Path $OutputDirectory
$root = $rootItem.FullName
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$runDirectory = Join-Path $root "stadia-bt-$stamp"
New-Item -ItemType Directory -Force -Path $runDirectory | Out-Null

$etlPath = Join-Path $runDirectory "$SessionName.etl"
$metaPath = Join-Path $runDirectory "start-snapshot.txt"
$statePath = Join-Path $runDirectory "trace-session.txt"
$providerPath = Join-Path $runDirectory "providers.txt"

Write-Snapshot -Path $metaPath

$existing = (& logman query $SessionName -ets 2>$null | Out-String)
if ($LASTEXITCODE -eq 0 -and $existing -match $SessionName) {
    throw "Trace session '$SessionName' is already running. Stop it first with scripts\Stop-StadiaBluetoothTrace.ps1."
}

@(
    "Microsoft-Windows-BTH-BTHPORT 0xE000000000000000 0x04"
    "Microsoft-Windows-BTH-BTHUSB 0xC000000000000000 0x04"
    "Microsoft-Windows-Bluetooth-Bthmini 0x8000000000000001 0x02"
    "Microsoft-Windows-Bluetooth-Policy 0x8000000000000000 0x04"
    "Microsoft-Windows-Bluetooth-BthLEPrepairing 0xC000000000000000 0x04"
    "Microsoft-Windows-Input-HIDCLASS 0x8000000000000001 0x04"
    "Microsoft-Windows-DriverFrameworks-UserMode 0xE000000000000001 0x05"
    "Microsoft-Windows-Kernel-PnP 0x0100000000FF8000 0x04"
) | Set-Content -LiteralPath $providerPath -Encoding ASCII

& logman start $SessionName `
    -ets `
    -o $etlPath `
    -f bincirc `
    -max $MaxSizeMB `
    -nb 16 64 `
    -bs 1024 `
    -pf $providerPath

if ($LASTEXITCODE -ne 0) {
    throw "logman failed to start '$SessionName'."
}

@(
    "SessionName=$SessionName"
    "RunDirectory=$runDirectory"
    "EtlPath=$etlPath"
    "Started=$(Get-Date -Format o)"
) | Set-Content -LiteralPath $statePath -Encoding ASCII

Write-Host "Started $SessionName"
Write-Host "Trace directory: $runDirectory"
Write-Host "Stop with: .\scripts\Stop-StadiaBluetoothTrace.ps1"
