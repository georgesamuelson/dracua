#Requires -Version 5.1
<#
.SYNOPSIS
    Interactive Windows 11 Tier 2 live verification harness for dracua.

.DESCRIPTION
    STATUS NOTE (Untested on Windows 11; Blood 0.0.26): Live execution of this script on
    Windows 11 is Untested. Live Windows local daemon IPC transport (Named Pipe or
    ACL-protected AF_UNIX) and Windows ACL enforcement are currently `Not implemented` on
    Blood 0.0.26 (`std.sys.Unix` returns `ENOSYS` with `UNIX_PATH_MAX == 0`, and
    `std.os.current_euid()` returns `.None` on Windows). Today dracua implements Windows
    local daemon socket path resolution and validation only (`%LOCALAPPDATA%\dracua\run\dracua.sock`,
    zero TCP). This script is the interactive Windows 11 verification harness ready to run
    once live Windows local daemon transport and CLI `capture --window-id` support land.

    Exercises dracua's real Windows 11 backend against disposable, allowlisted windows and
    isolated browser sessions while preserving hard safety boundaries:
      1. Zero-friction default local `dracua start` and opt-in `--require-human-start`.
      2. Classic Win32 UIA snapshot (`windows` -> `inspect --app --window-id --elements`)
         and background Rung 1 action (`act` with positional flat `ActionStep` JSON).
      3. Windows.Graphics.Capture (WGC) JPEG window capture (`capture --app --window-id`).
      4. Background `PostMessageW` refusal on XAML/WPF surfaces (requiring exact contract
         refusal codes and explicitly failing on exit code 1 CLI usage errors).
      5. Explicit non-allowlisted app refusal (`app_not_allowlisted`) separated from the
         allowlisted elevated-window UIPI refusal check (`integrity_level_mismatch`,
         `permission_missing`, or `ax_not_authorized_for_target`; interactive; optional
         `-SkipElevated`).
      6. Five-cycle isolated Chrome/Edge CDP open (`profile_strategy: "isolated_new"`),
         snapshot, and close churn.

    Runs only against windows and child processes launched by this script, targets local
    daemon paths under `%LOCALAPPDATA%\dracua\run` (zero TCP listeners), and never touches
    default personal browser profiles.

.PARAMETER DracuaBin
    Path to the compiled `dracua.exe` binary. Defaults to `dracua.exe` on PATH.

.PARAMETER BrowserCycles
    Number of isolated Chrome/Edge CDP open-navigate-snapshot-close cycles. Defaults to 5.

.PARAMETER SkipElevated
    Skips the interactive UIPI elevated-window check.
#>
[CmdletBinding()]
param(
    [string]$DracuaBin = "dracua.exe",
    [ValidateRange(1, 20)]
    [int]$BrowserCycles = 5,
    [switch]$SkipElevated
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if ($env:OS -ne "Windows_NT") {
    Write-Error "scripts/verify/windows-tier2.ps1 must be executed natively on Windows 11."
    exit 1
}

if ([string]::IsNullOrWhiteSpace($env:LOCALAPPDATA)) {
    Write-Error "LOCALAPPDATA is unset; cannot resolve a local daemon socket path."
    exit 1
}

$script:Passed = 0
$script:Failed = 0
$script:Skipped = 0
$script:OwnedProcesses = New-Object System.Collections.Generic.List[System.Diagnostics.Process]

function Record-Result {
    param(
        [string]$Name,
        [ValidateSet("PASS", "FAIL", "SKIP")]
        [string]$Status,
        [string]$Detail
    )
    switch ($Status) {
        "PASS" { $script:Passed++ }
        "FAIL" { $script:Failed++ }
        "SKIP" { $script:Skipped++ }
    }
    Write-Host ("[{0}] {1}: {2}" -f $Status, $Name, $Detail)
}

function New-RandomHex {
    param([int]$ByteCount = 32)
    $bytes = New-Object byte[] $ByteCount
    $rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
    try {
        $rng.GetBytes($bytes)
    } finally {
        $rng.Dispose()
    }
    return ([System.BitConverter]::ToString($bytes) -replace "-", "").ToLowerInvariant()
}

function Format-Win32Argv {
    param([string[]]$Arguments)
    $escaped = @($Arguments | ForEach-Object {
        if ($_ -eq "" -or $_ -match '[\s"]') {
            $inner = ($_ -replace '(\\*)"', '$1$1\"') -replace '(\\+)$', '$1$1'
            '"' + $inner + '"'
        } else {
            $_
        }
    })
    return ($escaped -join " ")
}

function Invoke-Dracua {
    param(
        [string[]]$Arguments,
        [string]$StdinText = ""
    )
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $DracuaBin
    $psi.UseShellExecute = $false
    $psi.RedirectStandardInput = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    $psi.Arguments = Format-Win32Argv -Arguments $Arguments

    $proc = New-Object System.Diagnostics.Process
    $proc.StartInfo = $psi
    [void]$proc.Start()
    if ($StdinText.Length -gt 0) {
        $proc.StandardInput.Write($StdinText)
    }
    $proc.StandardInput.Close()
    $stdout = $proc.StandardOutput.ReadToEnd()
    $stderr = $proc.StandardError.ReadToEnd()
    $proc.WaitForExit()
    $code = $proc.ExitCode
    $proc.Dispose()
    return [PSCustomObject]@{
        ExitCode = $code
        StdOut   = $stdout.Trim()
        StdErr   = $stderr.Trim()
    }
}

function Start-ManagedDaemon {
    param(
        [string]$SocketPath,
        [string]$HumanSocketPath,
        [string]$HumanAuthValue,
        [switch]$RequireHumanStart
    )
    $argsList = New-Object System.Collections.Generic.List[string]
    $argsList.Add("daemon")
    $argsList.Add("--socket")
    $argsList.Add($SocketPath)
    $argsList.Add("--human-socket")
    $argsList.Add($HumanSocketPath)
    $argsList.Add("--human-token-stdin")
    if ($RequireHumanStart) {
        $argsList.Add("--require-human-start")
    }

    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $DracuaBin
    $psi.UseShellExecute = $false
    $psi.RedirectStandardInput = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    $psi.Arguments = Format-Win32Argv -Arguments ($argsList.ToArray())

    $proc = New-Object System.Diagnostics.Process
    $proc.StartInfo = $psi
    [void]$proc.Start()
    $proc.StandardInput.WriteLine($HumanAuthValue)
    $proc.StandardInput.Close()
    $script:OwnedProcesses.Add($proc)

    # Wait on daemon readiness state with a monotonic deadline (no fixed blind sleep).
    $deadline = [System.Diagnostics.Stopwatch]::StartNew()
    while ($deadline.ElapsedMilliseconds -lt 5000) {
        if ($proc.HasExited) {
            throw "dracua daemon exited prematurely (exit $($proc.ExitCode)): $($proc.StandardError.ReadToEnd())"
        }
        $probe = Invoke-Dracua -Arguments @("ps", "--socket", $SocketPath, "--json")
        if ($probe.ExitCode -eq 0 -or (Test-Path -LiteralPath $SocketPath)) {
            return $proc
        }
        Start-Sleep -Milliseconds 50
    }
    throw "Timed out waiting for local Windows daemon transport at $SocketPath (live Windows local daemon IPC transport is Not implemented on Blood 0.0.26)"
}

function Stop-ManagedDaemon {
    param(
        [System.Diagnostics.Process]$DaemonProc,
        [string]$SocketPath,
        [string]$HumanSocketPath,
        [string]$HumanAuthValue
    )
    if ($null -eq $DaemonProc) { return }
    if (-not $DaemonProc.HasExited) {
        [void](Invoke-Dracua -Arguments @(
            "daemon", "stop",
            "--socket", $SocketPath,
            "--human-socket", $HumanSocketPath,
            "--human-token-stdin"
        ) -StdinText ($HumanAuthValue + "`n"))
        if (-not $DaemonProc.WaitForExit(3000)) {
            $DaemonProc.Kill()
            [void]$DaemonProc.WaitForExit(2000)
        }
    }
}

function ConvertFrom-JsonArray {
    param([string]$Json)
    if ([string]::IsNullOrWhiteSpace($Json)) {
        return ,@()
    }
    # Assign ConvertFrom-Json to a variable before wrapping so Windows PowerShell 5.1 does not
    # turn an empty JSON array `[]` into a 1-element array, while PowerShell 7+ single-element
    # unrolling is normalized cleanly with `@(...)`.
    $parsed = $Json | ConvertFrom-Json
    if ($null -eq $parsed) {
        return ,@()
    }
    if ($parsed -is [System.Array]) {
        return ,$parsed
    }
    return ,@($parsed)
}

function Find-FixtureWindow {
    param(
        [string]$SocketPath,
        [string]$SessionLabel,
        [int]$TargetPid
    )
    $winRes = Invoke-Dracua -Arguments @(
        "windows", "--socket", $SocketPath,
        "--session", $SessionLabel,
        "--pid", "$TargetPid",
        "--json"
    )
    if ($winRes.ExitCode -ne 0) {
        return [PSCustomObject]@{
            Ok       = $false
            ExitCode = $winRes.ExitCode
            StdOut   = $winRes.StdOut
            StdErr   = $winRes.StdErr
            Window   = $null
        }
    }
    try {
        $wins = ConvertFrom-JsonArray -Json $winRes.StdOut
    } catch {
        return [PSCustomObject]@{
            Ok       = $false
            ExitCode = 0
            StdOut   = $winRes.StdOut
            StdErr   = "invalid JSON from windows --pid: $($_.Exception.Message)"
            Window   = $null
        }
    }
    if ($wins.Count -eq 0) {
        return [PSCustomObject]@{
            Ok       = $false
            ExitCode = 0
            StdOut   = $winRes.StdOut
            StdErr   = "no allowlisted window returned for PID $TargetPid"
            Window   = $null
        }
    }
    return [PSCustomObject]@{
        Ok       = $true
        ExitCode = 0
        StdOut   = $winRes.StdOut
        StdErr   = $winRes.StdErr
        Window   = $wins[0]
    }
}

function Test-StructuredRefusal {
    param(
        [Parameter(Mandatory = $true)]
        [PSCustomObject]$Result,
        [Parameter(Mandatory = $true)]
        [ValidateNotNullOrEmpty()]
        [string[]]$AllowedCodes
    )
    # Exit code 1 is a CLI usage or parse error and MUST NEVER count as a valid refusal.
    if ($Result.ExitCode -eq 1) {
        return [PSCustomObject]@{ IsRefusal = $false; RefusalCode = ""; Reason = "CLI usage/parse error (exit 1): $($Result.StdErr)" }
    }
    # dracua CLI exits 2 for every structured refusal (ErrorEnvelope or ActionResponse refused).
    if ($Result.ExitCode -ne 2) {
        return [PSCustomObject]@{ IsRefusal = $false; RefusalCode = ""; Reason = "expected refusal exit 2, got exit=$($Result.ExitCode) out=$($Result.StdOut) err=$($Result.StdErr)" }
    }
    if ([string]::IsNullOrWhiteSpace($Result.StdOut)) {
        return [PSCustomObject]@{ IsRefusal = $false; RefusalCode = ""; Reason = "empty JSON stdout (exit=$($Result.ExitCode) err=$($Result.StdErr))" }
    }
    try {
        $parsed = $Result.StdOut | ConvertFrom-Json
    } catch {
        return [PSCustomObject]@{ IsRefusal = $false; RefusalCode = ""; Reason = "non-JSON stdout (exit=$($Result.ExitCode)): $($Result.StdOut)" }
    }
    if ($null -eq $parsed -or -not ($parsed -is [PSCustomObject])) {
        return [PSCustomObject]@{ IsRefusal = $false; RefusalCode = ""; Reason = "non-object JSON refusal (exit=$($Result.ExitCode)): $($Result.StdOut)" }
    }
    $expectedList = $AllowedCodes -join ", "
    if ($null -ne $parsed.PSObject.Properties["outcome"]) {
        $outcome = if ($null -ne $parsed.outcome) { [string]$parsed.outcome } else { "" }
        $refCode = if ($null -ne $parsed.PSObject.Properties["refusal_code"] -and $null -ne $parsed.refusal_code) { [string]$parsed.refusal_code } else { "" }
        if ($outcome -cne "refused") {
            return [PSCustomObject]@{ IsRefusal = $false; RefusalCode = $refCode; Reason = "expected outcome=refused, got outcome=$outcome refusal_code=$refCode" }
        }
        if ([string]::IsNullOrWhiteSpace($refCode)) {
            return [PSCustomObject]@{ IsRefusal = $false; RefusalCode = ""; Reason = "outcome=refused missing required refusal_code (expected: $expectedList)" }
        }
        if ($AllowedCodes -ccontains $refCode) {
            return [PSCustomObject]@{ IsRefusal = $true; RefusalCode = $refCode; Reason = "outcome=refused refusal_code=$refCode" }
        }
        return [PSCustomObject]@{ IsRefusal = $false; RefusalCode = $refCode; Reason = "unexpected refusal_code=$refCode (expected: $expectedList)" }
    }
    $envCode = if ($null -ne $parsed.PSObject.Properties["code"] -and $null -ne $parsed.code) { [string]$parsed.code } else { "" }
    if ([string]::IsNullOrWhiteSpace($envCode)) {
        return [PSCustomObject]@{ IsRefusal = $false; RefusalCode = ""; Reason = "error envelope missing required code (expected: $expectedList)" }
    }
    if ($AllowedCodes -ccontains $envCode) {
        return [PSCustomObject]@{ IsRefusal = $true; RefusalCode = $envCode; Reason = "code=$envCode" }
    }
    return [PSCustomObject]@{ IsRefusal = $false; RefusalCode = $envCode; Reason = "unexpected error code=$envCode (expected: $expectedList)" }
}

function Start-DisposableWin32Fixture {
    param([string]$Title)
    $code = @"
Add-Type -AssemblyName System.Windows.Forms
`$form = New-Object System.Windows.Forms.Form
`$form.Text = '$Title'
`$form.Width = 420
`$form.Height = 220
`$form.StartPosition = 'Manual'
`$form.Location = New-Object System.Drawing.Point(80, 80)
`$box = New-Object System.Windows.Forms.TextBox
`$box.Name = 'DracuaTier2Edit'
`$box.AccessibleName = 'Tier2 Input'
`$box.Location = New-Object System.Drawing.Point(20, 20)
`$box.Width = 340
`$btn = New-Object System.Windows.Forms.Button
`$btn.Name = 'DracuaTier2Button'
`$btn.Text = 'Apply'
`$btn.Location = New-Object System.Drawing.Point(20, 60)
`$status = New-Object System.Windows.Forms.Label
`$status.Name = 'DracuaTier2Status'
`$status.Text = 'Idle'
`$status.Location = New-Object System.Drawing.Point(20, 105)
`$status.Width = 340
`$btn.Add_Click({ `$status.Text = 'Applied:' + `$box.Text })
`$form.Controls.AddRange(@(`$box, `$btn, `$status))
[void][System.Windows.Forms.Application]::Run(`$form)
"@
    $encoded = [Convert]::ToBase64String([System.Text.Encoding]::Unicode.GetBytes($code))
    $proc = Start-Process -FilePath "powershell.exe" -ArgumentList @("-NoProfile", "-STA", "-EncodedCommand", $encoded) -PassThru
    $script:OwnedProcesses.Add($proc)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt 5000) {
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { return $proc }
        Start-Sleep -Milliseconds 50
    }
    throw "Disposable classic Win32 fixture window did not appear before deadline."
}

function Start-DisposableWpfFixture {
    param([string]$Title)
    $code = @"
Add-Type -AssemblyName PresentationFramework
`$win = New-Object System.Windows.Window
`$win.Title = '$Title'
`$win.Width = 360
`$win.Height = 180
`$win.Left = 540
`$win.Top = 80
`$btn = New-Object System.Windows.Controls.Button
`$btn.Content = 'WPF Target'
`$win.Content = `$btn
[void]`$win.ShowDialog()
"@
    $encoded = [Convert]::ToBase64String([System.Text.Encoding]::Unicode.GetBytes($code))
    $proc = Start-Process -FilePath "powershell.exe" -ArgumentList @("-NoProfile", "-STA", "-EncodedCommand", $encoded) -PassThru
    $script:OwnedProcesses.Add($proc)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt 5000) {
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { return $proc }
        Start-Sleep -Milliseconds 50
    }
    throw "Disposable WPF fixture window did not appear before deadline."
}

$runId = "{0}-{1}" -f $PID, ([DateTimeOffset]::UtcNow.ToUnixTimeSeconds())
$runDir = Join-Path (Join-Path $env:LOCALAPPDATA "dracua") "run"
New-Item -ItemType Directory -Path $runDir -Force | Out-Null
$mainSocket = Join-Path $runDir ("tier2-{0}.sock" -f $runId)
$humanSocket = Join-Path $runDir ("tier2-{0}-human.sock" -f $runId)
$strictSocket = Join-Path $runDir ("tier2-strict-{0}.sock" -f $runId)
$strictHumanSocket = Join-Path $runDir ("tier2-strict-{0}-human.sock" -f $runId)
$humanAuth = New-RandomHex -ByteCount 32
$daemonProc = $null
$strictDaemonProc = $null
$win32Proc = $null
$wpfProc = $null

try {
    Write-Host "=== Dracua Windows 11 Tier 2 Verification ($runId) ==="
    Write-Host "NOTE (Untested on Windows 11): Live Windows local daemon transport (Named Pipe or"
    Write-Host "      ACL-protected AF_UNIX) is Not implemented on Blood 0.0.26; this harness is ready"
    Write-Host "      once Windows transport and CLI capture --window-id support land."

    # 0. Doctor sanity check (ABI v1, zero prompts).
    $doc = Invoke-Dracua -Arguments @("doctor", "--json")
    $docAbiOk = $false
    if ($doc.ExitCode -eq 0 -and -not [string]::IsNullOrWhiteSpace($doc.StdOut)) {
        try {
            $docJson = $doc.StdOut | ConvertFrom-Json
            if ($null -ne $docJson -and $null -ne $docJson.PSObject.Properties["abi_version"] -and [int]$docJson.abi_version -eq 1) {
                $docAbiOk = $true
            }
        } catch {
            $docAbiOk = $false
        }
    }
    if ($docAbiOk) {
        Record-Result -Name "doctor" -Status "PASS" -Detail "dracua doctor --json reported Windows ABI v1"
    } else {
        Record-Result -Name "doctor" -Status "FAIL" -Detail "exit=$($doc.ExitCode) out=$($doc.StdOut) err=$($doc.StdErr)"
    }

    # Resolve the full executable path for powershell.exe so both basename and QueryFullProcessImageNameW
    # bundle IDs match the session allowlist deterministically for Win32, WPF, and elevated UIPI checks.
    $psExeCmd = Get-Command "powershell.exe" -ErrorAction SilentlyContinue
    $psExePath = if ($null -ne $psExeCmd -and $null -ne $psExeCmd.PSObject.Properties["Source"] -and -not [string]::IsNullOrWhiteSpace([string]$psExeCmd.Source)) { [string]$psExeCmd.Source } else { "" }
    $allowApps = @("powershell.exe", "chrome.exe", "msedge.exe")
    if (-not [string]::IsNullOrWhiteSpace($psExePath) -and ($allowApps -notcontains $psExePath)) {
        $allowApps = @($psExePath) + $allowApps
    }
    $allowAppsArg = $allowApps -join ","

    # 1a. Default zero-friction `dracua start` alongside operator auth (`--human-socket`).
    $daemonProc = Start-ManagedDaemon -SocketPath $mainSocket -HumanSocketPath $humanSocket -HumanAuthValue $humanAuth
    $startRes = Invoke-Dracua -Arguments @(
        "start", "--socket", $mainSocket,
        "--label", "win-tier2",
        "--allow", $allowAppsArg,
        "--json"
    )
    if ($startRes.ExitCode -ne 0) {
        Record-Result -Name "zero-friction-start" -Status "FAIL" -Detail "exit=$($startRes.ExitCode) err=$($startRes.StdErr)"
        throw "Default dracua start failed; cannot proceed with live session checks."
    }
    $startJson = $startRes.StdOut | ConvertFrom-Json
    $callerAuth = if ($null -ne $startJson -and $null -ne $startJson.PSObject.Properties["caller_token"]) { [string]$startJson.caller_token } else { "" }
    if ([string]::IsNullOrWhiteSpace($callerAuth)) {
        Record-Result -Name "zero-friction-start" -Status "FAIL" -Detail "missing session credential in start response"
        throw "Start response lacked session credential."
    }
    Record-Result -Name "zero-friction-start" -Status "PASS" -Detail "default same-user start succeeded with background_only enforced"

    # Unauthenticated shutdown on main socket must still be refused when operator auth is active.
    $unauthStop = Invoke-Dracua -Arguments @("daemon", "stop", "--socket", $mainSocket, "--json")
    $unauthCheck = Test-StructuredRefusal -Result $unauthStop -AllowedCodes @("unauthorized_caller")
    if ($unauthCheck.IsRefusal) {
        Record-Result -Name "operator-shutdown-wall" -Status "PASS" -Detail "unauthenticated main-socket shutdown refused ($($unauthCheck.Reason))"
    } else {
        Record-Result -Name "operator-shutdown-wall" -Status "FAIL" -Detail $unauthCheck.Reason
    }

    # 1b. Opt-in `--require-human-start` refuses main-socket `dracua start`.
    $strictDaemonProc = Start-ManagedDaemon -SocketPath $strictSocket -HumanSocketPath $strictHumanSocket -HumanAuthValue $humanAuth -RequireHumanStart
    $strictStart = Invoke-Dracua -Arguments @(
        "start", "--socket", $strictSocket,
        "--label", "win-strict",
        "--allow", $allowAppsArg,
        "--json"
    )
    $strictCheck = Test-StructuredRefusal -Result $strictStart -AllowedCodes @("unauthorized_caller")
    if ($strictCheck.IsRefusal) {
        Record-Result -Name "opt-in-require-human-start" -Status "PASS" -Detail "refused main-socket start ($($strictCheck.Reason))"
    } else {
        Record-Result -Name "opt-in-require-human-start" -Status "FAIL" -Detail $strictCheck.Reason
    }
    Stop-ManagedDaemon -DaemonProc $strictDaemonProc -SocketPath $strictSocket -HumanSocketPath $strictHumanSocket -HumanAuthValue $humanAuth
    $strictDaemonProc = $null

    # 2. Classic Win32 UIA snapshot and background action checks.
    $win32Title = "Dracua Win32 Tier2 $runId"
    $win32Proc = Start-DisposableWin32Fixture -Title $win32Title
    $env:DRACUA_TOKEN = $callerAuth

    $win32Lookup = Find-FixtureWindow -SocketPath $mainSocket -SessionLabel "win-tier2" -TargetPid $win32Proc.Id
    $win32AppId = $null
    $win32WinId = $null
    if (-not $win32Lookup.Ok) {
        Record-Result -Name "win32-uia-snapshot" -Status "FAIL" -Detail "windows --pid lookup failed: exit=$($win32Lookup.ExitCode) err=$($win32Lookup.StdErr)"
    } else {
        $win32AppId = [string]$win32Lookup.Window.app_bundle_id
        $win32WinId = [string]$win32Lookup.Window.window_id
        $inspectRes = Invoke-Dracua -Arguments @(
            "inspect", "--socket", $mainSocket,
            "--session", "win-tier2",
            "--app", $win32AppId,
            "--window-id", $win32WinId,
            "--elements",
            "--json"
        )
        if ($inspectRes.ExitCode -eq 0) {
            $view = $inspectRes.StdOut | ConvertFrom-Json
            $applyElem = $null
            if ($null -ne $view -and $null -ne $view.PSObject.Properties["elements"] -and $null -ne $view.elements) {
                $viewElements = if ($view.elements -is [System.Array]) { $view.elements } else { @($view.elements) }
                $applyMatches = @($viewElements | Where-Object {
                    ($null -ne $_.PSObject.Properties["title"] -and $_.title -match "Apply") -or
                    ($null -ne $_.PSObject.Properties["ax_identifier"] -and $_.ax_identifier -eq "DracuaTier2Button")
                })
                if ($applyMatches.Count -gt 0) {
                    $applyElem = $applyMatches[0]
                }
            }
            $hasViewId = $null -ne $view -and $null -ne $view.PSObject.Properties["view_id"] -and -not [string]::IsNullOrWhiteSpace([string]$view.view_id)
            $treeText = if ($null -ne $view -and $null -ne $view.PSObject.Properties["tree_text"] -and $null -ne $view.tree_text) { [string]$view.tree_text } else { "" }
            if ($hasViewId -and ($null -ne $applyElem -or ($treeText -match "Apply"))) {
                Record-Result -Name "win32-uia-snapshot" -Status "PASS" -Detail "view_id=$($view.view_id) captured classic Win32 controls (window_id=$win32WinId)"
                $stepJson = $null
                if ($null -ne $applyElem -and $null -ne $applyElem.PSObject.Properties["element_token"] -and -not [string]::IsNullOrWhiteSpace([string]$applyElem.element_token)) {
                    $stepObj = [ordered]@{
                        op            = "ax_press"
                        element_token = [string]$applyElem.element_token
                        view_id       = [string]$view.view_id
                    }
                    $stepJson = $stepObj | ConvertTo-Json -Compress
                } elseif ($null -ne $applyElem -and $null -ne $applyElem.PSObject.Properties["element_id"]) {
                    $stepObj = [ordered]@{
                        op         = "ax_press"
                        element_id = [int64]$applyElem.element_id
                        view_id    = [string]$view.view_id
                    }
                    $stepJson = $stepObj | ConvertTo-Json -Compress
                } else {
                    $applyMatch = [regex]::Match($treeText, '\[(\d+)\][^\r\n]*Apply')
                    if ($applyMatch.Success) {
                        $stepObj = [ordered]@{
                            op         = "ax_press"
                            element_id = [int64]$applyMatch.Groups[1].Value
                            view_id    = [string]$view.view_id
                        }
                        $stepJson = $stepObj | ConvertTo-Json -Compress
                    }
                }
                if ($null -ne $stepJson) {
                    $actRes = Invoke-Dracua -Arguments @(
                        "act", "--socket", $mainSocket,
                        "--session", "win-tier2",
                        $stepJson,
                        "--json"
                    )
                    $actConfirmed = $false
                    if ($actRes.ExitCode -eq 0 -and -not [string]::IsNullOrWhiteSpace($actRes.StdOut)) {
                        try {
                            $actJson = $actRes.StdOut | ConvertFrom-Json
                            $hasOutcome = $null -ne $actJson -and $null -ne $actJson.PSObject.Properties["outcome"] -and ([string]$actJson.outcome -ceq "confirmed")
                            $hasReceipt = $null -ne $actJson -and $null -ne $actJson.PSObject.Properties["delivery_receipt"] -and $null -ne $actJson.delivery_receipt -and $null -ne $actJson.delivery_receipt.PSObject.Properties["activation_detected"]
                            if ($hasOutcome -and $hasReceipt -and ($actJson.delivery_receipt.activation_detected -eq $false)) {
                                $actConfirmed = $true
                            }
                        } catch {
                            $actConfirmed = $false
                        }
                    }
                    if ($actConfirmed) {
                        Record-Result -Name "win32-uia-background-act" -Status "PASS" -Detail "background ax_press confirmed without focus steal"
                    } else {
                        Record-Result -Name "win32-uia-background-act" -Status "FAIL" -Detail "exit=$($actRes.ExitCode) out=$($actRes.StdOut) err=$($actRes.StdErr)"
                    }
                } else {
                    Record-Result -Name "win32-uia-background-act" -Status "FAIL" -Detail "could not locate Apply button in inspect elements or tree_text"
                }
            } else {
                Record-Result -Name "win32-uia-snapshot" -Status "FAIL" -Detail "snapshot missing expected Apply control: $($inspectRes.StdOut)"
            }
        } else {
            Record-Result -Name "win32-uia-snapshot" -Status "FAIL" -Detail "exit=$($inspectRes.ExitCode) err=$($inspectRes.StdErr)"
        }
    }

    # 3. WGC JPEG capture checks (target exact disposable window with --window-id).
    if ([string]::IsNullOrWhiteSpace($win32AppId) -or [string]::IsNullOrWhiteSpace($win32WinId)) {
        Record-Result -Name "wgc-jpeg-capture" -Status "FAIL" -Detail "skipped capture because win32 app_bundle_id or window_id was not discovered"
    } else {
        $capRes = Invoke-Dracua -Arguments @(
            "capture", "--socket", $mainSocket,
            "--session", "win-tier2",
            "--app", $win32AppId,
            "--window-id", $win32WinId,
            "--json"
        )
        if ($capRes.ExitCode -eq 0) {
            try {
                $cap = $capRes.StdOut | ConvertFrom-Json
                $hasCapId = $null -ne $cap -and $null -ne $cap.PSObject.Properties["capture_id"] -and -not [string]::IsNullOrWhiteSpace([string]$cap.capture_id)
                $hasDims = $null -ne $cap -and $null -ne $cap.PSObject.Properties["width"] -and $null -ne $cap.PSObject.Properties["height"] -and ([int]$cap.width -gt 0) -and ([int]$cap.height -gt 0)
                $hasHash = $null -ne $cap -and $null -ne $cap.PSObject.Properties["image_sha256"] -and -not [string]::IsNullOrWhiteSpace([string]$cap.image_sha256)
                $b64Len = if ($null -ne $cap -and $null -ne $cap.PSObject.Properties["data_base64"] -and $null -ne $cap.data_base64) { ([string]$cap.data_base64).Length } else { 0 }
                if ($hasCapId -and $hasDims -and $hasHash) {
                    $hashPrefix = ([string]$cap.image_sha256).Substring(0, [Math]::Min(12, ([string]$cap.image_sha256).Length))
                    Record-Result -Name "wgc-jpeg-capture" -Status "PASS" -Detail ("capture_id={0} window_id={1} {2}x{3} sha256={4} b64_len={5}" -f $cap.capture_id, $win32WinId, $cap.width, $cap.height, $hashPrefix, $b64Len)
                } else {
                    Record-Result -Name "wgc-jpeg-capture" -Status "FAIL" -Detail "incomplete capture metadata: $($capRes.StdOut)"
                }
            } catch {
                Record-Result -Name "wgc-jpeg-capture" -Status "FAIL" -Detail "invalid JSON from capture: $($_.Exception.Message)"
            }
        } else {
            Record-Result -Name "wgc-jpeg-capture" -Status "FAIL" -Detail "exit=$($capRes.ExitCode) err=$($capRes.StdErr)"
        }
    }

    # 4. PostMessageW refusal on WPF/XAML surface (background_only stays enforced).
    $wpfTitle = "Dracua WPF Tier2 $runId"
    $wpfProc = Start-DisposableWpfFixture -Title $wpfTitle
    $wpfLookup = Find-FixtureWindow -SocketPath $mainSocket -SessionLabel "win-tier2" -TargetPid $wpfProc.Id
    if (-not $wpfLookup.Ok) {
        Record-Result -Name "postmessage-xaml-wpf-refusal" -Status "FAIL" -Detail "WPF windows --pid lookup failed: exit=$($wpfLookup.ExitCode) err=$($wpfLookup.StdErr)"
    } else {
        $wpfAppId = [string]$wpfLookup.Window.app_bundle_id
        $wpfWinId = [string]$wpfLookup.Window.window_id
        $wpfInsp = Invoke-Dracua -Arguments @(
            "inspect", "--socket", $mainSocket,
            "--session", "win-tier2",
            "--app", $wpfAppId,
            "--window-id", $wpfWinId,
            "--elements",
            "--json"
        )
        if ($wpfInsp.ExitCode -eq 0) {
            $wpfView = $wpfInsp.StdOut | ConvertFrom-Json
            $bgClickObj = [ordered]@{
                op          = "click"
                x           = 100
                y           = 60
                coord_space = "window_logical"
                view_id     = [string]$wpfView.view_id
            }
            $bgClick = $bgClickObj | ConvertTo-Json -Compress
            $wpfAct = Invoke-Dracua -Arguments @(
                "act", "--socket", $mainSocket,
                "--session", "win-tier2",
                $bgClick,
                "--json"
            )
            $wpfRefusal = Test-StructuredRefusal -Result $wpfAct -AllowedCodes @(
                "background_unavailable",
                "background_only_violation"
            )
            if ($wpfRefusal.IsRefusal) {
                Record-Result -Name "postmessage-xaml-wpf-refusal" -Status "PASS" -Detail "background PostMessageW refused cleanly on WPF surface ($($wpfRefusal.Reason))"
            } else {
                Record-Result -Name "postmessage-xaml-wpf-refusal" -Status "FAIL" -Detail $wpfRefusal.Reason
            }
        } else {
            Record-Result -Name "postmessage-xaml-wpf-refusal" -Status "FAIL" -Detail "WPF inspect failed: exit=$($wpfInsp.ExitCode) err=$($wpfInsp.StdErr)"
        }
    }

    # 5a. Non-allowlisted app refusal (explicitly verified and kept separate from UIPI).
    $nonAllowRes = Invoke-Dracua -Arguments @(
        "inspect", "--socket", $mainSocket,
        "--session", "win-tier2",
        "--app", "cmd.exe",
        "--json"
    )
    $nonAllowCheck = Test-StructuredRefusal -Result $nonAllowRes -AllowedCodes @("app_not_allowlisted")
    if ($nonAllowCheck.IsRefusal) {
        Record-Result -Name "non-allowlisted-app-refusal" -Status "PASS" -Detail "non-allowlisted target refused cleanly ($($nonAllowCheck.Reason))"
    } else {
        Record-Result -Name "non-allowlisted-app-refusal" -Status "FAIL" -Detail $nonAllowCheck.Reason
    }

    # 5b. UIPI elevated-window refusal against an allowlisted executable (interactive).
    if ($SkipElevated) {
        Record-Result -Name "uipi-elevated-refusal" -Status "SKIP" -Detail "skipped by -SkipElevated"
    } else {
        $uipiExpectedCodes = @(
            "integrity_level_mismatch",
            "permission_missing",
            "ax_not_authorized_for_target"
        )
        Write-Host ""
        Write-Host "UIPI check: open one elevated Administrator Windows PowerShell (powershell.exe) window (allowlisted in this session), enter its PID, or press Enter to skip:"
        $elevPidInput = Read-Host "Elevated powershell.exe PID"
        if ([string]::IsNullOrWhiteSpace($elevPidInput)) {
            Record-Result -Name "uipi-elevated-refusal" -Status "SKIP" -Detail "no elevated PID entered by operator"
        } else {
            $elevPid = $elevPidInput.Trim()
            $elevPidNum = 0
            if (-not [int]::TryParse($elevPid, [ref]$elevPidNum) -or $elevPidNum -le 0) {
                Record-Result -Name "uipi-elevated-refusal" -Status "FAIL" -Detail "invalid elevated PID '$elevPid'; expected a positive integer PID"
            } else {
                $elevWinsRes = Invoke-Dracua -Arguments @(
                    "windows", "--socket", $mainSocket,
                    "--session", "win-tier2",
                    "--pid", $elevPid,
                    "--json"
                )
                if ($elevWinsRes.ExitCode -eq 1) {
                    Record-Result -Name "uipi-elevated-refusal" -Status "FAIL" -Detail "CLI usage/parse error (exit 1): $($elevWinsRes.StdErr)"
                } elseif ($elevWinsRes.ExitCode -eq 0) {
                    try {
                        $elevWins = ConvertFrom-JsonArray -Json $elevWinsRes.StdOut
                    } catch {
                        $elevWins = $null
                        Record-Result -Name "uipi-elevated-refusal" -Status "FAIL" -Detail "invalid JSON from windows --pid: $($_.Exception.Message)"
                    }
                    if ($null -ne $elevWins) {
                        if ($elevWins.Count -eq 0) {
                            Record-Result -Name "uipi-elevated-refusal" -Status "FAIL" -Detail "windows --pid returned 0 allowlisted windows for elevated PID $elevPid; target an allowlisted elevated powershell.exe window so UIPI refusal is verified instead of masked by allowlist filtering"
                        } else {
                            $ew = $elevWins[0]
                            $elevInsp = Invoke-Dracua -Arguments @(
                                "inspect", "--socket", $mainSocket,
                                "--session", "win-tier2",
                                "--app", [string]$ew.app_bundle_id,
                                "--window-id", [string]$ew.window_id,
                                "--json"
                            )
                            $elevCheck = Test-StructuredRefusal -Result $elevInsp -AllowedCodes $uipiExpectedCodes
                            if ($elevCheck.IsRefusal) {
                                Record-Result -Name "uipi-elevated-refusal" -Status "PASS" -Detail "Medium-integrity daemon failed closed against allowlisted elevated PID $elevPid ($($elevCheck.Reason))"
                            } elseif ($elevCheck.RefusalCode -ceq "app_not_allowlisted") {
                                Record-Result -Name "uipi-elevated-refusal" -Status "FAIL" -Detail "elevated PID $elevPid returned app_not_allowlisted instead of a UIPI integrity/permission refusal; use an allowlisted elevated powershell.exe window"
                            } else {
                                Record-Result -Name "uipi-elevated-refusal" -Status "FAIL" -Detail $elevCheck.Reason
                            }
                        }
                    }
                } else {
                    $elevWinCheck = Test-StructuredRefusal -Result $elevWinsRes -AllowedCodes $uipiExpectedCodes
                    if ($elevWinCheck.IsRefusal) {
                        Record-Result -Name "uipi-elevated-refusal" -Status "PASS" -Detail "Medium-integrity daemon refused allowlisted elevated PID $elevPid ($($elevWinCheck.Reason))"
                    } elseif ($elevWinCheck.RefusalCode -ceq "app_not_allowlisted") {
                        Record-Result -Name "uipi-elevated-refusal" -Status "FAIL" -Detail "elevated PID $elevPid returned app_not_allowlisted instead of a UIPI integrity/permission refusal; use an allowlisted elevated powershell.exe window"
                    } else {
                        Record-Result -Name "uipi-elevated-refusal" -Status "FAIL" -Detail $elevWinCheck.Reason
                    }
                }
            }
        }
    }

    # 6. Five-cycle isolated Chrome/Edge CDP churn via stdio MCP `browser` tool.
    $beforeJobs = @(Get-ChildItem -Path $env:TEMP -Directory -Filter "dracua-cdp-job-*" -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName)
    $cyclesOk = 0
    for ($cycle = 1; $cycle -le $BrowserCycles; $cycle++) {
        $mcpLines = @(
            '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"win-tier2","version":"1"}}}'
            '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"browser","arguments":{"session_label":"win-tier2","action":"open","profile_strategy":"isolated_new","url":"about:blank"}}}'
            '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"browser","arguments":{"session_label":"win-tier2","action":"dom_snapshot"}}}'
            '{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"browser","arguments":{"session_label":"win-tier2","action":"close"}}}'
        ) -join "`n"
        $mcpRes = Invoke-Dracua -Arguments @(
            "mcp", "--socket", $mainSocket,
            "--session", "win-tier2"
        ) -StdinText ($mcpLines + "`n")
        $cyclePassed = $false
        if ($mcpRes.ExitCode -eq 0 -and -not [string]::IsNullOrWhiteSpace($mcpRes.StdOut)) {
            try {
                $rpcLines = @($mcpRes.StdOut -split '\r?\n' | Where-Object { -not [string]::IsNullOrWhiteSpace($_) })
                $seenIds = @{}
                $hadRpcError = $false
                foreach ($line in $rpcLines) {
                    $msg = $line | ConvertFrom-Json
                    if ($null -eq $msg) {
                        $hadRpcError = $true
                        break
                    }
                    if ($null -ne $msg.PSObject.Properties["error"] -and $null -ne $msg.error) {
                        $hadRpcError = $true
                        break
                    }
                    if ($null -ne $msg.PSObject.Properties["result"] -and $null -ne $msg.result -and $null -ne $msg.result.PSObject.Properties["isError"] -and $msg.result.isError -eq $true) {
                        $hadRpcError = $true
                        break
                    }
                    if ($null -ne $msg.PSObject.Properties["id"] -and $null -ne $msg.id) {
                        $seenIds[[string]$msg.id] = $true
                    }
                }
                if (-not $hadRpcError -and $seenIds.ContainsKey("1") -and $seenIds.ContainsKey("2") -and $seenIds.ContainsKey("3") -and $seenIds.ContainsKey("4")) {
                    $cyclePassed = $true
                }
            } catch {
                $cyclePassed = $false
            }
        }
        if ($cyclePassed) {
            $cyclesOk++
        } else {
            Write-Host ("  cycle {0} failed: exit={1} out={2} err={3}" -f $cycle, $mcpRes.ExitCode, $mcpRes.StdOut, $mcpRes.StdErr)
        }
    }
    $afterJobs = @(Get-ChildItem -Path $env:TEMP -Directory -Filter "dracua-cdp-job-*" -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName)
    $leakedJobs = @($afterJobs | Where-Object { $beforeJobs -notcontains $_ })
    if ($cyclesOk -eq $BrowserCycles -and $leakedJobs.Count -eq 0) {
        Record-Result -Name "isolated-browser-cdp-churn" -Status "PASS" -Detail ("{0}/{1} isolated CDP cycles passed with 0 leaked job roots" -f $cyclesOk, $BrowserCycles)
    } else {
        Record-Result -Name "isolated-browser-cdp-churn" -Status "FAIL" -Detail ("{0}/{1} cycles passed; leaked_job_roots={2}" -f $cyclesOk, $BrowserCycles, $leakedJobs.Count)
    }
}
finally {
    Remove-Item Env:DRACUA_TOKEN -ErrorAction SilentlyContinue
    Stop-ManagedDaemon -DaemonProc $strictDaemonProc -SocketPath $strictSocket -HumanSocketPath $strictHumanSocket -HumanAuthValue $humanAuth
    Stop-ManagedDaemon -DaemonProc $daemonProc -SocketPath $mainSocket -HumanSocketPath $humanSocket -HumanAuthValue $humanAuth
    foreach ($p in $script:OwnedProcesses) {
        try {
            if ($null -ne $p -and -not $p.HasExited) {
                $p.Kill()
                [void]$p.WaitForExit(2000)
            }
        } catch {
            # Best-effort cleanup of script-owned processes only.
        }
    }
}

Write-Host ""
Write-Host ("SUMMARY: PASS={0} FAIL={1} SKIP={2}" -f $script:Passed, $script:Failed, $script:Skipped)
if ($script:Failed -gt 0) {
    exit 1
}
exit 0
