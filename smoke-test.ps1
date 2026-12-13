[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release',
    [string]$Executable
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $Executable) { $Executable = Join-Path $repo "artifacts\$Configuration\AltTabC.exe" }
if (-not (Test-Path -LiteralPath $Executable)) {
    throw "Build AltTabC first: $Executable"
}

$existing = @(Get-Process -Name AltTabC -ErrorAction SilentlyContinue)
if ($existing.Count -ne 0) {
    throw 'An AltTabC process is already running. Close it before the startup smoke test.'
}

if (-not ('AltTabCSmokeNative' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class AltTabCSmokeNative
{
    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern IntPtr FindWindowW(string className, string windowName);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);

    [DllImport("user32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    public static extern bool PostMessageW(IntPtr hwnd, uint message, IntPtr wParam, IntPtr lParam);
}
'@
}

$process = Start-Process -FilePath $Executable `
    -WorkingDirectory (Split-Path -Parent $Executable) `
    -WindowStyle Hidden `
    -PassThru

try {
    Start-Sleep -Seconds 2
    $running = Get-Process -Id $process.Id -ErrorAction Stop
    $controller = [AltTabCSmokeNative]::FindWindowW('AltTabC.Controller', $null)
    $overlay = [AltTabCSmokeNative]::FindWindowW('AltTabC.Overlay', $null)
    $errorDialog = [AltTabCSmokeNative]::FindWindowW('#32770', 'AltTabC')
    [uint32]$controllerProcessId = 0
    [uint32]$overlayProcessId = 0

    if ($controller -ne [IntPtr]::Zero) {
        [void][AltTabCSmokeNative]::GetWindowThreadProcessId($controller, [ref]$controllerProcessId)
    }
    if ($overlay -ne [IntPtr]::Zero) {
        [void][AltTabCSmokeNative]::GetWindowThreadProcessId($overlay, [ref]$overlayProcessId)
    }

    if ($controllerProcessId -ne $running.Id) {
        throw 'The controller HWND was not created by the launched process.'
    }
    if ($overlayProcessId -ne $running.Id) {
        throw 'The overlay HWND was not created by the launched process.'
    }
    if ($errorDialog -ne [IntPtr]::Zero) {
        throw 'AltTabC displayed an initialization error dialog.'
    }

    if (-not [AltTabCSmokeNative]::PostMessageW($controller, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)) {
        $errorCode = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
        throw "Could not post WM_CLOSE to the controller HWND. Win32 error: $errorCode"
    }
    if (-not $process.WaitForExit(5000)) {
        throw 'AltTabC did not exit within five seconds after WM_CLOSE.'
    }
    if ($process.ExitCode -ne 0) {
        throw "AltTabC returned exit code $($process.ExitCode)."
    }

    Write-Output "AltTabC $Configuration startup smoke test passed."
}
finally {
    $remaining = Get-Process -Id $process.Id -ErrorAction SilentlyContinue
    if ($remaining) {
        Stop-Process -Id $process.Id
        [void]$process.WaitForExit(5000)
    }
}
