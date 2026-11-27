# UE Assist - rebuild helper.
# Started by the editor before it closes: waits for the editor process, builds the editor target,
# writes <Log>.result.json, then reopens the project so the plugin can resume the task.
param(
    [int]$EditorPid = 0,
    [string]$EngineDir,
    [string]$Project,
    [string]$Target,
    [string]$Log,
    [int]$Relaunch = 1
)

$ErrorActionPreference = "Continue"
$trace = $Log + ".helper.txt"
"$(Get-Date -Format o) helper started, waiting for editor pid $EditorPid" | Out-File -FilePath $trace -Encoding utf8
if ($EditorPid -gt 0) {
    # Polling rather than Wait-Process: the editor process may not grant the synchronize right it needs.
    $deadline = (Get-Date).AddSeconds(900)
    while ((Get-Process -Id $EditorPid -ErrorAction SilentlyContinue) -and ((Get-Date) -lt $deadline)) {
        Start-Sleep -Milliseconds 500
    }
    "$(Get-Date -Format o) wait finished" | Out-File -FilePath $trace -Encoding utf8 -Append
    if (Get-Process -Id $EditorPid -ErrorAction SilentlyContinue) {
        # The user kept the editor open (quit cancelled): building now would fail on locked binaries.
        @{ exit_code = -2; skipped = $true; target = $Target; finished_utc = (Get-Date).ToUniversalTime().ToString("o") } |
            ConvertTo-Json | Out-File -FilePath ($Log + ".result.json") -Encoding utf8
        exit 0
    }
}

$build = Join-Path $EngineDir "Build\BatchFiles\Build.bat"
$changed = @()
if (Test-Path ($Log + ".files.txt")) {
    $changed = @(Get-Content ($Log + ".files.txt") -Encoding UTF8 | Where-Object { $_ -and (Test-Path $_) })
}

function Invoke-Build {
    # Files written by the task get a fresh timestamp so no build cache can consider them compiled.
    foreach ($file in $changed) { (Get-Item $file).LastWriteTime = Get-Date }
    # -NoUBTMakefiles: files added by the task must always be seen, even if another UBT run refreshed the cached makefile meanwhile.
    & (Join-Path $env:SystemRoot "System32\cmd.exe") /c "`"$build`" $Target Win64 Development -Project=`"$Project`" -WaitMutex -NoHotReload -NoUBTMakefiles > `"$Log`" 2>&1"
    $code = $LASTEXITCODE
    if ($null -eq $code) { $code = -1 }
    return $code
}

$exitCode = Invoke-Build
# The task just changed source files: "up to date" means UBT missed them, which must not pass for a successful build.
if ($exitCode -eq 0 -and $changed.Count -gt 0 -and (Select-String -Path $Log -Pattern "Target is up to date" -Quiet)) {
    "$(Get-Date -Format o) UBT reported up to date despite changed files, retrying" | Out-File -FilePath $trace -Encoding utf8 -Append
    Start-Sleep -Seconds 2
    $exitCode = Invoke-Build
    if ($exitCode -eq 0 -and (Select-String -Path $Log -Pattern "Target is up to date" -Quiet)) { $exitCode = -3 }
}
"$(Get-Date -Format o) build finished with code $exitCode" | Out-File -FilePath $trace -Encoding utf8 -Append

@{ exit_code = $exitCode; target = $Target; finished_utc = (Get-Date).ToUniversalTime().ToString("o") } |
    ConvertTo-Json | Out-File -FilePath ($Log + ".result.json") -Encoding utf8

if ($Relaunch -eq 1) {
    Start-Process -FilePath (Join-Path $EngineDir "Binaries\Win64\UnrealEditor.exe") -ArgumentList "`"$Project`""
}
