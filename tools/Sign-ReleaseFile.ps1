[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string] $Path,
    [string] $CertificatePath = $env:ALTTABC_SIGN_PFX,
    [string] $CertificatePassword = $env:ALTTABC_SIGN_PASSWORD
)

$ErrorActionPreference = 'Stop'
if (-not $CertificatePath -or -not (Test-Path -LiteralPath $CertificatePath -PathType Leaf)) {
    throw 'A signing certificate is required.'
}
$kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
$signTool = Get-ChildItem -LiteralPath $kits -Filter signtool.exe -Recurse |
    Where-Object FullName -Match '\\x64\\signtool\.exe$' |
    Sort-Object FullName -Descending |
    Select-Object -First 1
if (-not $signTool) { throw 'signtool.exe was not found.' }
$arguments = @('sign', '/fd', 'SHA256', '/f', $CertificatePath)
if ($CertificatePassword) { $arguments += @('/p', $CertificatePassword) }
$arguments += @('/tr', 'http://timestamp.digicert.com', '/td', 'SHA256', $Path)
& $signTool.FullName @arguments
if ($LASTEXITCODE -ne 0) { throw "Signing failed with exit code $LASTEXITCODE." }
