# UE Assist - downloads stable-diffusion.cpp (local image generation) into ThirdParty/stable-diffusion.cpp.
#   .\Get-StableDiffusionCpp.ps1                 Vulkan build: any GPU, NVIDIA included (about 90 MB)
#   .\Get-StableDiffusionCpp.ps1 -Build cuda     CUDA 12 build for NVIDIA, faster (about 1 GB with the CUDA runtime)
#   .\Get-StableDiffusionCpp.ps1 -Build all      both
#   .\Get-StableDiffusionCpp.ps1 -Tag latest     newest release
# Source: official leejet/stable-diffusion.cpp releases on GitHub, every archive checked against its SHA-256.
# Image models are not included: choose one in Project Settings > Plugins > UE Assist > Média > Image locale.
param(
    [ValidateSet("all", "cuda", "vulkan")][string]$Build = "vulkan",
    [string]$Tag = "master-1141-e637c7b",
    [string]$Destination = (Join-Path (Split-Path $PSScriptRoot) "ThirdParty\stable-diffusion.cpp")
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

$repo = "leejet/stable-diffusion.cpp"
$pinned = @{
    "master-1141-e637c7b" = @{
        cuda = @(
            @{ Name = "sd-master-e637c7b-bin-win-cuda12-x64.zip"; Sha256 = "47e70997b28054176c81cf5a6cfec883133674677828c1b0c0f48af701fb0a3b" },
            @{ Name = "cudart-sd-bin-win-cu12-x64.zip"; Sha256 = "fe20366827d357c00797eebb58244dddab7fd9a348d70090c3871004c320f38d" }
        )
        vulkan = @(
            @{ Name = "sd-master-e637c7b-bin-win-vulkan-x64.zip"; Sha256 = "85759479401535711cf8c43e60de9e64ff67a30fbbb76828eb20dcca432155fa" }
        )
    }
}

function Resolve-Release([string]$RequestedTag) {
    $headers = @{ "User-Agent" = "UEAssist-Get-StableDiffusionCpp"; "Accept" = "application/vnd.github+json" }
    if ($RequestedTag -eq "latest") {
        $release = Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases/latest" -Headers $headers
    } else {
        $release = Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases/tags/$RequestedTag" -Headers $headers
    }
    function Find-Asset([string]$Pattern) {
        $asset = $release.assets | Where-Object { $_.name -match $Pattern } | Select-Object -First 1
        if (-not $asset) { throw "No asset matching $Pattern in release $($release.tag_name)." }
        if (-not $asset.digest) { throw "GitHub publishes no SHA-256 for $($asset.name): use a pinned version." }
        return @{ Name = $asset.name; Sha256 = $asset.digest.Replace("sha256:", "") }
    }
    return @{
        Tag = $release.tag_name
        cuda = @((Find-Asset "^sd-.*-bin-win-cuda12-x64\.zip$"), (Find-Asset "^cudart-sd-bin-win-cu12-x64\.zip$"))
        vulkan = @((Find-Asset "^sd-.*-bin-win-vulkan-x64\.zip$"))
    }
}

if ($pinned.ContainsKey($Tag)) {
    $release = $pinned[$Tag]
    $release.Tag = $Tag
} else {
    Write-Host "Looking up stable-diffusion.cpp release '$Tag' on GitHub..."
    $release = Resolve-Release $Tag
}
$base = "https://github.com/$repo/releases/download/$($release.Tag)"
Write-Host "stable-diffusion.cpp $($release.Tag)"

# sd-cli, the DLLs it loads and the license notices (*.txt).
$keep = @("sd-cli.exe", "*.dll", "*.txt")

$builds = if ($Build -eq "all") { @("cuda", "vulkan") } else { @($Build) }
$temp = Join-Path ([IO.Path]::GetTempPath()) ("ueassist-sd-" + [Guid]::NewGuid().ToString("N"))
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
        if (-not (Get-ChildItem -LiteralPath $extract -Recurse -Filter "sd-cli.exe")) { throw "sd-cli.exe missing from the $name archive." }
        if (Test-Path $target) { Remove-Item -LiteralPath $target -Recurse -Force }
        New-Item -ItemType Directory -Force -Path $target | Out-Null
        $files = Get-ChildItem -LiteralPath $extract -Recurse -File | Where-Object { $file = $_.Name; @($keep | Where-Object { $file -like $_ }).Count -gt 0 }
        $files | Copy-Item -Destination $target -Force
        Set-Content -LiteralPath (Join-Path $target "VERSION.txt") -Value "stable-diffusion.cpp $($release.Tag)" -Encoding ascii
        Write-Host ("win64-{0}: {1} files in {2}" -f $name, @($files).Count, $target)
    }
} finally {
    Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "Done. Choose an image model in Project Settings > Plugins > UE Assist > Media > Image locale."
