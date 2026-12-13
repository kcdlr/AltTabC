[CmdletBinding()]
param(
    [string]$HidLog = (Join-Path (Split-Path -Parent $PSScriptRoot) 'artifacts\hid-validation-corrective.log'),
    [string]$AppLog = (Join-Path (Split-Path -Parent $PSScriptRoot) 'artifacts\alttabc-diagnostics-corrective.log'),
    [string]$Output = (Join-Path (Split-Path -Parent $PSScriptRoot) 'artifacts\hid-activation-correlation.tsv'),
    [string[]]$ExpectedNativeRuns = @(),
    [switch]$AllowUnconfirmed
)

$ErrorActionPreference = 'Stop'

function Get-RequiredField($Record, [string]$Name) {
    if (-not $Record.Fields.ContainsKey($Name)) {
        throw "Log line $($Record.Line) has no '$Name': $($Record.Raw)"
    }
    return $Record.Fields[$Name]
}

$runs = @(foreach ($line in Get-Content -LiteralPath $HidLog) {
    if ($line -notmatch "\tRUN ([^ \t]+) ") { continue }
    $runName = $matches[1]
    if ($line -notmatch "\tDONE $([regex]::Escape($runName)) ") {
        throw "HID run did not complete with a matching device result: $line"
    }
    if ($runName -eq 'DOUBLE-MIN') {
        'DOUBLE-MIN/1'
        'DOUBLE-MIN/2'
    } else {
        $runName
    }
})
if ($runs.Count -eq 0) {
    throw "No completed HID runs were found in $HidLog"
}
$customRuns = @($runs | Where-Object { $_ -notin $ExpectedNativeRuns })

# File order is evidence from this capture, not an application-generated identifier.
$lineNumber = 0
$records = @(foreach ($line in Get-Content -LiteralPath $AppLog) {
    ++$lineNumber
    if ($line -notmatch '^(\d+)\s+(\S+)\s+(.*)$') { continue }
    $tick = [uint64]$matches[1]
    $category = $matches[2]
    $detail = $matches[3]
    $fields = @{}
    foreach ($field in [regex]::Matches($detail, '(?:^|\s)([A-Za-z][A-Za-z0-9]*)=([^\s]+)')) {
        $fields[$field.Groups[1].Value] = $field.Groups[2].Value.ToLowerInvariant()
    }
    if ($category -eq 'activation' -and $detail -match '^(queued|complete)(?:\s|$)') {
        throw "Log line $lineNumber uses the older activation log order; use a fresh capture"
    }
    if ($category -in @('cycle-open', 'cycle-view', 'commit', 'activation', 'activation-queued', 'activation-complete') -and
        ($fields.ContainsKey('cycle') -or $fields.ContainsKey('request'))) {
        throw "Log line $lineNumber uses the retired cycle/request ID format; use a fresh capture"
    }
    [pscustomobject]@{
        Line = $lineNumber
        Tick = $tick
        Category = $category
        Detail = $detail
        Fields = $fields
        Raw = $line
    }
})
$opens = @($records | Where-Object Category -eq 'cycle-open')
if ($opens.Count -ne $customRuns.Count) {
    throw "Expected custom HID operation count ($($customRuns.Count)) does not match overlay opening count ($($opens.Count))"
}

$queued = @(foreach ($record in $records) {
    if ($record.Category -ne 'activation-queued') { continue }
    $start = [uint64](Get-RequiredField $record 'start')
    $deadline = [uint64](Get-RequiredField $record 'deadline')
    if ($deadline -le $start -or $deadline - $start -ne 500) {
        throw "Invalid activation deadline at log line $($record.Line)"
    }
    [pscustomobject]@{
        Record = $record
        Target = Get-RequiredField $record 'hwnd'
        Incarnation = [uint64](Get-RequiredField $record 'incarnation')
        Start = $start
        Deadline = $deadline
        Controller = $null
        Worker = $null
    }
})
$successes = @($records | Where-Object {
    $_.Category -eq 'activation' -and $_.Detail -match '^success(?:\s|$)'
})
$completions = @($records | Where-Object Category -eq 'activation-complete')

# Controller success describes its current pending submission. A new submission
# supersedes that wait, so the nearest preceding queued record is its source.
$nextQueued = 0
foreach ($record in $successes) {
    while ($nextQueued -lt $queued.Count -and
           $queued[$nextQueued].Record.Line -lt $record.Line) { ++$nextQueued }
    if ($nextQueued -eq 0) { throw "Controller success at log line $($record.Line) has no submission" }
    $submission = $queued[$nextQueued - 1]
    $observedAt = [uint64](Get-RequiredField $record 'observedAt')
    if ($submission.Controller -or
        (Get-RequiredField $record 'observedHwnd') -ne $submission.Target -or
        [uint64](Get-RequiredField $record 'start') -ne $submission.Start -or
        $observedAt -lt $submission.Start -or $observedAt -ge $submission.Deadline) {
        throw "Controller success at log line $($record.Line) conflicts with the current submission"
    }
    $submission.Controller = $record
}

# The worker logs completion while still busy, before accepting another request.
$nextQueued = 0
foreach ($record in $completions) {
    while ($nextQueued -lt $queued.Count -and
           $queued[$nextQueued].Record.Line -lt $record.Line) { ++$nextQueued }
    if ($nextQueued -eq 0) {
        throw "Worker completion at log line $($record.Line) has no submission"
    }
    $submission = $queued[$nextQueued - 1]
    if ($submission.Worker -or
        (Get-RequiredField $record 'hwnd') -ne $submission.Target -or
        [uint64](Get-RequiredField $record 'incarnation') -ne $submission.Incarnation -or
        [uint64](Get-RequiredField $record 'workerStart') -ne $submission.Start -or
        [uint64](Get-RequiredField $record 'completedAt') -lt $submission.Start) {
        throw "Worker completion at log line $($record.Line) conflicts with submission $($submission.Record.Line)"
    }
    $submission.Worker = $record
}

$rows = @(for ($index = 0; $index -lt $opens.Count; ++$index) {
    $opening = $opens[$index]
    $endLine = if ($index + 1 -lt $opens.Count) { $opens[$index + 1].Line } else { $lineNumber + 1 }
    $span = @($records | Where-Object { $_.Line -ge $opening.Line -and $_.Line -lt $endLine })
    $commits = @($span | Where-Object Category -eq 'commit')
    if ($commits.Count -ne 1) {
        throw "Overlay opening at log line $($opening.Line) has $($commits.Count) commits; cannot correlate the HID operation"
    }
    $commit = $commits[0]
    $views = @($span | Where-Object { $_.Category -eq 'cycle-view' -and $_.Line -lt $commit.Line })
    if ($views.Count -eq 0) {
        throw "Commit at log line $($commit.Line) has no preceding cycle-view selection"
    }
    $view = $views[-1]
    $submissions = @($queued | Where-Object {
        $_.Record.Line -gt $commit.Line -and $_.Record.Line -lt $endLine
    })
    if ($submissions.Count -ne 1) {
        throw "Commit at log line $($commit.Line) has $($submissions.Count) submissions before the next opening"
    }
    $submission = $submissions[0]
    $selected = Get-RequiredField $view 'selectedHwnd'
    $incarnation = [uint64](Get-RequiredField $view 'incarnation')
    $committed = Get-RequiredField $commit 'selectedHwnd'
    $controller = $submission.Controller
    $worker = $submission.Worker
    $controllerConfirmed = $null -ne $controller
    $workerConfirmed = $null -ne $worker -and
        [int](Get-RequiredField $worker 'status') -eq 0 -and
        (Get-RequiredField $worker 'observed') -eq $submission.Target -and
        (Get-RequiredField $worker 'iconic') -in @('false', '0') -and
        [uint64](Get-RequiredField $worker 'completedAt') -lt $submission.Deadline
    $actual = if ($controllerConfirmed) {
        Get-RequiredField $controller 'observedHwnd'
    } elseif ($null -ne $worker) {
        Get-RequiredField $worker 'observed'
    } else { $null }
    [pscustomobject]@{
        Operation = $index + 1
        Run = $customRuns[$index]
        OpeningLine = $opening.Line
        OpeningAt = $opening.Tick
        CommitAt = $commit.Tick
        SubmissionLine = $submission.Record.Line
        StartedAt = $submission.Start
        Deadline = $submission.Deadline
        SelectedHwnd = $selected
        Incarnation = $incarnation
        TargetHwnd = $submission.Target
        TargetMatchesSelection = $selected -eq $committed -and
                                 $committed -eq $submission.Target -and
                                 $incarnation -eq $submission.Incarnation
        ActualForegroundHwnd = $actual
        ControllerObservedAt = if ($controllerConfirmed) { [uint64](Get-RequiredField $controller 'observedAt') } else { $null }
        WorkerCompletedAt = if ($null -ne $worker) { [uint64](Get-RequiredField $worker 'completedAt') } else { $null }
        ControllerConfirmed = $controllerConfirmed
        WorkerActualConfirmed = $workerConfirmed
        ForegroundConfirmed = $controllerConfirmed -or $workerConfirmed
    }
})
$mismatches = @($rows | Where-Object { -not $_.TargetMatchesSelection })
$unconfirmed = @($rows | Where-Object { -not $_.ForegroundConfirmed })
if ($mismatches.Count -or ($unconfirmed.Count -and -not $AllowUnconfirmed)) {
    $details = @($mismatches + $unconfirmed | Sort-Object Operation -Unique | ForEach-Object {
        "operation=$($_.Operation) run=$($_.Run) openingLine=$($_.OpeningLine) selected=$($_.SelectedHwnd) target=$($_.TargetHwnd) controllerConfirmed=$($_.ControllerConfirmed) workerConfirmed=$($_.WorkerActualConfirmed)"
    })
    throw "HID activation correlation failed: $($details -join '; ')"
}

$outputDirectory = Split-Path -Parent $Output
if ($outputDirectory -and -not (Test-Path -LiteralPath $outputDirectory)) {
    New-Item -ItemType Directory -Path $outputDirectory | Out-Null
}
$rows | Export-Csv -LiteralPath $Output -Delimiter "`t" -NoTypeInformation -Encoding utf8
$rows
