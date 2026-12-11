[CmdletBinding()]
param([switch]$TrustCertificate)
$ErrorActionPreference = 'Stop'
$packages = @(Get-ChildItem -LiteralPath $PSScriptRoot -Filter 'SciTermi-*-win64.msix' -File)
if ($packages.Count -ne 1) { throw 'Place one SciTermi MSIX and its matching CER beside this script.' }
$package = $packages[0]
$cer = [IO.Path]::ChangeExtension($package.FullName, '.cer')
$signer = [Security.Cryptography.X509Certificates.X509Certificate2]::new($cer)
if ($signer.Subject -ne 'CN=SciTermi Alpha') { throw "Unexpected publisher in $cer" }
$principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
if ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\TrustedPeople | Out-Null
    if ($TrustCertificate) { return }
} else {
    if ($TrustCertificate) { throw 'Administrator access is required to trust the signing certificate.' }
    $child = Start-Process powershell.exe -Verb RunAs -Wait -PassThru -ArgumentList (
        '-NoProfile -File "{0}" -TrustCertificate' -f $PSCommandPath
    )
    if ($child.ExitCode) { throw "Certificate import failed ($($child.ExitCode))" }
}
Add-AppxPackage -Path $package.FullName
Write-Host 'Select SciTermi in Windows Settings > System > For developers > Terminal,'
Write-Host 'or in Windows Terminal Settings > Startup > Default terminal application.'
