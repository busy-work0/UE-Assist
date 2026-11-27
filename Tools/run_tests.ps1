# UE Assist - automation tests from the command line.
#   .\run_tests.ps1 -Project <x.uproject>                      unit tests + mock providers (no model, no network)
#   .\run_tests.ps1 -Project <x.uproject> -Model <model.gguf>  + real local model tests (plan, text, chat memory, vision, Python loop)
#                                        with the llama.cpp shipped in the plugin (CUDA or Vulkan, chosen automatically);
#                                        -LlamaServer <llama-server.exe> tests another build instead
#   .\run_tests.ps1 -Project <x.uproject> -ImageModel <sd.gguf>     + local image generation (stable-diffusion.cpp)
# Logs go to <Project>\Saved\UE_ASSIST\tests\*.log.
param(
    [string]$Engine = "C:\Program Files\Epic Games\UE_5.8\Engine",
    # Host C++ project where the plugin is installed (Plugins/UEAssist).
    [Parameter(Mandatory = $true)][string]$Project,
    [string]$LlamaServer = "",
    [string]$Model = "",
    # Image model (.safetensors / .gguf) for the local image test; needs Tools/Get-StableDiffusionCpp.ps1 first.
    [string]$ImageModel = "",
    [int]$MockPort = 8765
)

$ErrorActionPreference = "Stop"
$editor = Join-Path $Engine "Binaries\Win64\UnrealEditor-Cmd.exe"
$logDir = Join-Path (Split-Path $Project) "Saved\UE_ASSIST\tests"
New-Item -ItemType Directory -Force -Path $logDir | Out-Null

function Invoke-Tests([string]$Filter, [string]$Name) {
    $log = Join-Path $logDir "$Name.log"
    & $editor $Project "-ExecCmds=Automation RunTests $Filter" "-TestExit=Automation Test Queue Empty" -unattended -nullrhi -nosplash -nop4 "-abslog=$log" | Out-Null
    $passed = (Select-String -Path $log -Pattern "Result=\{Success\}").Count
    $failed = @(Select-String -Path $log -Pattern "Result=\{Fail\}")
    Write-Host ("{0}: {1} réussi(s), {2} échec(s)  ({3})" -f $Name, $passed, $failed.Count, $log)
    $failed | ForEach-Object { Write-Host ("  " + $_.Line) }
    if ($passed -eq 0 -and $failed.Count -eq 0) {
        # No result at all: the editor stopped (crash, plugin not loaded) before any test ran. Never reported as a pass.
        Write-Host "  Aucun résultat de test : l'éditeur s'est arrêté avant les tests ? Voir le journal."
        return 1
    }
    return $failed.Count
}

$env:UE_ASSIST_TEST_LLAMA_SERVER = $null
$env:UE_ASSIST_TEST_GGUF = $null
$env:UE_ASSIST_TEST_MOCK_URL = $null
$env:UE_ASSIST_TEST_CPP_LOOP = $null
$env:UE_ASSIST_TEST_IMAGE_MODEL = $null
$failures = Invoke-Tests "UEAssist" "unit"

# Online and media paths against the local mock (loopback, fake key).
$python = (Get-Command python -ErrorAction SilentlyContinue).Source
if (-not $python) { $python = Join-Path $Engine "Binaries\ThirdParty\Python3\Win64\python.exe" }
$mock = Start-Process -FilePath $python -ArgumentList "`"$PSScriptRoot\mock_providers.py`" --port $MockPort" -PassThru -WindowStyle Hidden `
    -RedirectStandardOutput (Join-Path $logDir "mock_providers.log") -RedirectStandardError (Join-Path $logDir "mock_providers.err")
Start-Sleep -Seconds 2
try {
    $env:UE_ASSIST_TEST_MOCK_URL = "http://127.0.0.1:$MockPort"
    $failures += Invoke-Tests "UEAssist.Integration.MockProviders" "mock"
} finally {
    $env:UE_ASSIST_TEST_MOCK_URL = $null
    Stop-Process -Id $mock.Id -Force -ErrorAction SilentlyContinue
}

if ($Model) {
    $env:UE_ASSIST_TEST_LLAMA_SERVER = $LlamaServer
    $env:UE_ASSIST_TEST_GGUF = $Model
    $failures += Invoke-Tests "UEAssist.Gguf.RealFile+UEAssist.Integration.LocalServer+UEAssist.Integration.LocalChatVision+UEAssist.Integration.LocalAgent+UEAssist.Integration.Calibration+UEAssist.Integration.PythonLoop" "model"
    $env:UE_ASSIST_TEST_LLAMA_SERVER = $null
    $env:UE_ASSIST_TEST_GGUF = $null
}

if ($ImageModel) {
    $env:UE_ASSIST_TEST_IMAGE_MODEL = $ImageModel
    $failures += Invoke-Tests "UEAssist.Integration.LocalImage" "image"
    $env:UE_ASSIST_TEST_IMAGE_MODEL = $null
}

Write-Host ("Échecs au total : {0}" -f $failures)
exit $failures
