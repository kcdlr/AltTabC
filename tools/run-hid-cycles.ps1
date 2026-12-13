[CmdletBinding()]
param(
    [string]$Port = 'COM6',
    [Parameter(Mandatory)]
    [string]$Output,
    [ValidateRange(1, 1000)]
    [int]$Count = 10,
    [ValidateRange(0, 1000)]
    [int]$AltPressMs = 0,
    [ValidateRange(0, 1000)]
    [int]$TabPressMs = 0,
    [ValidateRange(0, 1000)]
    [int]$BeforeAltReleaseMs = 25,
    [ValidateRange(0, 10000)]
    [int]$OperationIntervalMs = 500,
    [string]$RunPrefix = 'CYCLE',
    [switch]$SampleForeground
)

$ErrorActionPreference = 'Stop'
if (Get-Process -Name Taskmgr -ErrorAction SilentlyContinue) {
    throw 'Close Task Manager before the controlled HID run.'
}

if (-not ('AltTabCHidNative' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class AltTabCHidNative {
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
}
'@
}

$outputDirectory = Split-Path -Parent $Output
if ($outputDirectory -and -not (Test-Path -LiteralPath $outputDirectory)) {
    New-Item -ItemType Directory -Path $outputDirectory | Out-Null
}
$foregroundOutput = [IO.Path]::ChangeExtension($Output, '.foreground.tsv')
if ($SampleForeground) {
    "run`toffsetMs`thostAt`thwnd`tpid" |
        Set-Content -LiteralPath $foregroundOutput -Encoding utf8
}

$serial = [IO.Ports.SerialPort]::new($Port, 115200)
$serial.NewLine = "`n"
$serial.ReadTimeout = 5000
$probeReady = $false
try {
    $serial.Open()
    $serial.DiscardInBuffer()
    $serial.WriteLine('PING')
    $probe = $serial.ReadLine().Trim()
    $supported = $probe -cin 'PONG alttabc-hid-probe/4', 'PONG alttabc-hid-probe/5'
    if (-not $supported) { throw "Unexpected Pico firmware: $probe" }
    $probeReady = $true
    "probe`t$probe" | Set-Content -LiteralPath $Output -Encoding utf8
    "hostSentAt`thostReceivedAt`trun`tdeviceResult" |
        Add-Content -LiteralPath $Output -Encoding utf8

    1..$Count | ForEach-Object {
        $runId = "$RunPrefix-$_"
        $steps = [Collections.Generic.List[string]]::new()
        $steps.Add('KD:LALT')
        if ($AltPressMs) { $steps.Add("S:$AltPressMs") }
        $steps.Add('KD:TAB')
        if ($TabPressMs) { $steps.Add("S:$TabPressMs") }
        $steps.Add('KU:TAB')
        if ($BeforeAltReleaseMs) { $steps.Add("S:$BeforeAltReleaseMs") }
        $steps.Add('KU:LALT')
        $command = "RUN $runId $($steps -join ';')"
        $sentAt = [DateTimeOffset]::Now.ToString('o')
        $serial.WriteLine($command)
        $reply = $serial.ReadLine().Trim()
        $receivedAt = [DateTimeOffset]::Now.ToString('o')
        "$sentAt`t$receivedAt`t$command`t$reply" |
            Add-Content -LiteralPath $Output -Encoding utf8
        if (-not $reply.StartsWith("DONE $runId ")) {
            throw "Probe failure: $reply"
        }

        if ($SampleForeground) {
            $previousOffset = 0
            foreach ($offset in @(0, 25, 50, 100, 250, 600)) {
                if ($offset -gt $previousOffset) {
                    Start-Sleep -Milliseconds ($offset - $previousOffset)
                }
                $hwnd = [AltTabCHidNative]::GetForegroundWindow()
                [uint32]$processId = 0
                if ($hwnd -ne [IntPtr]::Zero) {
                    [void][AltTabCHidNative]::GetWindowThreadProcessId($hwnd, [ref]$processId)
                }
                "$runId`t$offset`t$([DateTimeOffset]::Now.ToString('o'))`t$('0x{0:x}' -f $hwnd.ToInt64())`t$processId" |
                    Add-Content -LiteralPath $foregroundOutput -Encoding utf8
                $previousOffset = $offset
            }
        }
        if ($OperationIntervalMs) { Start-Sleep -Milliseconds $OperationIntervalMs }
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

Write-Output "Physical HID cycle sequence completed: $Output"
if ($SampleForeground) { Write-Output "Foreground samples: $foregroundOutput" }
