<#
.SYNOPSIS
  Verifies a built VoiceChanger.exe on a Windows runner (no audio hardware needed).

  1. --version prints "VoiceChanger <ExpectedVersion>" (if given)
  2. --selftest exits 0 (offline: no window, no audio device)
  3. --engine-selftest exits 0 (device handling on simulated devices)
  4. --list-device-modes includes all three JUCE WASAPI modes
  5. --diagnostics (read-only probe, no stream) exits 0 and writes valid JSON.
     Smoke test only: no assertions on values (runners have no / odd audio devices).
  6. dumpbin /dependents shows no MSVC runtime DLLs (static CRT, /MT)

  Must run inside a VS developer environment (for dumpbin).
#>
param(
    [Parameter(Mandatory = $true)] [string] $Exe,
    [string] $ExpectedVersion = ""
)

$ErrorActionPreference = "Stop"
$Exe = (Resolve-Path $Exe).Path

function Invoke-Headless([string] $Arguments, [int] $TimeoutSeconds = 300) {
    # VoiceChanger.exe is a GUI-subsystem app; System.Diagnostics.Process gives
    # us a reliable exit code and captured stdout.
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    $psi.Arguments = $Arguments
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true

    $proc = [System.Diagnostics.Process]::Start($psi)
    $stdoutTask = $proc.StandardOutput.ReadToEndAsync()
    $stderrTask = $proc.StandardError.ReadToEndAsync()

    if (-not $proc.WaitForExit($TimeoutSeconds * 1000)) {
        $proc.Kill()
        throw "VoiceChanger.exe $Arguments timed out after $TimeoutSeconds s"
    }
    $proc.WaitForExit()

    return [pscustomobject]@{
        ExitCode = $proc.ExitCode
        Output   = $stdoutTask.Result + $stderrTask.Result
    }
}

function Fail([string] $Message, [string] $Output) {
    # Annotations survive when the job log can't be downloaded: the failing
    # checks plus the last lines of the report.
    $all = @($Output -split "`r?`n")
    $lines = @()
    for ($i = 0; $i -lt $all.Count; $i++) {
        if ($all[$i] -match "\[FAIL\]") { $lines += $all[$i..([Math]::Min($i + 3, $all.Count - 1))] }
    }
    $lines += @($all | Select-Object -Last 8)
    $text = ($lines -join "%0A") -replace "::", ": :"
    Write-Host "::error title=${Message}::${text}"
    throw $Message
}

Write-Host "== $Exe --version"
$v = Invoke-Headless "--version" 60
Write-Host $v.Output
if ($v.ExitCode -ne 0) { throw "--version exited with $($v.ExitCode)" }
if ($ExpectedVersion -and ($v.Output.Trim() -ne "VoiceChanger $ExpectedVersion")) {
    throw "--version printed '$($v.Output.Trim())', expected 'VoiceChanger $ExpectedVersion'"
}

Write-Host "== $Exe --selftest"
$s = Invoke-Headless "--selftest" 600
Write-Host $s.Output
if ($s.ExitCode -ne 0) { Fail "--selftest FAILED with exit code $($s.ExitCode)" $s.Output }
if ($s.Output -notmatch "-> PASS") { throw "--selftest exited 0 but report does not say PASS" }

Write-Host "== $Exe --engine-selftest"
$e = Invoke-Headless "--engine-selftest" 300
Write-Host $e.Output
if ($e.ExitCode -ne 0) { Fail "--engine-selftest FAILED with exit code $($e.ExitCode)" $e.Output }
if ($e.Output -notmatch "ENGINE SELFTEST -> PASS") { throw "--engine-selftest exited 0 but report does not say PASS" }

Write-Host "== $Exe --list-device-modes"
$m = Invoke-Headless "--list-device-modes" 120
Write-Host $m.Output
if ($m.ExitCode -ne 0) { throw "--list-device-modes exited with $($m.ExitCode)" }
foreach ($mode in @("Windows Audio (Exclusive Mode)", "Windows Audio (Low Latency Mode)", "Windows Audio  (")) {
    if (-not $m.Output.Contains($mode)) { throw "Device mode missing from build: '$mode'" }
}

Write-Host "== $Exe --diagnostics --json-out <temp>"
$jsonFile = Join-Path ([System.IO.Path]::GetTempPath()) ("vc-diagnostics-{0}.json" -f [guid]::NewGuid())
$d = Invoke-Headless ("--diagnostics --json-out `"$jsonFile`"") 120
Write-Host $d.Output
if ($d.ExitCode -ne 0) { Fail "--diagnostics exited with $($d.ExitCode)" $d.Output }
if (-not (Test-Path $jsonFile)) { throw "--diagnostics did not write $jsonFile" }
try { $diag = Get-Content -Raw $jsonFile | ConvertFrom-Json } catch { throw "--diagnostics wrote invalid JSON: $_" }
if ($null -eq $diag.schemaVersion -or $null -eq $diag.probe) { throw "--diagnostics JSON lacks schemaVersion/probe" }
Write-Host ("diagnostics JSON ok: probe ok={0}, {1} endpoint(s), probe error='{2}'" -f $diag.probe.ok, @($diag.probe.devices).Count, $diag.probe.error)
Remove-Item $jsonFile -ErrorAction SilentlyContinue

Write-Host "== dumpbin /dependents"
$deps = (& dumpbin /nologo /dependents $Exe) -join "`n"
Write-Host $deps
if ($deps -match "(?i)(vcruntime|msvcp|ucrtbase|api-ms-win-crt|concrt)") {
    throw "Exe depends on the dynamic MSVC runtime; expected static CRT (/MT)"
}

$size = (Get-Item $Exe).Length
Write-Host ("OK: {0} ({1:N1} MB), static CRT, self-tests passed, all WASAPI modes present" -f $Exe, ($size / 1MB))
