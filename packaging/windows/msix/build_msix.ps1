[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$InstallDir,
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+\.\d+$')][string]$Version,
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9][a-zA-Z0-9.-]*$')][string]$Label,
    [Parameter(Mandatory)][string]$OutDir
)
$ErrorActionPreference = 'Stop'
$install = (Resolve-Path -LiteralPath $InstallDir).Path
foreach ($file in 'scitermi.exe', 'SciTermiHandoffProxy.dll', 'conpty.dll', 'OpenConsole.exe', 'LICENSE',
                  'licenses\ConPTY', 'assets\themes\tron.json') {
    if (!(Test-Path -LiteralPath (Join-Path $install $file))) { throw "Missing $file in $install" }
}
$sdk = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots').KitsRoot10
$tools = Get-ChildItem (Join-Path $sdk 'bin') -Directory |
    Where-Object { $_.Name -match '^\d+\.\d+\.\d+\.\d+$' } |
    Sort-Object { [version]$_.Name } -Descending |
    ForEach-Object { Join-Path $_.FullName 'x64' } |
    Where-Object { (Test-Path "$_\makeappx.exe") -and (Test-Path "$_\signtool.exe") } |
    Select-Object -First 1
if (!$tools) { throw 'Missing x64 MakeAppx and SignTool in the Windows SDK' }

$out = (New-Item -ItemType Directory -Force -Path $OutDir).FullName
$work = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString())
$layout = Join-Path $work 'layout'
$base = "SciTermi-$Label-win64"
$package = Join-Path $work "$base.msix"
$publisher = 'CN=SciTermi Alpha'
$cert = $null
try {
    New-Item -ItemType Directory -Path "$layout\Assets" -Force | Out-Null
    Get-ChildItem -Force -LiteralPath $install | Copy-Item -Destination $layout -Recurse -Force
    Copy-Item "$PSScriptRoot\Assets\*.png" "$layout\Assets"
    $manifest = [IO.File]::ReadAllText("$PSScriptRoot\AppxManifest.xml.in")
    $manifest = $manifest.Replace('@VERSION@', $Version).Replace('@PUBLISHER@', $publisher).Replace('@LABEL@', $Label)
    [IO.File]::WriteAllText("$layout\AppxManifest.xml", $manifest)
    & "$tools\makeappx.exe" pack /d $layout /p $package /h SHA256 /o
    if ($LASTEXITCODE) { throw "MakeAppx failed ($LASTEXITCODE)" }

    $certParams = @{
        Type = 'Custom'
        Subject = $publisher
        FriendlyName = 'SciTermi Alpha'
        KeyUsage = 'DigitalSignature'
        KeyExportPolicy = 'Exportable'
        CertStoreLocation = 'Cert:\CurrentUser\My'
        TextExtension = @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
    }
    $cert = New-SelfSignedCertificate @certParams
    $password = [guid]::NewGuid().ToString('N')
    $secret = ConvertTo-SecureString $password -AsPlainText -Force
    $pfx = Join-Path $work 'signer.pfx'
    Export-PfxCertificate -Cert $cert -FilePath $pfx -Password $secret | Out-Null
    & "$tools\signtool.exe" sign /fd SHA256 /a /f $pfx /p $password $package
    if ($LASTEXITCODE) { throw "SignTool failed ($LASTEXITCODE)" }
    Export-Certificate -Cert $cert -FilePath "$work\$base.cer" | Out-Null
    Copy-Item -LiteralPath $package, "$work\$base.cer" -Destination $out -Force
} finally {
    if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
    if ($cert) { Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)" -DeleteKey }
}
