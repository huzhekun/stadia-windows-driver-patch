[CmdletBinding()]
param(
    [string]$CertificateSubject
)

$ErrorActionPreference = 'Stop'
$programFilesX86 = ${env:ProgramFiles(x86)}
$vswhere = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
$msbuild = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
    -find 'MSBuild\Current\Bin\amd64\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) { throw 'Install Visual Studio with the C++ x64 tools and the WDK integration.' }

$kit = Join-Path $programFilesX86 'Windows Kits\10'
$wdk = Get-ChildItem (Join-Path $kit 'bin') -Directory |
    Where-Object { Test-Path (Join-Path $_.FullName 'x86\Inf2Cat.exe') } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (-not $wdk) { throw 'Install a Windows SDK and matching WDK with Inf2Cat.' }

$name = 'StadiaHogpUmdf'
$output = Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path "artifacts\$name"
& $msbuild (Join-Path $PSScriptRoot "$name.vcxproj") /nologo /m /v:minimal `
    /p:Configuration=Release /p:Platform=x64 "/p:WindowsTargetPlatformVersion=$($wdk.Name)"
if ($LASTEXITCODE) { throw "MSBuild failed with exit code $LASTEXITCODE." }

$inf = Join-Path $PSScriptRoot "$name.inf"
$package = Join-Path $output 'package'
New-Item -ItemType Directory -Force $package | Out-Null
Copy-Item -LiteralPath $inf, (Join-Path $output "bin\$name.dll") -Destination $package -Force
$catalog = Join-Path $package "$name.cat"
if (Test-Path -LiteralPath $catalog) { Remove-Item -LiteralPath $catalog }

$inf2cat = Join-Path $wdk.FullName 'x86\Inf2Cat.exe'
& $inf2cat "/driver:$package" /os:10_GE_X64 /uselocaltime
if ($LASTEXITCODE -or -not (Test-Path -LiteralPath $catalog)) { throw 'Inf2Cat failed to generate the catalog.' }

if ($CertificateSubject) {
    $certificate = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert |
        Where-Object { $_.Subject -eq $CertificateSubject -and $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date) } |
        Sort-Object NotAfter -Descending | Select-Object -First 1
    if (-not $certificate) { throw "No valid code-signing certificate '$CertificateSubject' in CurrentUser\My." }
    $signtool = Join-Path $wdk.FullName 'x64\signtool.exe'
    & $signtool sign /fd SHA256 /sha1 $certificate.Thumbprint $catalog
    if ($LASTEXITCODE) { throw "Catalog signing failed with exit code $LASTEXITCODE." }
}

Get-Item -LiteralPath (Join-Path $package "$name.dll"), (Join-Path $package "$name.inf"), $catalog
