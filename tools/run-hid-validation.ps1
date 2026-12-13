[CmdletBinding()]
param(
    [string]$Port = 'COM6',
    [string]$Output = (Join-Path (Split-Path -Parent $PSScriptRoot) 'artifacts\hid-validation.log'),
    [ValidateSet('3', '4', '5')]
    [string]$ExpectedProbeVersion,
    [switch]$SampleForeground
)

$ErrorActionPreference = 'Stop'

$taskManager = Get-Process -Name Taskmgr -ErrorAction SilentlyContinue
if ($null -ne $taskManager) {
    throw 'Close Task Manager before the controlled HID run. It can be elevated, and concurrent input makes the capture unsuitable for acceptance evidence.'
}

if ($SampleForeground -and -not ('AltTabCHidValidationNative' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class AltTabCHidValidationNative {
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
}
'@
}

$serial = [System.IO.Ports.SerialPort]::new($Port, 115200)
$serial.NewLine = "`n"
$serial.ReadTimeout = 3000
$runs = [System.Collections.Generic.List[string]]::new()
foreach ($hold in @(0, 1, 5, 10, 25, 50, 100)) {
    $runs.Add("RUN LALT-HOLD-$hold KD:LALT;KD:TAB;KU:TAB;S:$hold;KU:LALT")
}
$runs.Add('RUN RALT-HOLD-25 KD:RALT;KD:TAB;KU:TAB;S:25;KU:RALT')
$runs.Add('RUN REVERSE KD:LALT;KD:SHIFT;KD:TAB;KU:TAB;KU:SHIFT;KU:LALT')
$runs.Add('RUN DOUBLE-MIN KD:LALT;KD:TAB;KU:TAB;KU:LALT;KD:LALT;KD:TAB;KU:TAB;KU:LALT')
$runs.Add('RUN REPEAT KD:LALT;KD:TAB;S:700;KU:TAB;KU:LALT')

$outputDirectory = Split-Path -Parent $Output
if (-not (Test-Path -LiteralPath $outputDirectory)) {
    New-Item -ItemType Directory -Path $outputDirectory | Out-Null
}
$foregroundOutput = [IO.Path]::ChangeExtension($Output, '.foreground.tsv')
if ($SampleForeground) {
    "run`toffsetMs`thostAt`thwnd`tpid" |
        Set-Content -LiteralPath $foregroundOutput -Encoding utf8
}

$probeReady = $false
try {
    $serial.Open()
    $serial.DiscardInBuffer()
    $serial.WriteLine('PING')
    $probe = $serial.ReadLine().Trim()
    $supported = $probe -cin 'PONG alttabc-hid-probe/4', 'PONG alttabc-hid-probe/5'
    if ($ExpectedProbeVersion) {
        $supported = $probe -ceq "PONG alttabc-hid-probe/$ExpectedProbeVersion"
    }
    if (-not $supported) { throw "Unexpected Pico firmware: $probe" }
    $probeReady = $true
    "probe`t$probe" | Set-Content -LiteralPath $Output -Encoding utf8
    "hostSentAt`thostReceivedAt`trun`tdeviceResult" | Add-Content -LiteralPath $Output -Encoding utf8
    foreach ($command in $runs) {
        if ($command -notmatch '^RUN ([^ ]+) ') { throw "Invalid run command: $command" }
        $runId = $matches[1]
        if ($SampleForeground) {
            $beforeHwnd = [AltTabCHidValidationNative]::GetForegroundWindow()
            [uint32]$beforePid = 0
            if ($beforeHwnd -ne [IntPtr]::Zero) {
                [void][AltTabCHidValidationNative]::GetWindowThreadProcessId(
                    $beforeHwnd, [ref]$beforePid)
            }
            "$runId`t-1`t$([DateTimeOffset]::Now.ToString('o'))`t$('0x{0:x}' -f $beforeHwnd.ToInt64())`t$beforePid" |
                Add-Content -LiteralPath $foregroundOutput -Encoding utf8
        }
        $sentAt = [DateTimeOffset]::Now.ToString('o')
        $serial.WriteLine($command)
        $reply = $serial.ReadLine().Trim()
        $receivedAt = [DateTimeOffset]::Now.ToString('o')
        "$sentAt`t$receivedAt`t$command`t$reply" | Add-Content -LiteralPath $Output -Encoding utf8
        if (-not $reply.StartsWith("DONE $runId ")) { throw "Pico rejected '$command': $reply" }
        if ($SampleForeground) {
            $previousOffset = 0
            foreach ($offset in @(0, 25, 50, 100, 250, 600)) {
                if ($offset -gt $previousOffset) {
                    Start-Sleep -Milliseconds ($offset - $previousOffset)
                }
                $hwnd = [AltTabCHidValidationNative]::GetForegroundWindow()
                [uint32]$processId = 0
                if ($hwnd -ne [IntPtr]::Zero) {
                    [void][AltTabCHidValidationNative]::GetWindowThreadProcessId(
                        $hwnd, [ref]$processId)
                }
                "$runId`t$offset`t$([DateTimeOffset]::Now.ToString('o'))`t$('0x{0:x}' -f $hwnd.ToInt64())`t$processId" |
                    Add-Content -LiteralPath $foregroundOutput -Encoding utf8
                $previousOffset = $offset
            }
        }
        Start-Sleep -Milliseconds 150
    }
} finally {
    if ($serial.IsOpen) {
        if ($probeReady) {
            try { $serial.WriteLine('RESET') } catch {}
        }
        $serial.Close()
    }
    $serial.Dispose()
}

Write-Output "Physical HID validation sequence completed: $Output"
if ($SampleForeground) { Write-Output "Foreground samples: $foregroundOutput" }
