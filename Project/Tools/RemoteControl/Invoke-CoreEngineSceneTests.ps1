#Requires -Version 7.0
<#
.SYNOPSIS
    Opens each scene of a project in the editor, plays it, takes a picture and collects the results.

.DESCRIPTION
    For every scene: scene.open -> play -> wait -Frames frames (and for Test::Done() when the scene
    uses Test::) -> capture game -> stop. Warnings, errors and the "Script/Test" log lines are collected.

    Verdict per scene:
        fail  Test::Fail / Test::Check(false), an error or critical log, the scene did not open,
              or the scene used Test:: but never called Test::Done().
        pass  Test::Done() was called and nothing failed.
        ran   The scene does not use Test:: and no error was logged.

    Writes <Out>/report.html, <Out>/results.json, <Out>/logs.txt and <Out>/shots/*.png.
    The exit code is the number of failed scenes.

    If the editor is not open with the project, it is started with -Exe (the editor window does not
    come to the front) and closed at the end. An editor that was already open is left open.

.EXAMPLE
    ./Invoke-CoreEngineSceneTests.ps1 -Project C:\CoreEngine\Projects\EngineTests
    ./Invoke-CoreEngineSceneTests.ps1 -Project C:\CoreEngine\Projects\EngineTests -Scenes UI_Mask, UI_Layout -Frames 300
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string]$Project,
    # Scene names. All scenes of the project when omitted.
    [string[]]$Scenes,
    # Frames to play each scene before taking the picture.
    [int]$Frames = 180,
    # Seconds to wait for Test::Done() after -Frames frames when the scene uses Test::.
    [int]$DoneTimeoutSec = 60,
    # Output folder. <Project>/Application/Saved/SceneTests/<time> when omitted.
    [string]$Out,
    # Editor to start when it is not open. The Development build of this repository when omitted.
    [string]$Exe
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'CoreEngineRemote.ps1')

$Project = (Resolve-Path -LiteralPath $Project).Path
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not $Exe) {
    $Exe = Join-Path $repoRoot 'generated\CoreEngine\outputs\Development\CoreEngine.exe'
}
$startedAt = Get-Date
if (-not $Out) {
    $Out = Join-Path $Project ('Application\Saved\SceneTests\' + $startedAt.ToString('yyyyMMdd-HHmmss'))
}
$shotDir = Join-Path $Out 'shots'
New-Item -ItemType Directory -Force $shotDir | Out-Null
$logFile = Join-Path $Out 'logs.txt'
$testCategory = 'Script/Test'

function Test-EditorListening([string]$projectDir) {
    $infoPath = Join-Path $projectDir 'Intermediate\RemoteControl.json'
    if (-not (Test-Path -LiteralPath $infoPath)) { return $false }
    try {
        $info = Get-Content -LiteralPath $infoPath -Raw -Encoding utf8 | ConvertFrom-Json
        return $null -ne (Get-Process -Id ([int]$info.pid) -ErrorAction SilentlyContinue)
    } catch {
        return $false
    }
}

# ---------------------------------------------------------------- connect (start the editor if needed)
$process = $null
if (-not (Test-EditorListening $Project)) {
    if (-not (Test-Path -LiteralPath $Exe)) {
        throw "The editor is not open with $Project and the exe was not found: $Exe"
    }
    # Started through WMI so the new window does not take the foreground.
    # --default-window: opens maximized on the primary monitor and leaves the saved window state alone.
    $commandLine = "`"$Exe`" --project `"$Project`" --default-window"
    $created = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{
        CommandLine = $commandLine; CurrentDirectory = (Join-Path $repoRoot 'Project')
    }
    if ($created.ReturnValue -ne 0) { throw "Could not start the editor ($($created.ReturnValue))." }
    $process = Get-Process -Id ([int]$created.ProcessId)
    $null = $process.Handle
    Write-Host "Started the editor (pid $($process.Id))."
}

$e = Connect-CoreEngine -Project $Project -LogFile $logFile -ConnectTimeoutSec 600
try {
    $null = Invoke-CoreEngine $e log.subscribe @{ level = 'info' }
    $null = Invoke-CoreEngine $e wait.scene @{ timeoutSec = 600 } -TimeoutSec 660
    $hello = Invoke-CoreEngine $e hello
    if ($hello.unsaved) {
        throw 'The open scene has unsaved changes. Save or discard them in the editor first.'
    }
    if ($hello.state -ne 'editing') {
        $null = Invoke-CoreEngine $e stop
    }
    if (-not $Scenes) {
        $Scenes = @((Invoke-CoreEngine $e scene.list).scenes)
    }

    $results = [System.Collections.Generic.List[object]]::new()
    $index = 0
    foreach ($scene in $Scenes) {
        $index++
        Write-Host ("[{0}/{1}] {2}" -f $index, $Scenes.Count, $scene)
        $sw = [Diagnostics.Stopwatch]::StartNew()
        $firstLog = $e.Logs.Count
        $startIndex = if ($firstLog -gt 0) { [uint64]$e.Logs[$firstLog - 1].index + 1 } else { 0 }
        $result = [ordered]@{ scene = $scene; verdict = 'ran'; reason = ''; seconds = 0.0; image = $null; logs = @() }
        try {
            $null = Invoke-CoreEngine $e scene.open @{ name = $scene } -TimeoutSec 600
            $null = Invoke-CoreEngine $e play
            $null = Invoke-CoreEngine $e wait.frames @{ count = $Frames } -TimeoutSec 600

            $testLogs = @($e.Logs | Select-Object -Skip $firstLog | Where-Object { $_.category -eq $testCategory })
            $done = @($testLogs | Where-Object { $_.text -eq 'DONE' }).Count -gt 0
            if ($testLogs.Count -gt 0 -and -not $done) {
                # wait.log matches text that contains DONE, so skip PASS / FAIL lines that happen to contain it.
                $doneDeadline = (Get-Date).AddSeconds($DoneTimeoutSec)
                $after = $startIndex
                while ((Get-Date) -lt $doneDeadline) {
                    $left = [Math]::Max(1, [int][Math]::Ceiling(($doneDeadline - (Get-Date)).TotalSeconds))
                    try {
                        $hit = Invoke-CoreEngine $e wait.log @{ contains = 'DONE'; category = $testCategory; after = $after; timeoutSec = $left } -TimeoutSec ($left + 30)
                    } catch {
                        break  # Judged below from the collected logs.
                    }
                    if ($hit.text -eq 'DONE') {
                        break
                    }
                    $after = [uint64]$hit.index + 1
                }
            }

            $imageName = ('{0:d3}-{1}.png' -f $index, ($scene -replace '[^\w\-]', '_'))
            $null = Invoke-CoreEngine $e capture @{ target = 'game'; path = (Join-Path $shotDir $imageName) }
            $result.image = "shots/$imageName"
            $null = Invoke-CoreEngine $e stop
        } catch {
            $result.verdict = 'fail'
            $result.reason = "$_"
            try { $null = Invoke-CoreEngine $e stop } catch { }
        }

        $sceneLogs = @($e.Logs | Select-Object -Skip $firstLog)
        $kept = @($sceneLogs | Where-Object { $_.category -eq $testCategory -or $_.level -in @('warn', 'error', 'critical') })
        $result.logs = @($kept | ForEach-Object { [ordered]@{ level = $_.level; category = $_.category; text = $_.text } })
        $testLines = @($kept | Where-Object { $_.category -eq $testCategory })
        $failures = @($testLines | Where-Object { $_.text -like 'FAIL:*' })
        $errors = @($kept | Where-Object { $_.level -in @('error', 'critical') })
        $done = @($testLines | Where-Object { $_.text -eq 'DONE' }).Count -gt 0

        if ($result.verdict -ne 'fail') {
            if ($failures.Count -gt 0) {
                $result.verdict = 'fail'; $result.reason = "Test::Fail x$($failures.Count)"
            } elseif ($errors.Count -gt 0) {
                $result.verdict = 'fail'; $result.reason = "error log x$($errors.Count)"
            } elseif ($testLines.Count -gt 0 -and -not $done) {
                $result.verdict = 'fail'; $result.reason = 'Test::Done() was not called'
            } elseif ($done) {
                $result.verdict = 'pass'
            }
        }
        $result.seconds = $sw.Elapsed.TotalSeconds
        $results.Add([pscustomobject]$result)
        Write-Host ("    {0} {1}" -f $result.verdict, $result.reason)
    }

    $data = [ordered]@{
        project       = $hello.project
        engineVersion = $hello.version
        build         = $hello.build
        startedAt     = $startedAt.ToString('yyyy-MM-dd HH:mm:ss')
        frames        = $Frames
        results       = $results
    }
    $json = $data | ConvertTo-Json -Depth 8
    Set-Content -LiteralPath (Join-Path $Out 'results.json') -Value $json -Encoding utf8NoBOM
    $template = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'SceneTestReport.html') -Raw -Encoding utf8
    $safeJson = $json -replace '</', '<\/'
    $html = $template.Replace('/*SCENE_TEST_DATA*/null', $safeJson)
    Set-Content -LiteralPath (Join-Path $Out 'report.html') -Value $html -Encoding utf8NoBOM

    $failed = @($results | Where-Object { $_.verdict -eq 'fail' }).Count
    Write-Host ("pass {0} / fail {1} / ran {2} -> {3}" -f @($results | Where-Object { $_.verdict -eq 'pass' }).Count, $failed,
        @($results | Where-Object { $_.verdict -eq 'ran' }).Count, (Join-Path $Out 'report.html'))

    if ($process) {
        $null = Invoke-CoreEngine $e quit
    }
} finally {
    Disconnect-CoreEngine $e
}
if ($process -and -not $process.WaitForExit(120000)) {
    Write-Warning 'The editor did not close within 2 minutes.'
}
exit $failed
