param(
    [string] $DiagnosticsRoot = ".\artifacts\diagnostics",
    [string] $SessionName = "StadiaBluetoothTrace",
    [int] $RecentMinutes = 60
)

$ErrorActionPreference = "Stop"

function Assert-Administrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw "Run this script from an elevated PowerShell prompt. Bluetooth ETW tracing requires Administrator."
    }
}

function Get-LatestTraceDirectory {
    param([string] $Root)

    if (-not (Test-Path -LiteralPath $Root)) {
        return $null
    }

    Get-ChildItem -LiteralPath (Resolve-Path -LiteralPath $Root) -Directory -Filter "stadia-bt-*" |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1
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

    Set-Content -LiteralPath $Path -Value $lines -Encoding UTF8
}

Assert-Administrator

$latest = Get-LatestTraceDirectory -Root $DiagnosticsRoot
if (-not $latest) {
    $latest = New-Item -ItemType Directory -Force -Path (Join-Path $DiagnosticsRoot ("stadia-bt-" + (Get-Date -Format "yyyyMMdd-HHmmss")))
}

$stopSnapshot = Join-Path $latest.FullName "stop-snapshot.txt"
$systemEvents = Join-Path $latest.FullName "recent-system-events.txt"
$traceStatus = Join-Path $latest.FullName "stop-status.txt"

Write-Snapshot -Path $stopSnapshot

& logman stop $SessionName -ets | Tee-Object -FilePath $traceStatus
if ($LASTEXITCODE -ne 0) {
    Write-Warning "logman did not stop '$SessionName'. It may not have been running."
}

$startTime = (Get-Date).AddMinutes(-[Math]::Abs($RecentMinutes))
Get-WinEvent -FilterHashtable @{ LogName = 'System'; StartTime = $startTime } |
    Where-Object {
        $_.ProviderName -match 'BTH|Bluetooth|HidBth|BthLE|WUDF|Kernel-PnP|UserPnp|Netwtw|Kernel-Power|FilterManager|Service Control Manager' -or
        $_.Message -match 'Bluetooth|HID|Stadia|HCI|EasyAntiCheat|Anti-Cheat|EAC'
    } |
    Select-Object TimeCreated, ProviderName, Id, LevelDisplayName, Message |
    Format-List |
    Out-File -LiteralPath $systemEvents -Encoding UTF8

$etl = Get-ChildItem -LiteralPath $latest.FullName -Filter "$SessionName.etl" -ErrorAction SilentlyContinue | Select-Object -First 1
if ($etl) {
    Write-Host "Stopped $SessionName"
    Write-Host "Trace ETL: $($etl.FullName)"
} else {
    Write-Host "Stopped or checked $SessionName"
}
Write-Host "Diagnostics directory: $($latest.FullName)"
