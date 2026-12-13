[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string] $Installer,

    [Parameter(Mandatory)]
    [ValidatePattern('^\d+\.\d+\.\d+$')]
    [string] $Version
)

$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Installed lifecycle tests may run only on a disposable GitHub-hosted runner.'
}
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = [Security.Principal.WindowsPrincipal]::new($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Installed lifecycle tests require an administrator runner.'
}
if (-not (Test-Path -LiteralPath $Installer -PathType Leaf)) {
    throw "Installer not found: $Installer"
}

$setupLog = Join-Path $env:RUNNER_TEMP 'alttabc-setup.log'
$uninstallLog = Join-Path $env:RUNNER_TEMP 'alttabc-uninstall.log'
$installed = $null
$uninstaller = $null
$testProcess = $null
$passed = $false

try {
    $setup = Start-Process -FilePath $Installer -ArgumentList @(
        '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=$setupLog"
    ) -Wait -PassThru
    if ($setup.ExitCode -ne 0) { throw "Silent install failed: $($setup.ExitCode)" }

    $installMarker = Get-ItemProperty -LiteralPath 'HKLM:\Software\AltTabC'
    $installed = $installMarker.InstallPath
    $expectedPath = Join-Path $env:ProgramFiles 'AltTabC\AltTabC.exe'
    if ($installed -ne $expectedPath -or -not (Test-Path -LiteralPath $installed -PathType Leaf)) {
        throw "Installer did not place AltTabC in Program Files: $installed"
    }
    $uninstaller = Join-Path (Split-Path -Parent $installed) 'unins000.exe'
    if (-not (Test-Path -LiteralPath $uninstaller -PathType Leaf)) {
        throw 'Uninstaller is missing after installation.'
    }
    $actualVersion = [Diagnostics.FileVersionInfo]::GetVersionInfo($installed).ProductVersion
    if ($actualVersion -ne $Version -or $installMarker.Version -ne $Version) {
        throw "Installed version mismatch: $actualVersion / $($installMarker.Version)"
    }

    $sid = $identity.User.Value
    $taskName = "AltTabC-Startup-$sid"
    $register = Start-Process -FilePath $installed -ArgumentList @(
        '--startup-task', 'install', '--requester-sid', $sid
    ) -Wait -PassThru
    if ($register.ExitCode -ne 0) { throw "Task registration failed: $($register.ExitCode)" }
    $query = Start-Process -FilePath $installed -ArgumentList @(
        '--startup-task', 'query'
    ) -Wait -PassThru
    if ($query.ExitCode -ne 0) { throw "Registered task is invalid: $($query.ExitCode)" }

    $task = Get-ScheduledTask -TaskName $taskName -ErrorAction Stop
    function Resolve-TaskIdentity([string] $value) {
        if ($value -match '^S-1-') { return $value }
        return ([Security.Principal.NTAccount]$value).Translate(
            [Security.Principal.SecurityIdentifier]).Value
    }
    if ($task.Principal.RunLevel -ne 'Highest' -or
        $task.Principal.LogonType -ne 'Interactive' -or
        (Resolve-TaskIdentity $task.Principal.UserId) -ne $sid) {
        throw 'Task principal is not the current user with highest interactive privileges.'
    }
    if ($task.Triggers.Count -ne 1 -or
        $task.Triggers[0].CimClass.CimClassName -ne 'MSFT_TaskLogonTrigger' -or
        (Resolve-TaskIdentity $task.Triggers[0].UserId) -ne $sid) {
        throw 'Task does not have one current-user logon trigger.'
    }
    if ($task.Actions.Count -ne 1 -or $task.Actions[0].Execute -ne $installed -or
        $task.Actions[0].Arguments -or
        $task.Actions[0].WorkingDirectory -ne (Split-Path -Parent $installed)) {
        throw 'Task action does not match the installed executable.'
    }
    $acl = Get-Acl -LiteralPath (Join-Path $env:windir "System32\Tasks\$taskName")
    if (-not $acl.AreAccessRulesProtected) { throw 'Task DACL inherits permissions.' }
    $rules = @($acl.GetAccessRules($true, $false, [Security.Principal.SecurityIdentifier]))
    $expectedRules = @{
        'S-1-5-18' = 2032127
        'S-1-5-32-544' = 2032127
        $sid = 1179817
    }
    if ($rules.Count -ne $expectedRules.Count) { throw 'Task DACL has unexpected ACEs.' }
    foreach ($rule in $rules) {
        $subject = $rule.IdentityReference.Value
        if (-not $expectedRules.ContainsKey($subject) -or
            $rule.AccessControlType -ne 'Allow' -or
            [int]$rule.FileSystemRights -ne $expectedRules[$subject] -or
            $rule.IsInherited -or $rule.InheritanceFlags -ne 'None' -or
            $rule.PropagationFlags -ne 'None') {
            throw "Unexpected task ACE: $subject"
        }
    }

    $testProcess = Start-Process -FilePath $installed -PassThru
    $mutexReady = $false
    for ($attempt = 0; $attempt -lt 50; $attempt++) {
        $testProcess.Refresh()
        if ($testProcess.HasExited) {
            throw "Installed AltTabC exited before uninstall: $($testProcess.ExitCode)"
        }
        try {
            $mutex = [Threading.Mutex]::OpenExisting('Local\AltTabC.SingleInstance.991d3cb4')
            $mutex.Dispose()
            $mutexReady = $true
            break
        } catch [Threading.WaitHandleCannotBeOpenedException] {
            Start-Sleep -Milliseconds 200
        }
    }
    if (-not $mutexReady) { throw 'Installed AltTabC did not create its instance mutex.' }
    Write-Host "Installed AltTabC is running as PID $($testProcess.Id)."

    $uninstall = Start-Process -FilePath $uninstaller -ArgumentList @(
        '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=$uninstallLog"
    ) -Wait -PassThru
    if ($uninstall.ExitCode -ne 0) {
        throw "Running-app uninstall failed: $($uninstall.ExitCode)"
    }
    if (-not $testProcess.WaitForExit(10000)) {
        throw 'Uninstaller did not gracefully stop the installed AltTabC process.'
    }
    for ($attempt = 0; $attempt -lt 50; $attempt++) {
        if (-not (Test-Path -LiteralPath $installed) -and
            -not (Test-Path -LiteralPath $uninstaller)) { break }
        Start-Sleep -Milliseconds 200
    }
    if (Test-Path -LiteralPath $installed) { throw 'Installed EXE remains after uninstall.' }
    if (Test-Path -LiteralPath $uninstaller) { throw 'Uninstaller remains after uninstall.' }
    if (Test-Path -LiteralPath 'HKLM:\Software\AltTabC') {
        throw 'Installed-build registry marker remains after uninstall.'
    }
    if (Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue) {
        throw 'Startup task remains after uninstall.'
    }
    $passed = $true
    Write-Host 'Installed lifecycle passed: install, task registration, running-app shutdown, uninstall, cleanup.'
} finally {
    if (-not $passed) {
        foreach ($log in @($setupLog, $uninstallLog)) {
            if (Test-Path -LiteralPath $log -PathType Leaf) {
                Write-Host "Last 100 lines of $log"
                Get-Content -LiteralPath $log -Tail 100
            }
        }
        if ($testProcess) {
            $testProcess.Refresh()
            if (-not $testProcess.HasExited) {
                Stop-Process -Id $testProcess.Id -ErrorAction SilentlyContinue
            }
        }
        if ($installed) {
            Write-Host "Installed EXE remains: $(Test-Path -LiteralPath $installed)"
        }
        if ($uninstaller) {
            Write-Host "Uninstaller remains: $(Test-Path -LiteralPath $uninstaller)"
        }
    }
}
