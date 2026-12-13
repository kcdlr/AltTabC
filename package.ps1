[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidatePattern('^\d+\.\d+\.\d+$')]
    [string] $Version,
    [string] $InnoCompiler,
    [string] $CertificatePath = $env:ALTTABC_SIGN_PFX,
    [string] $CertificatePassword = $env:ALTTABC_SIGN_PASSWORD
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $MyInvocation.MyCommand.Path
$releaseDirectory = Join-Path $repo "artifacts\package-build-$Version"
$sourceExecutable = Join-Path $releaseDirectory 'AltTabC.exe'
$distDirectory = Join-Path $repo "dist\$Version"
$stageDirectory = Join-Path $repo "artifacts\package-$Version"

$repoPrefix = [IO.Path]::GetFullPath($repo).TrimEnd('\') + '\'
foreach ($path in @($distDirectory, $stageDirectory)) {
    $fullPath = [IO.Path]::GetFullPath($path)
    if (-not $fullPath.StartsWith($repoPrefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to replace a packaging directory outside the repository: $fullPath"
    }
}

function Invoke-NativeChecked {
    param([string] $FilePath, [string[]] $ArgumentList)
    & $FilePath @ArgumentList
    if ($LASTEXITCODE -ne 0) { throw "$FilePath failed with exit code $LASTEXITCODE." }
}

if (-not $InnoCompiler) {
    $commands = @(
        (Join-Path ${env:ProgramFiles} 'Inno Setup 7\ISCC.exe'),
        (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 7\ISCC.exe')
    )
    $InnoCompiler = $commands | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
}
if (-not $InnoCompiler -or -not (Test-Path -LiteralPath $InnoCompiler -PathType Leaf)) {
    throw 'Inno Setup 7.1.1 or newer ISCC.exe was not found. Pass -InnoCompiler explicitly.'
}
$compilerVersion = & $InnoCompiler --version
if ($LASTEXITCODE -ne 0 -or ([string]$compilerVersion).Trim() -notmatch '^\d+\.\d+\.\d+$' -or
    [version]([string]$compilerVersion).Trim() -lt [version]'7.1.1') {
    throw 'Inno Setup 7.1.1 or newer is required.'
}

if (Test-Path -LiteralPath $stageDirectory) {
    throw "Packaging stage already exists: $stageDirectory. Move it to the Recycle Bin before retrying."
}
if (Test-Path -LiteralPath $distDirectory) {
    throw "Distribution output already exists: $distDirectory. Move it to the Recycle Bin before retrying."
}
& (Join-Path $repo 'build.ps1') -Configuration Release -Version $Version `
    -OutputDirectory $releaseDirectory
if (-not (Test-Path -LiteralPath $sourceExecutable -PathType Leaf)) {
    throw "Release executable was not produced: $sourceExecutable"
}
New-Item -ItemType Directory -Path $stageDirectory, $distDirectory | Out-Null
Copy-Item -LiteralPath $sourceExecutable -Destination (Join-Path $stageDirectory 'AltTabC.exe')
Copy-Item -LiteralPath (Join-Path $repo 'docs\user-guide.md') `
    -Destination (Join-Path $stageDirectory 'README.md')
Copy-Item -LiteralPath (Join-Path $repo 'LICENSE') -Destination $stageDirectory
Copy-Item -LiteralPath (Join-Path $repo 'THIRD-PARTY-NOTICES.md') -Destination $stageDirectory
$thirdPartyDirectory = Join-Path $stageDirectory 'third_party'
$powerToysDirectory = Join-Path $thirdPartyDirectory 'powertoys'
New-Item -ItemType Directory -Path $powerToysDirectory | Out-Null
Copy-Item -LiteralPath (Join-Path $repo 'third_party\powertoys\LICENSE') `
    -Destination $powerToysDirectory
$distributionDocuments = @(
    (Join-Path $stageDirectory 'README.md'),
    (Join-Path $stageDirectory 'LICENSE'),
    (Join-Path $stageDirectory 'THIRD-PARTY-NOTICES.md'),
    $thirdPartyDirectory
)

$stagedExecutable = Join-Path $stageDirectory 'AltTabC.exe'
$versionInfo = [Diagnostics.FileVersionInfo]::GetVersionInfo($stagedExecutable)
if ($versionInfo.ProductVersion -ne $Version -or $versionInfo.FileVersion -ne $Version) {
    throw "EXE version mismatch: expected $Version, got $($versionInfo.ProductVersion)."
}
$signingScript = Join-Path $repo 'tools\Sign-ReleaseFile.ps1'
if ($CertificatePath) {
    & $signingScript -Path $stagedExecutable -CertificatePath $CertificatePath `
        -CertificatePassword $CertificatePassword
}

$portable = Join-Path $distDirectory "AltTabC-v$Version-windows-x64-portable.zip"
Compress-Archive -LiteralPath (@($stagedExecutable) + $distributionDocuments) `
    -DestinationPath $portable -CompressionLevel Optimal

$compilerArguments = @(
    "/DMyAppVersion=$Version",
    "/DSourceDir=$stageDirectory",
    "/DOutputDir=$distDirectory",
    (Join-Path $repo 'installer\AltTabC.iss')
)
if ($CertificatePath) {
    $powerShell = (Get-Process -Id $PID).Path.Replace('$', '$$')
    $scriptPath = $signingScript.Replace('$', '$$')
    $compilerArguments += @(
        '/DSignRelease',
        ('/Salttabc=$q{0}$q -NoProfile -ExecutionPolicy Bypass -File $q{1}$q -Path $f' -f
            $powerShell, $scriptPath)
    )
}
# Inno Setup logs the signing command. Keep credentials in the child environment.
$previousCertificatePath = $env:ALTTABC_SIGN_PFX
$previousCertificatePassword = $env:ALTTABC_SIGN_PASSWORD
try {
    if ($CertificatePath) {
        $env:ALTTABC_SIGN_PFX = (Resolve-Path -LiteralPath $CertificatePath).Path
        $env:ALTTABC_SIGN_PASSWORD = $CertificatePassword
    }
    Invoke-NativeChecked -FilePath $InnoCompiler -ArgumentList $compilerArguments
} finally {
    $env:ALTTABC_SIGN_PFX = $previousCertificatePath
    $env:ALTTABC_SIGN_PASSWORD = $previousCertificatePassword
}
$installer = Join-Path $distDirectory "AltTabC-v$Version-windows-x64-setup.exe"
if (-not (Test-Path -LiteralPath $installer -PathType Leaf)) { throw 'Installer was not produced.' }
$installerVersion = [Diagnostics.FileVersionInfo]::GetVersionInfo($installer).ProductVersion.Trim()
if ($installerVersion -ne $Version) {
    throw "Installer version mismatch: expected $Version, got $installerVersion."
}

$installerArchive = Join-Path $distDirectory "AltTabC-v$Version-windows-x64-installer.zip"
Compress-Archive -LiteralPath (@($installer) + $distributionDocuments) `
    -DestinationPath $installerArchive -CompressionLevel Optimal

$hashes = foreach ($path in @($portable, $installer, $installerArchive)) {
    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant()
    "$hash  $(Split-Path -Leaf $path)"
}
$hashes | Set-Content -LiteralPath (Join-Path $distDirectory 'SHA256SUMS.txt') -Encoding ascii
Get-ChildItem -LiteralPath $distDirectory | Select-Object Name, Length
