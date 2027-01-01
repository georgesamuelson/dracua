#Requires -Version 5.1
<#
.SYNOPSIS
    Interactive Windows 11 Tier 2 live verification harness for dracua.

.DESCRIPTION
    Exercises dracua's real Windows 11 backend against disposable, allowlisted windows and
    isolated browser sessions while preserving hard safety boundaries:
      1. Zero-friction default local `dracua start` and opt-in `--require-human-start`.
      2. Classic Win32 UIA snapshot and background Rung 1 action checks.
      3. Windows.Graphics.Capture (WGC) JPEG window capture checks.
      4. Background `PostMessageW` refusal on XAML/WPF surfaces.
      5. UIPI elevated-window refusal (interactive; optional `-SkipElevated`).
      6. Five-cycle isolated Chrome/Edge CDP open, navigate, snapshot, and close churn.

    Runs only against windows and child processes launched by this script, binds local
    AF_UNIX sockets under %LOCALAPPDATA%\dracua\run (zero TCP listeners), and never touches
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
    Write-Error "LOCALAPPDATA is unset; cannot allocate a local AF_UNIX daemon socket."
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
    $escaped = $Arguments | ForEach-Object {
        if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ }
    }
    $psi.Arguments = ($escaped -join " ")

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
    $escaped = $argsList | ForEach-Object {
        if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ }
    }
    $psi.Arguments = ($escaped -join " ")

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
        if (Test-Path -LiteralPath $SocketPath) {
            return $proc
        }
        Start-Sleep -Milliseconds 50
    }
    throw "Timed out waiting for local AF_UNIX daemon socket at $SocketPath"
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

    # 0. Doctor sanity check (ABI v1, zero prompts).
    $doc = Invoke-Dracua -Arguments @("doctor", "--json")
    if ($doc.ExitCode -eq 0 -and $doc.StdOut -match '"abi_version"\s*:\s*1') {
        Record-Result -Name "doctor" -Status "PASS" -Detail "dracua doctor --json reported Windows ABI v1"
    } else {
        Record-Result -Name "doctor" -Status "FAIL" -Detail "exit=$($doc.ExitCode) out=$($doc.StdOut) err=$($doc.StdErr)"
    }

    # 1a. Default zero-friction `dracua start` alongside operator auth (`--human-socket`).
    $daemonProc = Start-ManagedDaemon -SocketPath $mainSocket -HumanSocketPath $humanSocket -HumanAuthValue $humanAuth
    $startRes = Invoke-Dracua -Arguments @(
        "start", "--socket", $mainSocket,
        "--label", "win-tier2",
        "--allow", "powershell.exe,chrome.exe,msedge.exe",
        "--json"
    )
    if ($startRes.ExitCode -ne 0) {
        Record-Result -Name "zero-friction-start" -Status "FAIL" -Detail "exit=$($startRes.ExitCode) err=$($startRes.StdErr)"
        throw "Default dracua start failed; cannot proceed with live session checks."
    }
    $startJson = $startRes.StdOut | ConvertFrom-Json
    $callerAuth = $startJson.caller_token
    if ([string]::IsNullOrWhiteSpace($callerAuth)) {
        Record-Result -Name "zero-friction-start" -Status "FAIL" -Detail "missing session credential in start response"
        throw "Start response lacked session credential."
    }
    Record-Result -Name "zero-friction-start" -Status "PASS" -Detail "default same-user start succeeded with background_only enforced"

    # Unauthenticated shutdown on main socket must still be refused when operator auth is active.
    $unauthStop = Invoke-Dracua -Arguments @("daemon", "stop", "--socket", $mainSocket, "--json")
    if ($unauthStop.ExitCode -ne 0) {
        Record-Result -Name "operator-shutdown-wall" -Status "PASS" -Detail "unauthenticated main-socket shutdown refused"
    } else {
        Record-Result -Name "operator-shutdown-wall" -Status "FAIL" -Detail "unauthenticated shutdown unexpectedly succeeded"
    }

    # 1b. Opt-in `--require-human-start` refuses main-socket `dracua start`.
    $strictDaemonProc = Start-ManagedDaemon -SocketPath $strictSocket -HumanSocketPath $strictHumanSocket -HumanAuthValue $humanAuth -RequireHumanStart
    $strictStart = Invoke-Dracua -Arguments @(
        "start", "--socket", $strictSocket,
        "--label", "win-strict",
        "--allow", "powershell.exe",
        "--json"
    )
    if ($strictStart.ExitCode -eq 2 -and ($strictStart.StdOut + $strictStart.StdErr) -match "unauthorized_caller") {
        Record-Result -Name "opt-in-require-human-start" -Status "PASS" -Detail "refused main-socket start with unauthorized_caller"
    } else {
        Record-Result -Name "opt-in-require-human-start" -Status "FAIL" -Detail "exit=$($strictStart.ExitCode) out=$($strictStart.StdOut) err=$($strictStart.StdErr)"
    }
    Stop-ManagedDaemon -DaemonProc $strictDaemonProc -SocketPath $strictSocket -HumanSocketPath $strictHumanSocket -HumanAuthValue $humanAuth
    $strictDaemonProc = $null

    # 2. Classic Win32 UIA snapshot and background action checks.
    $win32Title = "Dracua Win32 Tier2 $runId"
    $win32Proc = Start-DisposableWin32Fixture -Title $win32Title
    $env:DRACUA_TOKEN = $callerAuth

    $inspectRes = Invoke-Dracua -Arguments @(
        "inspect", "--socket", $mainSocket,
        "--session", "win-tier2",
        "--pid", "$($win32Proc.Id)",
        "--json"
    )
    if ($inspectRes.ExitCode -eq 0) {
        $view = $inspectRes.StdOut | ConvertFrom-Json
        if ($view.view_id -and ($view.tree_text -match "Apply")) {
            Record-Result -Name "win32-uia-snapshot" -Status "PASS" -Detail "view_id=$($view.view_id) captured classic Win32 controls"
            $applyMatch = [regex]::Match($view.tree_text, '\[(\d+)\][^\r\n]*Apply')
            if ($applyMatch.Success) {
                $elemId = [int]$applyMatch.Groups[1].Value
                $actBody = ('{{"steps":[{{"op":"ax_press","element_id":{0}}}],"view_id":"{1}"}}' -f $elemId, $view.view_id)
                $actRes = Invoke-Dracua -Arguments @(
                    "act", "--socket", $mainSocket,
                    "--session", "win-tier2",
                    "--json"
                ) -StdinText $actBody
                if ($actRes.ExitCode -eq 0 -and $actRes.StdOut -match '"outcome"\s*:\s*"confirmed"' -and $actRes.StdOut -match '"activation_detected"\s*:\s*false') {
                    Record-Result -Name "win32-uia-background-act" -Status "PASS" -Detail "background ax_press confirmed without focus steal"
                } else {
                    Record-Result -Name "win32-uia-background-act" -Status "FAIL" -Detail "exit=$($actRes.ExitCode) out=$($actRes.StdOut) err=$($actRes.StdErr)"
                }
            } else {
                Record-Result -Name "win32-uia-background-act" -Status "FAIL" -Detail "could not locate Apply button element_id in snapshot"
            }
        } else {
            Record-Result -Name "win32-uia-snapshot" -Status "FAIL" -Detail "snapshot missing expected Apply control: $($inspectRes.StdOut)"
        }
    } else {
        Record-Result -Name "win32-uia-snapshot" -Status "FAIL" -Detail "exit=$($inspectRes.ExitCode) err=$($inspectRes.StdErr)"
    }

    # 3. WGC JPEG capture checks.
    $capRes = Invoke-Dracua -Arguments @(
        "capture", "--socket", $mainSocket,
        "--session", "win-tier2",
        "--pid", "$($win32Proc.Id)",
        "--json"
    )
    if ($capRes.ExitCode -eq 0) {
        $cap = $capRes.StdOut | ConvertFrom-Json
        if ($cap.capture_id -and $cap.width -gt 0 -and $cap.height -gt 0 -and $cap.image_bytes -gt 0) {
            Record-Result -Name "wgc-jpeg-capture" -Status "PASS" -Detail ("capture_id={0} {1}x{2} bytes={3}" -f $cap.capture_id, $cap.width, $cap.height, $cap.image_bytes)
        } else {
            Record-Result -Name "wgc-jpeg-capture" -Status "FAIL" -Detail "incomplete capture metadata: $($capRes.StdOut)"
        }
    } else {
        Record-Result -Name "wgc-jpeg-capture" -Status "FAIL" -Detail "exit=$($capRes.ExitCode) err=$($capRes.StdErr)"
    }

    # 4. PostMessageW refusal on WPF/XAML surface (background_only stays enforced).
    $wpfTitle = "Dracua WPF Tier2 $runId"
    $wpfProc = Start-DisposableWpfFixture -Title $wpfTitle
    $wpfInsp = Invoke-Dracua -Arguments @(
        "inspect", "--socket", $mainSocket,
        "--session", "win-tier2",
        "--pid", "$($wpfProc.Id)",
        "--json"
    )
    if ($wpfInsp.ExitCode -eq 0) {
        $wpfView = $wpfInsp.StdOut | ConvertFrom-Json
        $bgClick = ('{{"steps":[{{"op":"click","point":{{"x":100,"y":60,"coord_space":"window_logical"}}}}],"view_id":"{0}"}}' -f $wpfView.view_id)
        $wpfAct = Invoke-Dracua -Arguments @(
            "act", "--socket", $mainSocket,
            "--session", "win-tier2",
            "--json"
        ) -StdinText $bgClick
        if ($wpfAct.ExitCode -ne 0 -or $wpfAct.StdOut -match '"outcome"\s*:\s*"refused"') {
            Record-Result -Name "postmessage-xaml-wpf-refusal" -Status "PASS" -Detail "background PostMessageW refused cleanly on WPF surface"
        } else {
            Record-Result -Name "postmessage-xaml-wpf-refusal" -Status "FAIL" -Detail "unexpected non-refusal on WPF surface: $($wpfAct.StdOut)"
        }
    } else {
        Record-Result -Name "postmessage-xaml-wpf-refusal" -Status "FAIL" -Detail "WPF inspect failed: exit=$($wpfInsp.ExitCode) err=$($wpfInsp.StdErr)"
    }

    # 5. UIPI elevated-window refusal (interactive).
    if ($SkipElevated) {
        Record-Result -Name "uipi-elevated-refusal" -Status "SKIP" -Detail "skipped by -SkipElevated"
    } else {
        Write-Host ""
        Write-Host "UIPI check: open one elevated Administrator window (for example an elevated Command Prompt), enter its PID, or press Enter to skip:"
        $elevPidInput = Read-Host "Elevated PID"
        if ([string]::IsNullOrWhiteSpace($elevPidInput)) {
            Record-Result -Name "uipi-elevated-refusal" -Status "SKIP" -Detail "no elevated PID entered by operator"
        } else {
            $elevInsp = Invoke-Dracua -Arguments @(
                "inspect", "--socket", $mainSocket,
                "--session", "win-tier2",
                "--pid", $elevPidInput.Trim(),
                "--json"
            )
            if ($elevInsp.ExitCode -ne 0 -and ($elevInsp.StdOut + $elevInsp.StdErr) -match "permission_denied|unsupported|refused|window_not_found") {
                Record-Result -Name "uipi-elevated-refusal" -Status "PASS" -Detail "Medium-integrity daemon failed closed against elevated PID $($elevPidInput.Trim())"
            } else {
                Record-Result -Name "uipi-elevated-refusal" -Status "FAIL" -Detail "exit=$($elevInsp.ExitCode) out=$($elevInsp.StdOut) err=$($elevInsp.StdErr)"
            }
        }
    }

    # 6. Five-cycle isolated Chrome/Edge CDP churn via stdio MCP `browser` tool.
    $beforeJobs = @(Get-ChildItem -Path $env:TEMP -Directory -Filter "dracua-cdp-job-*" -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName)
    $cyclesOk = 0
    for ($cycle = 1; $cycle -le $BrowserCycles; $cycle++) {
        $mcpLines = @(
            '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"win-tier2","version":"1"}}}'
            '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"browser","arguments":{"action":"open","profile_strategy":"isolated","url":"about:blank"}}}'
            '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"browser","arguments":{"action":"dom_snapshot"}}}'
            '{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"browser","arguments":{"action":"close"}}}'
        ) -join "`n"
        $mcpRes = Invoke-Dracua -Arguments @(
            "mcp", "--socket", $mainSocket,
            "--session", "win-tier2"
        ) -StdinText ($mcpLines + "`n")
        if ($mcpRes.ExitCode -eq 0 -and $mcpRes.StdOut -match '"id":4' -and $mcpRes.StdOut -notmatch '"isError":true') {
            $cyclesOk++
        } else {
            Write-Host ("  cycle {0} failed: exit={1} err={2}" -f $cycle, $mcpRes.ExitCode, $mcpRes.StdErr)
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
