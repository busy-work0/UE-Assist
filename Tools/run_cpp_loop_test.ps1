# UE Assist - C++ correction loop test, the way a user lives it:
#   stage 1: the test writes Source/<Project>/UEAssistProbe.cpp with a compile error and starts the rebuild helper;
#            the editor exits, the helper builds (fails) and writes the result;
#   stage 2: the next editor run reads the failed build, the local model fixes the file, the helper builds again;
#   stage 3: the next run reads the successful build: task done.
# Afterwards the probe file is removed and the project rebuilt, so nothing stays in the project.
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
$saved = Join-Path $projectDir "Saved\UE_ASSIST"
$store = Join-Path $saved "tests\task_state_cpp.json"
$probe = Join-Path $projectDir "Source\$projectName\UEAssistProbe.cpp"

if (Test-Path $store) { Remove-Item -LiteralPath $store }
$env:UE_ASSIST_TEST_CPP_LOOP = "1"
$env:UE_ASSIST_TEST_LLAMA_SERVER = $LlamaServer
$env:UE_ASSIST_TEST_GGUF = $Model
$outcome = "inconnu"

try {
    for ($stage = 1; $stage -le 5; $stage++) {
        $log = Join-Path $saved "tests\cpp_loop_stage$stage.log"
        Write-Host "Étape $stage..."
        & $editor $Project "-ExecCmds=Automation RunTests UEAssist.Integration.CppLoop" "-TestExit=Automation Test Queue Empty" -unattended -nullrhi -nosplash -nop4 "-abslog=$log" | Out-Null
        Select-String -Path $log -Pattern "Result=\{(Success|Fail)\}|Étape|LogAutomationController: Error" | ForEach-Object { Write-Host ("  " + $_.Line) }
        if (Select-String -Path $log -Pattern "Result=\{Fail\}" -Quiet) { $outcome = "échec à l'étape $stage"; break }
        if (-not (Test-Path $store)) { $outcome = "réussi en $stage étapes"; break }

        $state = Get-Content $store -Raw | ConvertFrom-Json
        $task = $state.tasks[0]
        if ($task.status -ne "awaiting_build") { $outcome = "arrêt : tâche $($task.task_id) en état $($task.status)"; break }
        $result = Join-Path $saved "builds\$($task.task_id).log.result.json"
        Write-Host "  Compilation hors éditeur en cours (tentative $($task.attempts))..."
        $deadline = (Get-Date).AddMinutes(40)
        while (-not (Test-Path $result)) {
            if ((Get-Date) -gt $deadline) { throw "Pas de résultat de compilation après 40 min." }
            Start-Sleep -Seconds 5
        }
        Write-Host ("  Résultat : " + (Get-Content $result -Raw).Trim())
    }
}
finally {
    $env:UE_ASSIST_TEST_CPP_LOOP = $null
    $env:UE_ASSIST_TEST_LLAMA_SERVER = $null
    $env:UE_ASSIST_TEST_GGUF = $null
    # Leave the project as it was: no probe file, no test backups, rebuilt binaries.
    if (Test-Path $probe) { Remove-Item -LiteralPath $probe }
    Get-ChildItem (Join-Path $saved "backups") -Directory -Filter "UEA-TEST-*" -ErrorAction SilentlyContinue | ForEach-Object { Remove-Item -LiteralPath $_.FullName -Recurse -Force }
    Write-Host "Nettoyage : recompilation sans le fichier de test..."
    $buildLog = Join-Path $saved "tests\cpp_loop_cleanup_build.log"
    for ($try = 1; $try -le 3; $try++) {
        # The editor that just exited may still hold its binaries for a few seconds.
        Start-Sleep -Seconds 10
        & (Join-Path $Engine "Build\BatchFiles\Build.bat") $Target Win64 Development "-Project=$Project" -WaitMutex -NoHotReload *> $buildLog
        if ($LASTEXITCODE -eq 0) { break }
    }
    Write-Host "Recompilation : code $LASTEXITCODE (essai $try, journal $buildLog)"
}
Write-Host "Boucle C++ : $outcome"
