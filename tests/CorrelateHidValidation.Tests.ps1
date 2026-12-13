[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$fixtureDirectory = Join-Path $repo 'artifacts\hid-correlation-tests'
[void][IO.Directory]::CreateDirectory($fixtureDirectory)
$hid = Join-Path $fixtureDirectory 'hid.log'
$app = Join-Path $fixtureDirectory 'app.log'
$output = Join-Path $fixtureDirectory 'result.tsv'
$script = Join-Path $repo 'tools\correlate-hid-validation.ps1'

function Invoke-Fixture([string[]]$Lines, [string]$ExpectedError = '',
                        [string]$Run = 'SAMPLE') {
    "sent`treceived`tRUN $Run KD:LALT;KD:TAB;KU:LALT`tDONE $Run ok" |
        Set-Content -LiteralPath $hid -Encoding utf8
    $Lines | Set-Content -LiteralPath $app -Encoding utf8
    try {
        $rows = @(& $script -HidLog $hid -AppLog $app -Output $output)
    } catch {
        if ($ExpectedError -and $_.Exception.Message.Contains($ExpectedError)) { return }
        throw
    }
    if ($ExpectedError) { throw "Expected correlation failure: $ExpectedError" }
    $expectedCount = if ($Run -eq 'DOUBLE-MIN') { 2 } else { 1 }
    if ($rows.Count -ne $expectedCount -or
        @($rows | Where-Object { -not $_.ForegroundConfirmed -or
                                  -not $_.TargetMatchesSelection }).Count) {
        throw 'Valid capture was not confirmed'
    }
}

$opening = @(
    '100 cycle-open foreground=0x1 count=2'
    '101 cycle-view selectedHwnd=0x2 incarnation=3 index=1 count=2'
    '102 commit selectedHwnd=0x2'
    '102 activation-queued hwnd=0x2 incarnation=3 pid=4 start=102 deadline=602'
)
$success = '110 activation success start=102 observedHwnd=0x2 observedAt=110'
$completion = '111 activation-complete hwnd=0x2 incarnation=3 status=0 observed=0x2 iconic=false workerStart=102 completedAt=109'
Invoke-Fixture ($opening + $success + $completion)
Invoke-Fixture ($opening + $completion)
Invoke-Fixture ($opening + $success)
Invoke-Fixture ($opening + $completion.Replace('iconic=false', 'iconic=true')) 'HID activation correlation failed'
Invoke-Fixture ($opening + $completion.Replace('completedAt=109', 'completedAt=602')) 'HID activation correlation failed'
Invoke-Fixture ($opening + $completion.Replace('observed=0x2', 'observed=0x1')) 'HID activation correlation failed'
Invoke-Fixture (($opening -replace 'deadline=602', 'deadline=603') + $success) 'Invalid activation deadline'
Invoke-Fixture ($opening + $opening[-1] + $success) '2 submissions'
Invoke-Fixture ($opening + $success + $success) 'conflicts with the current submission'
Invoke-Fixture ($opening[0], $opening[2], $opening[3], $success) 'no preceding cycle-view'
Invoke-Fixture (($opening -replace 'selectedHwnd=0x2', 'selectedHwnd=0x9') + $success) 'HID activation correlation failed'
Invoke-Fixture ($opening[0..2] + $opening[-1].Replace('activation-queued', 'activation queued') + $success) 'older activation log order'

# Each completion is logged before the next request can be accepted, even when
# two requests have the same target and millisecond start.
$secondOpening = @(
    '102 cycle-open foreground=0x1 count=2'
    '102 cycle-view selectedHwnd=0x2 incarnation=3 index=1 count=2'
    '102 commit selectedHwnd=0x2'
    '102 activation-queued hwnd=0x2 incarnation=3 pid=4 start=102 deadline=602'
)
$firstCompletion = $completion.Replace('111 activation', '102 activation').Replace('completedAt=109', 'completedAt=102')
$secondCompletion = $completion.Replace('completedAt=109', 'completedAt=103')
$firstSuccess = $success.Replace('110 activation', '102 activation').Replace('observedAt=110', 'observedAt=102')
Invoke-Fixture ($opening + $firstCompletion + $secondOpening + $secondCompletion) '' 'DOUBLE-MIN'
Invoke-Fixture ($opening + $secondOpening + $secondCompletion) 'HID activation correlation failed' 'DOUBLE-MIN'
Invoke-Fixture ($opening + $firstSuccess + $secondOpening + $secondCompletion) '' 'DOUBLE-MIN'
Invoke-Fixture ($opening + $firstCompletion.Replace('workerStart=102', 'workerStart=101') + $secondOpening + $secondCompletion) 'conflicts with submission' 'DOUBLE-MIN'
Write-Output 'All HID correlation fixtures passed.'
