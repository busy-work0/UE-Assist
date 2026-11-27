# UE Assist - downloads the llama.cpp builds used by the plugin into ThirdParty/llama.cpp.
#   .\Get-LlamaCpp.ps1                 CUDA (NVIDIA) + Vulkan (any GPU, fallback)
#   .\Get-LlamaCpp.ps1 -Build vulkan   Vulkan only (about 80 MB instead of about 780 MB)
# Source: official ggml-org/llama.cpp release, archives checked against their SHA-256.
# Only the files llama-server needs are kept.
param(
    [ValidateSet("all", "cuda", "vulkan")][string]$Build = "all",
    [string]$Destination = (Join-Path (Split-Path $PSScriptRoot) "ThirdParty\llama.cpp")
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

$tag = "b11146"
$base = "https://github.com/ggml-org/llama.cpp/releases/download/$tag"
$archives = @{
    cuda = @(
        @{ Name = "llama-$tag-bin-win-cuda-13.4-x64.zip"; Sha256 = "b1866c0ce76bc7bfb0c24b33e9a37e9669f1be18539b12c74ce361f81c41f047" },
        @{ Name = "cudart-llama-bin-win-cuda-13.4-x64.zip"; Sha256 = "738f8c251ac22b70c3ae6f83a10cf222725df0395246a2cf58f32bdb85fbe668" }
    )
    vulkan = @(
        @{ Name = "llama-$tag-bin-win-vulkan-x64.zip"; Sha256 = "55a378aa095b466979d85075234f66d7655c7a7483222af0c006c0e55b4d7bd6" }
    )
}
$keep = @("llama-server.exe", "llama-server-impl.dll", "llama.dll", "llama-common.dll", "mtmd.dll", "ggml*.dll", "libomp.dll",
          "cudart64_*.dll", "cublas64_*.dll", "cublasLt64_*.dll", "LICENSE*")

$builds = if ($Build -eq "all") { @("cuda", "vulkan") } else { @($Build) }
$temp = Join-Path ([IO.Path]::GetTempPath()) ("ueassist-llama-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $temp | Out-Null
try {
    foreach ($name in $builds) {
        $target = Join-Path $Destination "win64-$name"
        $extract = Join-Path $temp $name
        foreach ($archive in $archives[$name]) {
            $zip = Join-Path $temp $archive.Name
            Write-Host "Downloading $($archive.Name)..."
            Invoke-WebRequest -Uri "$base/$($archive.Name)" -OutFile $zip -UseBasicParsing
            $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash.ToLowerInvariant()
            if ($hash -ne $archive.Sha256) { throw "SHA-256 mismatch for $($archive.Name): $hash" }
            Expand-Archive -LiteralPath $zip -DestinationPath $extract -Force
            Remove-Item -LiteralPath $zip
        }
        if (Test-Path $target) { Remove-Item -LiteralPath $target -Recurse -Force }
        New-Item -ItemType Directory -Force -Path $target | Out-Null
        $files = Get-ChildItem -LiteralPath $extract -Recurse -File | Where-Object { $file = $_.Name; @($keep | Where-Object { $file -like $_ }).Count -gt 0 }
        $files | Copy-Item -Destination $target -Force
        if (-not (Test-Path (Join-Path $target "llama-server.exe"))) { throw "llama-server.exe missing from the $name archive." }
        Write-Host ("win64-{0}: {1} files in {2}" -f $name, @($files).Count, $target)
    }
} finally {
    Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "Done. Restart Unreal Editor if it is open."
