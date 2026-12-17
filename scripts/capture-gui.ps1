param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path $Executable).Path
$out = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Force $out | Out-Null
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
using System.Collections.Generic;
public static class ChaosGui {
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lParam);
    [StructLayout(LayoutKind.Sequential)]
    public struct Rect { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc callback, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr hwnd, StringBuilder name, int size);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr hwnd, StringBuilder name, int size);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out Rect rect);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hwnd, IntPtr dc, uint flags);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int w, int h, uint flags);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int index);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint message, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll", SetLastError=true)] public static extern IntPtr SendMessageTimeout(IntPtr hwnd,uint msg,IntPtr wp,IntPtr lp,uint flags,uint timeout,out IntPtr result);
    [DllImport("user32.dll")] public static extern IntPtr GetMenu(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern IntPtr GetSubMenu(IntPtr menu,int position);
    [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr menu);
    [DllImport("user32.dll")] public static extern uint GetMenuItemID(IntPtr menu,int position);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern int GetMenuString(IntPtr menu,uint position,StringBuilder text,int max,uint flags);
    [DllImport("dwmapi.dll")] public static extern int DwmFlush();
    public static string Title(IntPtr hwnd) { var s=new StringBuilder(512);GetWindowText(hwnd,s,s.Capacity);return s.ToString(); }
    public static IntPtr Find(uint process, string cls, string title) {
        IntPtr result=IntPtr.Zero;
        EnumWindows((h,l)=>{
            uint pid;GetWindowThreadProcessId(h,out pid);
            if(pid!=process || !IsWindowVisible(h))return true;
            var name=new StringBuilder(256);GetClassName(h,name,name.Capacity);
            if(name.ToString()==cls && (title==null || Title(h)==title)){result=h;return false;}
            return true;
        },IntPtr.Zero);
        return result;
    }
    public static uint MenuCommand(IntPtr menu,string label) {
        for(int i=0;i<GetMenuItemCount(menu);i++){
            IntPtr sub=GetSubMenu(menu,i);
            if(sub!=IntPtr.Zero){uint found=MenuCommand(sub,label);if(found!=0)return found;continue;}
            var text=new StringBuilder(512);GetMenuString(menu,(uint)i,text,text.Capacity,0x400);
            if(text.ToString().Split('\t')[0].Replace("&","")==label)return GetMenuItemID(menu,i);
        }
        return 0;
    }
    public static long ListCount(IntPtr list) {
        IntPtr count;
        if(SendMessageTimeout(list,0x1004,IntPtr.Zero,IntPtr.Zero,2,1000,out count)==IntPtr.Zero)return -1;
        return count.ToInt64();
    }
}
'@
[void][ChaosGui]::SetProcessDpiAwarenessContext([IntPtr](-4))
function Wait-Until([scriptblock]$Condition, [string]$Description) {
    $deadline = [DateTime]::UtcNow.AddSeconds(45)
    do {
        $value = & $Condition
        if ($value) { return $value }
        Start-Sleep -Milliseconds 150
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Timed out: $Description"
}
function Test-Image([Drawing.Bitmap]$Bitmap) {
    # A uniform/empty PrintWindow buffer must never be committed.
    $colors = [Collections.Generic.HashSet[int]]::new()
    $stepX = [Math]::Max(1,[int]($Bitmap.Width / 90))
    $stepY = [Math]::Max(1,[int]($Bitmap.Height / 90))
    for ($y=0; $y -lt $Bitmap.Height; $y+=$stepY) {
        for ($x=0; $x -lt $Bitmap.Width; $x+=$stepX) {
            [void]$colors.Add($Bitmap.GetPixel($x,$y).ToArgb())
        }
    }
    return ($colors.Count -ge 12)
}
function Save-Window([IntPtr]$Window,[string]$Name) {
    if ($Window -eq [IntPtr]::Zero -or -not [ChaosGui]::IsWindowVisible($Window)) { throw "Window missing: $Name" }
    [void][ChaosGui]::SetForegroundWindow($Window)
    [void][ChaosGui]::DwmFlush()
    Start-Sleep -Milliseconds 400
    $rect = [ChaosGui+Rect]::new()
    if (-not [ChaosGui]::GetWindowRect($Window,[ref]$rect)) { throw 'GetWindowRect failed' }
    $w = $rect.Right-$rect.Left; $h = $rect.Bottom-$rect.Top
    if ($w -lt 100 -or $h -lt 80) { throw "Invalid window bounds: $w x $h" }
    $bitmap = [Drawing.Bitmap]::new($w,$h,[Drawing.Imaging.PixelFormat]::Format32bppRgb)
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    try {
        $dc = $graphics.GetHdc()
        try { $ok = [ChaosGui]::PrintWindow($Window,$dc,2) }
        finally { $graphics.ReleaseHdc($dc) }
        if (-not $ok -or -not (Test-Image $bitmap)) {
            # Only crop the actual foreground application window; never capture
            # the entire desktop or a different application's window.
            if ([ChaosGui]::GetForegroundWindow() -ne $Window -or
                $rect.Left -lt 0 -or $rect.Top -lt 0 -or
                $rect.Right -gt [ChaosGui]::GetSystemMetrics(0) -or
                $rect.Bottom -gt [ChaosGui]::GetSystemMetrics(1)) { throw "No usable window capture for $Name" }
            $graphics.CopyFromScreen($rect.Left,$rect.Top,0,0,[Drawing.Size]::new($w,$h))
            if (-not (Test-Image $bitmap)) { throw "Blank window capture: $Name" }
        }
        $bitmap.Save((Join-Path $out $Name),[Drawing.Imaging.ImageFormat]::Png)
        Write-Host "Captured $Name ($w x $h)"
    } finally { $graphics.Dispose(); $bitmap.Dispose() }
}
function Show-Dialog($Process,[IntPtr]$Main,[string]$MenuLabel,[string]$Title,[string]$Name) {
    $command = [ChaosGui]::MenuCommand([ChaosGui]::GetMenu($Main),$MenuLabel)
    if ($command -eq 0 -or $command -eq [uint32]::MaxValue) { throw "Menu command unavailable: $MenuLabel" }
    if (-not [ChaosGui]::PostMessage($Main,0x111,[IntPtr]$command,[IntPtr]::Zero)) { throw "Cannot open $Title" }
    $dialog = Wait-Until { $h=[ChaosGui]::Find($Process.Id,'#32770',$Title); if($h -ne [IntPtr]::Zero){$h} } $Title
    Save-Window $dialog $Name
    [void][ChaosGui]::PostMessage($dialog,0x111,[IntPtr]2,[IntPtr]::Zero)
    [void](Wait-Until { [ChaosGui]::IsWindowEnabled($Main) } "close $Title")
}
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
    Set-Content (Join-Path $fixture '项目-2026.txt') 'Unicode filename'
    $zip = Join-Path $work 'example.zip'
    Compress-Archive -Path (Join-Path $fixture '*') -DestinationPath $zip
    foreach ($theme in @(@{Id=1;Name='main-light.png'},@{Id=2;Name='main-dark.png'})) {
        $ini = "[appearance]" + [Environment]::NewLine + "theme=$($theme.Id)" + [Environment]::NewLine + "follow=0" + [Environment]::NewLine
        [IO.File]::WriteAllText((Join-Path $work 'chaoszip.ini'),$ini,[Text.UTF8Encoding]::new($false))
        $process = Start-Process -FilePath (Join-Path $work 'chaos.zip.exe') -ArgumentList ('"'+$zip+'"') -WorkingDirectory $work -PassThru
        try {
            $main = Wait-Until {
                if ($process.HasExited) { throw "Application exited: $($process.ExitCode)" }
                $h=[ChaosGui]::Find($process.Id,'chaoszip.Main',$null)
                if($h -ne [IntPtr]::Zero){$h}
            } 'application main window'
            $list = [ChaosGui]::GetDlgItem($main,107)
            if ($list -eq [IntPtr]::Zero) { throw 'Archive ListView not found' }
            [void](Wait-Until { [ChaosGui]::IsWindowEnabled($list) -and [ChaosGui]::ListCount($list) -ge 4 } 'archive fixture loaded')
            $width = [Math]::Min(1100,[ChaosGui]::GetSystemMetrics(0)-40)
            $height = [Math]::Min(700,[ChaosGui]::GetSystemMetrics(1)-70)
            if($width -ge 780 -and $height -ge 450) { [void][ChaosGui]::SetWindowPos($main,[IntPtr]::Zero,20,20,$width,$height,0x40) }
            Save-Window $main $theme.Name
            if ($theme.Id -eq 1) {
                Show-Dialog $process $main 'Appearance...' 'Appearance' 'appearance.png'
                Show-Dialog $process $main 'Keyboard shortcuts...' 'Keyboard shortcuts' 'hotkeys.png'
            }
        } finally {
            if (-not $process.HasExited) {
                [void]$process.CloseMainWindow()
                if (-not $process.WaitForExit(5000)) { $process.Kill(); $process.WaitForExit() }
            }
            $process.Dispose()
        }
    }
} finally { Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue }
