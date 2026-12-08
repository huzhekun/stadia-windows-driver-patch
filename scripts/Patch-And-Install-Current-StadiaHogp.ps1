[CmdletBinding()]
param(
    [string]$SourceDll = "$env:SystemRoot\System32\drivers\UMDF\Microsoft.Bluetooth.Profiles.HidOverGatt.dll",
    [string]$PackageDirectory = "$PSScriptRoot\..\artifacts\StadiaHogpPatchedClonePackage",
    [string]$CertificateSubject = "CN=StadiaHogpTest",
    [switch]$StageOnly
)

$ErrorActionPreference = "Stop"

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = [Security.Principal.WindowsPrincipal]::new($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw "Run this script from an elevated PowerShell prompt."
}

$builder = Join-Path $PSScriptRoot "Build-StadiaHogpPatchedClone.ps1"
$installer = Join-Path $PSScriptRoot "Install-StadiaHogpPatchedClone.ps1"

Write-Host "Building a patched clone from the current Windows HID-over-GATT DLL..."
& $builder `
    -SourceDll $SourceDll `
    -OutputDirectory $PackageDirectory `
    -CertificateSubject $CertificateSubject

Write-Host ""
Write-Host "Installing the patched clone package..."
& $installer -PackageDirectory $PackageDirectory -StageOnly:$StageOnly

Write-Host ""
Write-Host "Current-DLL patch and install completed successfully."
