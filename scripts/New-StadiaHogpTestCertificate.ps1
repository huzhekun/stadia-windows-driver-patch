[CmdletBinding()]
param(
    [string]$Subject = "CN=StadiaHogpTest",
    [int]$ValidYears = 1
)

# Creates a self-signed code-signing certificate for signing the locally built
# driver catalog, and trusts it on this machine only (LocalMachine Root and
# TrustedPublisher). Never share the private key or trust someone else's
# certificate: any code signed with a trusted root key is trusted by Windows.

$ErrorActionPreference = "Stop"

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = [Security.Principal.WindowsPrincipal]::new($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw "Run this script from an elevated PowerShell prompt."
}

$existing = Get-ChildItem Cert:\CurrentUser\My |
    Where-Object { $_.Subject -eq $Subject -and $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date) } |
    Sort-Object NotAfter -Descending |
    Select-Object -First 1

if ($existing) {
    Write-Host ("Using existing certificate {0} (expires {1:yyyy-MM-dd})." -f $existing.Thumbprint, $existing.NotAfter)
    $certificate = $existing
} else {
    $certificate = New-SelfSignedCertificate `
        -Type CodeSigningCert `
        -Subject $Subject `
        -KeyUsage DigitalSignature `
        -KeyAlgorithm RSA `
        -KeyLength 3072 `
        -HashAlgorithm SHA256 `
        -CertStoreLocation Cert:\CurrentUser\My `
        -NotAfter (Get-Date).AddYears($ValidYears)
    Write-Host ("Created certificate {0}." -f $certificate.Thumbprint)
}

$publicCertificate = [System.Security.Cryptography.X509Certificates.X509Certificate2]::new($certificate.RawData)
foreach ($storeName in @("Root", "TrustedPublisher")) {
    $store = [System.Security.Cryptography.X509Certificates.X509Store]::new($storeName, "LocalMachine")
    $store.Open("ReadWrite")
    try {
        if (-not ($store.Certificates | Where-Object Thumbprint -eq $publicCertificate.Thumbprint)) {
            $store.Add($publicCertificate)
            Write-Host "Trusted the certificate in LocalMachine\$storeName."
        }
    } finally {
        $store.Close()
    }
}

Write-Host "The build scripts will sign with '$Subject'."
