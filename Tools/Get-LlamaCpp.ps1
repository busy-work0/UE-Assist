# UE Assist - downloads the llama.cpp builds used by the plugin into ThirdParty/llama.cpp.
#   .\Get-LlamaCpp.ps1                   CUDA (NVIDIA) + Vulkan (any GPU, fallback), version tested with the plugin
#   .\Get-LlamaCpp.ps1 -Build vulkan     Vulkan only (about 90 MB instead of about 700 MB)
#   .\Get-LlamaCpp.ps1 -Tag latest       newest llama.cpp release (newer model architectures)
#   .\Get-LlamaCpp.ps1 -Tag b12345       a given release
# Source: official ggml-org/llama.cpp releases on GitHub; every archive is checked against its SHA-256
# (pinned for the tested version, published by GitHub for the others). Close Unreal Editor (or let the plugin stop
# llama-server) before updating: Windows cannot replace DLLs that are in use.
param(
    [ValidateSet("all", "cuda", "vulkan")][string]$Build = "all",
    [string]$Tag = "b12810",
    [string]$Destination = (Join-Path (Split-Path $PSScriptRoot) "ThirdParty\llama.cpp")
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

$repo = "ggml-org/llama.cpp"
# Tested version: names and SHA-256 pinned here.
$pinned = @{
    "b12810" = @{
        cuda = @(
            @{ Name = "llama-b12810-bin-win-cuda-13.5-x64.zip"; Sha256 = "f7646d459e27ad64282f43b612f86fd1cf87e208e6da90b27d1dac92a17e7a23" },
            @{ Name = "cudart-llama-bin-win-cuda-13.5-x64.zip"; Sha256 = "c2bf4cc202bfbaaa7a0b75f5082457c3811326947bb216059b72839d844e9cba" }
        )
        vulkan = @(
            @{ Name = "llama-b12810-bin-win-vulkan-x64.zip"; Sha256 = "134e518ee19a7c9d27b478a0d0817ce4e5f11b4f0d4f721dee8cbde2fc8017ee" }
        )
    }
}

function Resolve-Release([string]$RequestedTag) {
    $headers = @{ "User-Agent" = "UEAssist-Get-LlamaCpp"; "Accept" = "application/vnd.github+json" }
    if ($RequestedTag -eq "latest") {
        # llama.cpp marks its builds as pre-releases: take the most recent one.
        $release = (Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases?per_page=1" -Headers $headers)[0]
    } else {
        $release = Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases/tags/$RequestedTag" -Headers $headers
    }
    $tag = $release.tag_name
    function Find-Asset([string]$Pattern) {
        $asset = $release.assets | Where-Object { $_.name -match $Pattern } | Sort-Object name -Descending | Select-Object -First 1
        if (-not $asset) { throw "No asset matching $Pattern in release $tag." }
        if (-not $asset.digest) { throw "GitHub publishes no SHA-256 for $($asset.name): use a pinned version." }
        return @{ Name = $asset.name; Sha256 = $asset.digest.Replace("sha256:", "") }
    }
    $escaped = [Regex]::Escape($tag)
    return @{
        Tag = $tag
        cuda = @(
            (Find-Asset "^llama-$escaped-bin-win-cuda-13[\d.]*-x64\.zip$"),
            (Find-Asset "^cudart-llama-bin-win-cuda-13[\d.]*-x64\.zip$")
        )
        vulkan = @((Find-Asset "^llama-$escaped-bin-win-vulkan-x64\.zip$"))
    }
}

if ($pinned.ContainsKey($Tag)) {
    $release = $pinned[$Tag]
    $release.Tag = $Tag
} else {
    Write-Host "Looking up llama.cpp release '$Tag' on GitHub..."
    $release = Resolve-Release $Tag
}
$base = "https://github.com/$repo/releases/download/$($release.Tag)"
Write-Host "llama.cpp $($release.Tag)"

# llama-server, every DLL it may load (backends, CPU variants, runtimes) and the license files.
$keep = @("llama-server.exe", "*.dll", "LICENSE*")

$builds = if ($Build -eq "all") { @("cuda", "vulkan") } else { @($Build) }
$temp = Join-Path ([IO.Path]::GetTempPath()) ("ueassist-llama-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $temp | Out-Null
try {
    foreach ($name in $builds) {
        $target = Join-Path $Destination "win64-$name"
        $extract = Join-Path $temp $name
        foreach ($archive in $release[$name]) {
            $zip = Join-Path $temp $archive.Name
            Write-Host "Downloading $($archive.Name)..."
            Invoke-WebRequest -Uri "$base/$($archive.Name)" -OutFile $zip -UseBasicParsing
            $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash.ToLowerInvariant()
            if ($hash -ne $archive.Sha256.ToLowerInvariant()) { throw "SHA-256 mismatch for $($archive.Name): $hash" }
            Expand-Archive -LiteralPath $zip -DestinationPath $extract -Force
            Remove-Item -LiteralPath $zip
        }
        if (-not (Get-ChildItem -LiteralPath $extract -Recurse -Filter "llama-server.exe")) { throw "llama-server.exe missing from the $name archive." }
        if (Test-Path $target) { Remove-Item -LiteralPath $target -Recurse -Force }
        New-Item -ItemType Directory -Force -Path $target | Out-Null
        $files = Get-ChildItem -LiteralPath $extract -Recurse -File | Where-Object { $file = $_.Name; @($keep | Where-Object { $file -like $_ }).Count -gt 0 }
        $files | Copy-Item -Destination $target -Force
        Set-Content -LiteralPath (Join-Path $target "VERSION.txt") -Value "llama.cpp $($release.Tag)" -Encoding ascii
        Write-Host ("win64-{0}: {1} files in {2}" -f $name, @($files).Count, $target)
    }
} finally {
    Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "Done. The plugin uses this llama.cpp at the next model load (restart Unreal Editor if it is open)."
