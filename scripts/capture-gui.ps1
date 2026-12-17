param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path $Executable).Path
$out = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Force $out | Out-Null
Add-Type -AssemblyName System.Drawing
Add-Type -Path (Join-Path $PSScriptRoot 'gui/Native.cs')
[void][ChaosGui]::SetProcessDpiAwarenessContext([IntPtr](-4))
. (Join-Path $PSScriptRoot 'gui/Capture.ps1')
. (Join-Path $PSScriptRoot 'gui/SmokeTests.ps1')
# Use only a synthetic fixture and a disposable copy of the portable application.
$work = Join-Path ([IO.Path]::GetTempPath()) ("chaoszip-capture-"+[guid]::NewGuid())
New-Item -ItemType Directory -Force $work | Out-Null
try {
    Copy-Item $exe (Join-Path $work 'chaos.zip.exe')
    Copy-Item (Join-Path (Split-Path $exe) '7z.dll') $work
    $fixture = Join-Path $work 'fixture'
    New-Item -ItemType Directory -Force (Join-Path $fixture 'Documents'),(Join-Path $fixture 'Source') | Out-Null
    Set-Content (Join-Path $fixture 'README.md') '# chaos.zip screenshot fixture'
    Set-Content (Join-Path $fixture 'Documents/notes.txt') 'Sample document'
    Set-Content (Join-Path $fixture 'Source/main.cpp') 'int main() { return 0; }'
    Set-Content (Join-Path $fixture '項目-2026.txt') 'Unicode filename'
    Set-Content (Join-Path $fixture '日本語-2026.txt') 'Japanese filename'
    Set-Content (Join-Path $fixture 'ملف-2026.txt') 'Arabic filename'
    [IO.File]::WriteAllBytes((Join-Path $fixture 'sample.bin'),[byte[]]::new(1572864))
    $zip = Join-Path $work 'example.zip'
    Compress-Archive -Path (Join-Path $fixture '*') -DestinationPath $zip
    $secondZip = Join-Path $work 'second archive 中文.zip'
    Copy-Item $zip $secondZip
    foreach ($theme in @(@{Id=1;Name='main-light.png';Language='en-US'},
                         @{Id=2;Name='main-dark.png';Language='en-US'},
                         @{Id=1;Name='main-zh-Hant.png';Language='zh-Hant';Appearance='外觀';Menu='外觀(A)...';Dialog='appearance-zh-Hant.png'},
                         @{Id=1;Name='main-ja-JP.png';Language='ja-JP';Appearance='外観';Menu='外観(A)...';Dialog='appearance-ja-JP.png'},
                         @{Id=1;Name='main-es-ES.png';Language='es-ES';Appearance='Apariencia';Menu='Apariencia...';Dialog='appearance-es-ES.png'},
                         @{Id=1;Name='main-ar-SA.png';Language='ar-SA';Appearance='المظهر';Menu='المظهر...';Dialog='appearance-ar-SA.png'})) {
        $ini = "[general]`nsingle_instance=1`nlanguage=$($theme.Language)`n[appearance]`ntheme=$($theme.Id)`nfollow=0`n"
        [IO.File]::WriteAllText((Join-Path $work 'chaoszip.ini'),$ini,[Text.UTF8Encoding]::new($false))
        $process = Start-Process -FilePath (Join-Path $work 'chaos.zip.exe') -ArgumentList ('"'+$zip+'"') -WorkingDirectory $work -PassThru
        try {
            Write-Host "Application PID $($process.Id), session $($process.SessionId); capture session $([Diagnostics.Process]::GetCurrentProcess().SessionId), interactive=$([Environment]::UserInteractive)"
            $main = Wait-Until {
                if ($process.HasExited) { throw "Application exited: $($process.ExitCode)" }
                $h=[ChaosGui]::Find($process.Id,'chaoszip.Main','chaos.zip')
                if($h -ne [IntPtr]::Zero){$h}
            } 'application main window'
            Write-Host ([ChaosGui]::Describe($process.Id))
            $list = [ChaosGui]::GetDlgItem($main,107)
            if ($list -eq [IntPtr]::Zero) { throw 'Archive ListView not found' }
            $tabs = [ChaosGui]::FindWindowEx($main,[IntPtr]::Zero,'SysTabControl32',$null)
            if ($tabs -eq [IntPtr]::Zero) { throw 'Native tabs missing' }
            $rtl = $theme.Language -eq 'ar-SA'
            foreach ($control in @($main,$list,$tabs)) {
                if ([ChaosGui]::IsMirrored($control) -ne $rtl) { throw "Incorrect window layout for $($theme.Language)" }
            }
            [void](Wait-Until { [ChaosGui]::IsWindowEnabled($list) -and [ChaosGui]::ListCount($list) -ge 4 } 'archive fixture loaded')
            Write-Host "Fixture entry count: $([ChaosGui]::ListCount($list))"
            if (-not [ChaosGui]::HasFileImages($list) -or -not [ChaosGui]::HasAppIcon($main)) { throw 'Native icon resources missing' }
            $width = [Math]::Min(1100,[ChaosGui]::GetSystemMetrics(0)-40)
            $height = [Math]::Min(700,[ChaosGui]::GetSystemMetrics(1)-70)
            if($width -ge 780 -and $height -ge 450) { [void][ChaosGui]::SetWindowPos($main,[IntPtr]::Zero,20,20,$width,$height,0x40) }
            Save-Window $main $theme.Name
            if ($theme.Language -ne 'en-US') {
                Show-Dialog $process $main $theme.Menu $theme.Appearance $theme.Dialog
            } elseif ($theme.Id -eq 1) {
                Show-Dialog $process $main 'Appearance...' 'Appearance' 'appearance.png'
                Show-Dialog $process $main 'Keyboard shortcuts...' 'Keyboard shortcuts' 'hotkeys.png'
                Show-Dialog $process $main 'Windows Shell integration...' 'Windows Shell integration' 'shell-integration.png'
                Test-SizeUnits $list (Join-Path $work 'chaoszip.ini')
                Test-Tabs $main $list
                Test-SingleInstance $main $list (Join-Path $work 'chaos.zip.exe') $secondZip
            }
        } catch {
            Write-Host ([ChaosGui]::Describe($process.Id))
            throw
        } finally {
            if (-not $process.HasExited) {
                [void]$process.CloseMainWindow()
                if (-not $process.WaitForExit(5000)) { $process.Kill(); $process.WaitForExit() }
            }
            $process.Dispose()
        }
    }
    [IO.File]::WriteAllText((Join-Path $work 'chaoszip.ini'),"[general]`nsingle_instance=0`nlanguage=en-US`n",[Text.UTF8Encoding]::new($false))
    Test-MultipleInstances (Join-Path $work 'chaos.zip.exe') $zip $secondZip
} finally { Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue }
