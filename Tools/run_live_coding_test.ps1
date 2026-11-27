# UE Assist - C++ correction loop through Live Coding (the editor stays open):
#   1. writes a valid Source/<Project>/UEAssistProbe.cpp and builds the project, so the file is part of the module;
#   2. starts the editor with Live Coding and runs UEAssist.Integration.LiveCoding: the test adds a function with a
#      compile error, Live Coding reports it, the local model fixes it, Live Coding patches the running editor;
#   3. removes the probe file and rebuilds, so nothing stays in the project.
param(
    [string]$Engine = "C:\Program Files\Epic Games\UE_5.8\Engine",
    # Host C++ project where the plugin is installed (Plugins/UEAssist).
    [Parameter(Mandatory = $true)][string]$Project,
    # Empty: the llama.cpp shipped in the plugin.
    [string]$LlamaServer = "",
    [Parameter(Mandatory = $true)][string]$Model,
    # Empty: <Project>Editor.
    [string]$Target = ""
)

$ErrorActionPreference = "Stop"
$projectDir = Split-Path $Project
$projectName = [IO.Path]::GetFileNameWithoutExtension($Project)
if (-not $Target) { $Target = "${projectName}Editor" }
$editor = Join-Path $Engine "Binaries\Win64\UnrealEditor-Cmd.exe"
$build = Join-Path $Engine "Build\BatchFiles\Build.bat"
$saved = Join-Path $projectDir "Saved\UE_ASSIST"
$probe = Join-Path $projectDir "Source\$projectName\UEAssistProbe.cpp"
$testLogs = Join-Path $saved "tests"
New-Item -ItemType Directory -Force -Path $testLogs | Out-Null
$outcome = "inconnu"

function Invoke-Build([string]$Log) {
    for ($try = 1; $try -le 3; $try++) {
        & $build $Target Win64 Development "-Project=$Project" -WaitMutex -NoHotReload -NoUBTMakefiles *> $Log
        if ($LASTEXITCODE -eq 0) { return 0 }
        # An editor that just exited may still hold its binaries for a few seconds.
        Start-Sleep -Seconds 10
    }
    return $LASTEXITCODE
}

try {
    Write-Host "Préparation : fichier de test compilé dans le module..."
    $content = "#include `"CoreMinimal.h`"`n`n// Written by the UE Assist Live Coding test.`nint32 UEAssistProbeSum(int32 A, int32 B)`n{`n    return A + B;`n}`n"
    [IO.File]::WriteAllText($probe, $content, (New-Object Text.UTF8Encoding $false))
    if ((Invoke-Build (Join-Path $testLogs "live_coding_prepare_build.log")) -ne 0) { throw "La compilation préparatoire a échoué." }

    $env:UE_ASSIST_TEST_LIVE_CODING = "1"
    $env:UE_ASSIST_TEST_LLAMA_SERVER = $LlamaServer
    $env:UE_ASSIST_TEST_GGUF = $Model
    $log = Join-Path $testLogs "live_coding.log"
    Write-Host "Test dans l'éditeur (Live Coding)..."
    & $editor $Project -LiveCoding "-ExecCmds=Automation RunTests UEAssist.Integration.LiveCoding" "-TestExit=Automation Test Queue Empty" -unattended -nullrhi -nosplash -nop4 "-abslog=$log" | Out-Null
    Select-String -Path $log -Pattern "Result=\{(Success|Fail)\}|LogAutomationController: (Error|Première|Résultat)" | ForEach-Object { Write-Host ("  " + $_.Line) }
    $outcome = if (Select-String -Path $log -Pattern "Result=\{Success\}" -Quiet) { "réussi" } else { "échec" }
}
finally {
    $env:UE_ASSIST_TEST_LIVE_CODING = $null
    $env:UE_ASSIST_TEST_LLAMA_SERVER = $null
    $env:UE_ASSIST_TEST_GGUF = $null
    if (Test-Path $probe) { Remove-Item -LiteralPath $probe }
    Get-ChildItem (Join-Path $saved "backups") -Directory -Filter "UEA-TEST-*" -ErrorAction SilentlyContinue | ForEach-Object { Remove-Item -LiteralPath $_.FullName -Recurse -Force }
    Write-Host "Nettoyage : recompilation sans le fichier de test..."
    Start-Sleep -Seconds 5
    $code = Invoke-Build (Join-Path $testLogs "live_coding_cleanup_build.log")
    Write-Host "Recompilation : code $code"
}
Write-Host "Live Coding : $outcome"
