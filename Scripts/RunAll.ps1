<#
.SYNOPSIS
    Runs the whole sim check in one go and logs everything to Saved/SimRuns:
    automation tests, the -Mode=Report tuning report, and the verbose fight logs.

.DESCRIPTION
    Every step writes its own log next to the report, and RunAll_summary.md lists each step's
    result, how long it took, the test pass/fail counts and any failing tests with their errors.
    To add a check, add an entry to $Steps below; nothing else needs to change.

.EXAMPLE
    .\Scripts\RunAll.ps1                 # tests, report, fight logs
    .\Scripts\RunAll.ps1 -Build          # compile the editor target first
    .\Scripts\RunAll.ps1 -Only Tests     # one step (or several: -Only Tests,Report)
    .\Scripts\RunAll.ps1 -Runs 50        # quicker report
#>
param(
    [switch]$Build,
    [string[]]$Only = @(),
    [int]$Runs = 200,
    [int]$Seed = 1,
    [string]$EngineDir = "D:\Program Files\Epic Games\UE_5.7\Engine"
)

# Continue, not Stop: native tools write progress to stderr, which Stop would turn into a terminating error.
$ErrorActionPreference = "Continue"
# Through RunAll.bat, "-Only Tests,Report" arrives as one string.
$Only = @($Only | ForEach-Object { $_ -split "," } | Where-Object { $_ -ne "" })
$ProjectDir = Split-Path -Parent $PSScriptRoot
$Project = Join-Path $ProjectDir "Adventuring.uproject"
$OutDir = Join-Path $ProjectDir "Saved\SimRuns"
$Editor = Join-Path $EngineDir "Binaries\Win64\UnrealEditor-Cmd.exe"
$BuildBat = Join-Path $EngineDir "Build\BatchFiles\Build.bat"
$Common = "-unattended -nopause -nosplash -nullrhi -stdout"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# ---- The steps. Add new checks here. ----
# Name: shown in the summary and used with -Only. Log: file in Saved/SimRuns.
# Args: UnrealEditor-Cmd arguments, written exactly as they'd be typed (the project, the common flags and
# -abslog are added for you).
$Steps = @(
    @{ Name = "Tests";        Log = "tests.log";
       Args = '-ExecCmds="Automation RunTests Adventuring; Quit"' },
    @{ Name = "Report";       Log = "report.log";
       Args = "-run=CombatSim -Mode=Report -Runs=$Runs -Seed=$Seed" },
    @{ Name = "FightAmbush";  Log = "fight_l1.log";
       Args = "-run=CombatSim -Mode=Run -Scenario=bandit_ambush_l1 -Party=A -Runs=1 -Seed=1 -Verbose" },
    @{ Name = "FightCaptain"; Log = "fight_captain6.log";
       Args = "-run=CombatSim -Mode=Run -Scenario=bandit_captain_l1 -Party=B -Runs=1 -Seed=6 -Verbose" }
)

$Results = New-Object System.Collections.Generic.List[object]

function Invoke-Step([string]$Name, [string]$LogPath, [string]$Exe, [string]$Arguments) {
    if (Test-Path $LogPath) { Remove-Item $LogPath -Force }   # keeps UE from piling up -backup- copies
    Write-Host "==> $Name" -ForegroundColor Cyan
    $Timer = [System.Diagnostics.Stopwatch]::StartNew()
    # One argument string, so quoted values such as -ExecCmds="..." reach the engine exactly as written.
    $Process = Start-Process -FilePath $Exe -ArgumentList $Arguments -NoNewWindow -Wait -PassThru
    $Code = $Process.ExitCode
    $Timer.Stop()
    $Results.Add([pscustomobject]@{ Name = $Name; Log = (Split-Path -Leaf $LogPath); ExitCode = $Code; Seconds = [math]::Round($Timer.Elapsed.TotalSeconds, 1) })
    Write-Host ("    exit {0}, {1:N1}s" -f $Code, $Timer.Elapsed.TotalSeconds)
}

if ($Build) {
    $BuildLog = Join-Path $OutDir "build.log"
    if (Test-Path $BuildLog) { Remove-Item $BuildLog -Force }
    Write-Host "==> Build" -ForegroundColor Cyan
    $Timer = [System.Diagnostics.Stopwatch]::StartNew()
    & $BuildBat AdventuringEditor Win64 Development "-Project=$Project" -WaitMutex 2>&1 | Tee-Object -FilePath $BuildLog | Out-Host
    $Code = $LASTEXITCODE
    $Timer.Stop()
    $Results.Add([pscustomobject]@{ Name = "Build"; Log = "build.log"; ExitCode = $Code; Seconds = [math]::Round($Timer.Elapsed.TotalSeconds, 1) })
    if ($Code -ne 0) { Write-Host "Build failed; skipping the rest. See Saved\SimRuns\build.log" -ForegroundColor Red }
}

$BuildFailed = $Results | Where-Object { $_.Name -eq "Build" -and $_.ExitCode -ne 0 }
if (-not $BuildFailed) {
    foreach ($Step in $Steps) {
        if ($Only.Count -gt 0 -and -not ($Only -contains $Step.Name)) { continue }
        $LogPath = Join-Path $OutDir $Step.Log
        $Arguments = "`"$Project`" $($Step.Args) $Common -abslog=`"$LogPath`""
        Invoke-Step $Step.Name $LogPath $Editor $Arguments
    }
}

# ---- Summary ----
$Lines = New-Object System.Collections.Generic.List[string]
$Lines.Add("# RunAll summary")
$Lines.Add("")
$Lines.Add("Run $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), report $Runs runs from seed $Seed.")
$Lines.Add("")
$Lines.Add("| Step | Log | Exit code | Seconds |")
$Lines.Add("| --- | --- | --- | --- |")
foreach ($R in $Results) { $Lines.Add("| $($R.Name) | $($R.Log) | $($R.ExitCode) | $($R.Seconds) |") }

$TestLog = Join-Path $OutDir "tests.log"
if (($Results | Where-Object { $_.Name -eq "Tests" }) -and (Test-Path $TestLog)) {
    $TestLines = Get-Content $TestLog
    $Outcomes = [ordered]@{}
    foreach ($L in $TestLines) {
        if ($L -match "Test '([^']+)' completed with result '([^']+)'") { $Outcomes[$Matches[1]] = $Matches[2] }
        elseif ($L -match "Result=\{([^}]+)\}\s+Name=\{[^}]*\}\s+Path=\{([^}]+)\}") { $Outcomes[$Matches[2]] = $Matches[1] }
    }
    $Passed = @($Outcomes.Keys | Where-Object { $Outcomes[$_] -match "^Succe" })
    $Failed = @($Outcomes.Keys | Where-Object { $Outcomes[$_] -notmatch "^Succe" })
    $Lines.Add("")
    $Lines.Add("## Tests")
    $Lines.Add("")
    $Lines.Add("$($Passed.Count) passed, $($Failed.Count) failed, $($Outcomes.Count) total.")
    if ($Outcomes.Count -eq 0) { $Lines.Add(""); $Lines.Add("No test results found in tests.log: the run may have failed to start (check the log).") }
    if ($Failed.Count -gt 0) {
        $Lines.Add("")
        foreach ($F in $Failed) { $Lines.Add("- $F ($($Outcomes[$F]))") }
        $Lines.Add("")
        $Lines.Add("Errors from tests.log:")
        $Lines.Add("")
        $Lines.Add('```')
        $TestLines | Where-Object { $_ -match "Error:|Expected .* but|LogAutomationController: Error" } | Select-Object -First 60 | ForEach-Object { $Lines.Add($_) }
        $Lines.Add('```')
    }
}

$ReportPath = Join-Path $OutDir ("report_seed{0}_x{1}.md" -f $Seed, $Runs)
if (($Results | Where-Object { $_.Name -eq "Report" }) -and (Test-Path $ReportPath)) {
    $Lines.Add("")
    $Lines.Add("## Report targets")
    $Lines.Add("")
    Get-Content $ReportPath | Select-Object -First 14 | Select-Object -Skip 4 | ForEach-Object { $Lines.Add($_) }
    $Lines.Add("")
    $Lines.Add("Full report: $(Split-Path -Leaf $ReportPath)")
}

$SummaryPath = Join-Path $OutDir "RunAll_summary.md"
Set-Content -Path $SummaryPath -Value $Lines -Encoding UTF8
Write-Host ""
Get-Content $SummaryPath | Out-Host
Write-Host ""
Write-Host "Summary written to $SummaryPath" -ForegroundColor Green
