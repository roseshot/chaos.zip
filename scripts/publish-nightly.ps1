param(
    [Parameter(Mandatory)][string]$Arm64Build,
    [Parameter(Mandatory)][string]$X64Build,
    [Parameter(Mandatory)][string]$Screenshots,
    [Parameter(Mandatory)][string]$EngineSource,
    [Parameter(Mandatory)][string]$EngineSourceDirectory
)
$ErrorActionPreference = 'Stop'
$source = (git rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0) { throw 'Cannot identify source revision' }
$stage = Join-Path $env:RUNNER_TEMP ('chaoszip-nightly-' + [Guid]::NewGuid().ToString('N'))
$package = Join-Path $stage 'package'
$zip = Join-Path $stage 'chaos.zip-nightly.zip'
try {
    foreach ($build in @(@{ Name = 'x64'; Directory = $X64Build; Machine = 0x8664 },
                         @{ Name = 'ARM64'; Directory = $Arm64Build; Machine = 0xAA64 })) {
        $target = Join-Path $package $build.Name
        New-Item -ItemType Directory -Force $target | Out-Null
        foreach ($name in @('chaos.zip.exe', '7z.dll')) {
            $file = Join-Path $build.Directory $name
            if (-not (Test-Path $file -PathType Leaf)) { throw "Missing portable binary: $file" }
            $stream = [IO.File]::OpenRead((Resolve-Path $file).Path)
            $reader = [IO.BinaryReader]::new($stream)
            try {
                if ($reader.ReadUInt16() -ne 0x5A4D) { throw "Invalid DOS header: $file" }
                $stream.Position = 0x3C
                $stream.Position = $reader.ReadUInt32()
                if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne $build.Machine) {
                    throw "Incorrect PE architecture: $file"
                }
            } finally { $reader.Dispose() }
            Copy-Item $file (Join-Path $target $name)
        }
    }
    $licenses = Join-Path $package 'licenses'
    New-Item -ItemType Directory -Force $licenses | Out-Null
    Copy-Item LICENSE (Join-Path $licenses 'chaos.zip-LICENSE.txt')
    Copy-Item (Join-Path $EngineSourceDirectory 'DOC/License.txt') (Join-Path $licenses '7-Zip-License.txt')
    Copy-Item (Join-Path $EngineSourceDirectory 'DOC/copying.txt') (Join-Path $licenses '7-Zip-LGPL-2.1.txt')
    Copy-Item $EngineSource (Join-Path $licenses '7z2606-src.tar.xz')
    $built = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
    @"
chaos.zip nightly
Source revision: $source
Source: https://github.com/roseshot/chaos.zip/tree/$source
Built UTC: $built
Official 7-Zip engine: 26.06
Upstream: https://github.com/ip7z/7zip/releases/tag/26.06

Extract this ZIP. Run chaos.zip.exe in the x64 or ARM64 directory appropriate for your machine.
Keep the corresponding 7z.dll beside the executable. No installer or redistributable is required.
Windows 11 25H2 (build 26200) or newer is required.
The original upstream DLL is unmodified. Its license and corresponding source are in licenses/.
Nightly builds are development snapshots, not signed stable releases.
"@ | Set-Content (Join-Path $package 'README.txt') -Encoding utf8
    Compress-Archive -Path (Join-Path $package '*') -DestinationPath $zip -CompressionLevel Optimal
    $hash = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLowerInvariant()
    . (Join-Path $PSScriptRoot 'gui/Locales.ps1')
    $names = @('main-light.png','main-dark.png','appearance.png','hotkeys.png','tabs.png','shell-integration.png')
    foreach ($locale in @(Get-ChaosLocaleCaptures (Join-Path $PSScriptRoot '..'))) {
        $names += @($locale.Name,$locale.Dialog)
    }
    foreach ($name in $names) {
        if (-not (Test-Path (Join-Path $Screenshots $name) -PathType Leaf)) { throw "Missing screenshot: $name" }
    }
    git fetch --no-tags origin main
    if ($LASTEXITCODE -ne 0) { throw 'Cannot fetch main' }
    if ($source -ne (git rev-parse FETCH_HEAD).Trim()) {
        Write-Host 'Source changed during build; leaving the previous nightly and screenshots intact.'
        exit 0
    }
    # Replace the fixed generated directory, without accumulating dated snapshots.
    if (Test-Path night) { Remove-Item night -Recurse -Force }
    New-Item -ItemType Directory -Force night,screenshots | Out-Null
    Copy-Item $zip 'night/chaos.zip-nightly.zip'
    @"
# Latest nightly

- [Download chaos.zip nightly](chaos.zip-nightly.zip) (x64 and ARM64)
- Source: $source
- Built UTC: $built
- SHA-256: $hash

This directory contains only the latest successfully published nightly.
Extract the package and run the executable in the appropriate architecture directory.
"@ | Set-Content 'night/README.md' -Encoding utf8
    foreach ($name in $names) { Copy-Item (Join-Path $Screenshots $name) (Join-Path screenshots $name) -Force }
    git add -A -- night screenshots
    if ($LASTEXITCODE -ne 0) { throw 'Cannot stage nightly and screenshots' }
    git diff --cached --quiet
    if ($LASTEXITCODE -eq 0) { Write-Host 'Nightly and screenshots unchanged'; exit 0 }
    if ($LASTEXITCODE -ne 1) { throw 'Cannot compare publication' }
    git config user.name 'github-actions[bot]'
    git config user.email '41898282+github-actions[bot]@users.noreply.github.com'
    git commit -m 'build: refresh nightly and native GUI screenshots'
    if ($LASTEXITCODE -ne 0) { throw 'Cannot commit nightly and screenshots' }
    git push origin HEAD:main
    if ($LASTEXITCODE -ne 0) { throw 'Publication push rejected; main may have advanced' }
} finally {
    if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
}
