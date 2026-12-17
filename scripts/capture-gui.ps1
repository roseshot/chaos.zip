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
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr hwnd,int command);
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(Point point);
    [DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr hwnd,uint flags);
    [StructLayout(LayoutKind.Sequential)] public struct Point { public int X,Y; public Point(int x,int y){X=x;Y=y;} }
    [DllImport("user32.dll")] public static extern bool RedrawWindow(IntPtr hwnd,IntPtr rect,IntPtr region,uint flags);
    public static bool IsUnobscured(IntPtr hwnd,Rect rect){
        foreach(int x in new[]{rect.Left+12,(rect.Left+rect.Right)/2,rect.Right-12})
            foreach(int y in new[]{rect.Top+12,(rect.Top+rect.Bottom)/2,rect.Bottom-12}){
                IntPtr hit=WindowFromPoint(new Point(x,y));
                if(hit!=hwnd && GetAncestor(hit,2)!=hwnd)return false;
            }
        return true;
    }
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
            if(name.ToString()==cls && (String.IsNullOrEmpty(title) || Title(h)==title)){result=h;return false;}
            return true;
        },IntPtr.Zero);
        return result;
    }
    public static string Describe(uint process) {
        var output=new StringBuilder();
        EnumWindows((h,l)=>{
            uint pid;GetWindowThreadProcessId(h,out pid);
            if(pid!=process)return true;
            var name=new StringBuilder(256);GetClassName(h,name,name.Capacity);
            Rect rect;GetWindowRect(h,out rect);
            output.AppendLine(String.Format("hwnd=0x{0:X} visible={1} enabled={2} class={3} title={4} bounds={5},{6},{7},{8}",
                h.ToInt64(),IsWindowVisible(h),IsWindowEnabled(h),name,Title(h),rect.Left,rect.Top,rect.Right,rect.Bottom));
            return true;
        },IntPtr.Zero);
        return output.Length==0?"No top-level windows on the capture thread's desktop.":output.ToString();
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
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent,IntPtr after,string className,string title);
    public static long TabCount(IntPtr tabs) {
        IntPtr count;
        if(SendMessageTimeout(tabs,0x1304,IntPtr.Zero,IntPtr.Zero,2,1000,out count)==IntPtr.Zero)return -1;
        return count.ToInt64();
    }
    public static long TabSelected(IntPtr tabs) {
        IntPtr index;
        if(SendMessageTimeout(tabs,0x130B,IntPtr.Zero,IntPtr.Zero,2,1000,out index)==IntPtr.Zero)return -1;
        return index.ToInt64();
    }
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr hwnd,ref Point point);
    public static int ColumnWidth(IntPtr list,int column) {
        IntPtr width;
        if(SendMessageTimeout(list,0x101D,(IntPtr)column,IntPtr.Zero,2,1000,out width)==IntPtr.Zero)return 0;
        return width.ToInt32();
    }
    public static int FirstRowY(IntPtr list) {
        IntPtr header;
        if(SendMessageTimeout(list,0x101F,IntPtr.Zero,IntPtr.Zero,2,1000,out header)==IntPtr.Zero)return -1;
        Rect rect; var origin=new Point(0,0);
        if(!GetWindowRect(header,out rect)||!ClientToScreen(list,ref origin))return -1;
        return rect.Bottom-origin.Y;
    }
    public static bool ClickCell(IntPtr list,int x,int y) {
        IntPtr result, point=(IntPtr)((y<<16)|(x&0xffff));
        return SendMessageTimeout(list,0x0201,(IntPtr)1,point,2,10000,out result)!=IntPtr.Zero &&
               SendMessageTimeout(list,0x0202,IntPtr.Zero,point,2,10000,out result)!=IntPtr.Zero;
    }
    public static bool HasFileImages(IntPtr list) {
        IntPtr images;
        return SendMessageTimeout(list,0x1002,(IntPtr)1,IntPtr.Zero,2,1000,out images)!=IntPtr.Zero && images!=IntPtr.Zero;
    }
    public static bool HasAppIcon(IntPtr hwnd) {
        IntPtr icon;
        if(SendMessageTimeout(hwnd,0x007F,IntPtr.Zero,IntPtr.Zero,2,1000,out icon)!=IntPtr.Zero && icon!=IntPtr.Zero)return true;
        // Class icons are used when WM_GETICON has no explicit per-window icon.
        return GetClassLongPtr(hwnd,-14)!=IntPtr.Zero;
    }
    [DllImport("user32.dll",EntryPoint="GetClassLongPtrW")] private static extern IntPtr GetClassLongPtr(IntPtr hwnd,int index);
    public static long ListCount(IntPtr list) {
        IntPtr count;
        if(SendMessageTimeout(list,0x1004,IntPtr.Zero,IntPtr.Zero,2,1000,out count)==IntPtr.Zero)return -1;
        return count.ToInt64();
    }
}
'@
[void][ChaosGui]::SetProcessDpiAwarenessContext([IntPtr](-4))
function Wait-Until([scriptblock]$Condition, [string]$Description) {
    $deadline = [DateTime]::UtcNow.AddSeconds(60)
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
    [void][ChaosGui]::ShowWindowAsync($Window,5)
    [void][ChaosGui]::SetWindowPos($Window,[IntPtr](-1),0,0,0,0,0x53)
    $activated = [ChaosGui]::SetForegroundWindow($Window)
    [void][ChaosGui]::RedrawWindow($Window,[IntPtr]::Zero,[IntPtr]::Zero,0x185)
    [void][ChaosGui]::DwmFlush()
    Start-Sleep -Milliseconds 400
    Write-Host "Capture $Name (foreground activation: $activated)"
    $rect = [ChaosGui+Rect]::new()
    if (-not [ChaosGui]::GetWindowRect($Window,[ref]$rect)) { throw 'GetWindowRect failed' }
    $w = $rect.Right-$rect.Left; $h = $rect.Bottom-$rect.Top
    if ($w -lt 100 -or $h -lt 80) { throw "Invalid window bounds: $w x $h" }
    $bitmap = [Drawing.Bitmap]::new($w,$h,[Drawing.Imaging.PixelFormat]::Format32bppRgb)
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    try {
        # Prefer an unobscured screen crop. ARM64 foreground activation can
        # fail even when the window exists on an interactive desktop.
        $method = ''
        if ($rect.Left -ge 0 -and $rect.Top -ge 0 -and
            $rect.Right -le [ChaosGui]::GetSystemMetrics(0) -and
            $rect.Bottom -le [ChaosGui]::GetSystemMetrics(1) -and
            [ChaosGui]::IsUnobscured($Window,$rect)) {
            try {
                $graphics.CopyFromScreen($rect.Left,$rect.Top,0,0,[Drawing.Size]::new($w,$h))
                if (Test-Image $bitmap) { $method = 'screen crop' }
            } catch { Write-Host "Screen copy unavailable: $($_.Exception.Message)" }
        }
        if (-not $method) {
            $graphics.Clear([Drawing.Color]::Black)
            $dc = $graphics.GetHdc()
            try { $ok = [ChaosGui]::PrintWindow($Window,$dc,2) }
            finally { $graphics.ReleaseHdc($dc) }
            if ($ok -and (Test-Image $bitmap)) { $method = 'PrintWindow' }
        }
        if (-not $method) { throw "No nonblank, application-owned capture for $Name" }
        Write-Host "Capture method: $method"
        $bitmap.Save((Join-Path $out $Name),[Drawing.Imaging.ImageFormat]::Png)
        Write-Host "Captured $Name ($w x $h)"
    } finally {
        $graphics.Dispose(); $bitmap.Dispose()
        [void][ChaosGui]::SetWindowPos($Window,[IntPtr](-2),0,0,0,0,0x13)
    }
}
function Invoke-Menu([IntPtr]$Main,[string]$Label) {
    $command = [ChaosGui]::MenuCommand([ChaosGui]::GetMenu($Main),$Label)
    if ($command -eq 0 -or $command -eq [uint32]::MaxValue) { throw "Menu command unavailable: $Label" }
    if (-not [ChaosGui]::PostMessage($Main,0x111,[IntPtr]$command,[IntPtr]::Zero)) { throw "Cannot invoke $Label" }
}
function Test-SizeUnits([IntPtr]$List,[string]$Config) {
    $x = [ChaosGui]::ColumnWidth($List,0) + [int]([ChaosGui]::ColumnWidth($List,1)/2)
    $packedX = [ChaosGui]::ColumnWidth($List,0) + [ChaosGui]::ColumnWidth($List,1) + [ChaosGui]::ColumnWidth($List,2) + [int]([ChaosGui]::ColumnWidth($List,3)/2)
    $first = [ChaosGui]::FirstRowY($List)
    if ($first -lt 0 -or $x -le 0) { throw 'Cannot locate size cells' }
    # Folders precede files. Find the first regular-file row by clicking the
    # Size column; folder cells must not change the preference.
    $hit = -1
    for ($y=$first+3; $y -lt $first+100; $y+=5) {
        if (-not [ChaosGui]::ClickCell($List,$x,$y)) { throw 'Size click failed' }
        if ((Get-Content $Config -Raw) -match '(?m)^size_base=1000\r?
    # Exercise actual native controls and menu commands, independent of foreground focus.
    $tabs = [ChaosGui]::FindWindowEx($Main,[IntPtr]::Zero,'SysTabControl32',$null)
    if ($tabs -eq [IntPtr]::Zero) { throw 'Native tab control missing' }
    $entries = [ChaosGui]::ListCount($List)
    if ([ChaosGui]::TabCount($tabs) -ne 1 -or $entries -lt 4) { throw 'Unexpected initial tab state' }
    Invoke-Menu $Main 'New tab'
    [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 2 -and [ChaosGui]::TabSelected($tabs) -eq 1 -and [ChaosGui]::ListCount($List) -eq 0 } 'new empty tab')
    Invoke-Menu $Main 'Previous tab'
    [void](Wait-Until { [ChaosGui]::TabSelected($tabs) -eq 0 -and [ChaosGui]::ListCount($List) -eq $entries } 'restore archive tab')
    Save-Window $Main 'tabs.png'
    Invoke-Menu $Main 'Next tab'
    [void](Wait-Until { [ChaosGui]::TabSelected($tabs) -eq 1 -and [ChaosGui]::ListCount($List) -eq 0 } 'next empty tab')
    Invoke-Menu $Main 'Close tab'
    [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 1 -and [ChaosGui]::TabSelected($tabs) -eq 0 -and [ChaosGui]::ListCount($List) -eq $entries } 'close tab and restore archive')
    Write-Host 'Native tab open/switch/close smoke test passed.'
}
function Test-SingleInstance([IntPtr]$Main,[IntPtr]$List,[string]$Exe,[string]$Archive) {
    $tabs = [ChaosGui]::FindWindowEx($Main,[IntPtr]::Zero,'SysTabControl32',$null)
    $relay = Start-Process -FilePath $Exe -ArgumentList ('"'+$Archive+'"') -PassThru
    try {
        if (-not $relay.WaitForExit(20000)) { throw 'Second launch did not forward and exit' }
        if ($relay.ExitCode -ne 0) { throw "Single-instance relay failed: $($relay.ExitCode)" }
        [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 2 -and [ChaosGui]::TabSelected($tabs) -eq 1 -and [ChaosGui]::IsWindowEnabled($List) -and [ChaosGui]::ListCount($List) -ge 4 } 'external launch opens second tab')
        Invoke-Menu $Main 'Close tab'
        [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 1 -and [ChaosGui]::ListCount($List) -ge 4 } 'close relayed archive')
        Write-Host 'Single-instance process forwarding passed.'
    } finally {
        if (-not $relay.HasExited) { $relay.Kill(); $relay.WaitForExit() }
        $relay.Dispose()
    }
}
function Test-MultipleInstances([string]$Exe,[string]$Archive,[string]$OtherArchive) {
    $processes = [Collections.Generic.List[Diagnostics.Process]]::new()
    try {
        foreach ($path in @($Archive,$OtherArchive)) {
            $p = Start-Process -FilePath $Exe -ArgumentList ('"'+$path+'"') -PassThru
            $processes.Add($p)
            $main = Wait-Until {
                if ($p.HasExited) { throw "Independent process exited: $($p.ExitCode)" }
                $h = [ChaosGui]::Find($p.Id,'chaoszip.Main','chaos.zip')
                if ($h -ne [IntPtr]::Zero) { $h }
            } 'independent process window'
            $list = [ChaosGui]::GetDlgItem($main,107)
            $tabs = [ChaosGui]::FindWindowEx($main,[IntPtr]::Zero,'SysTabControl32',$null)
            [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 1 -and [ChaosGui]::IsWindowEnabled($list) -and [ChaosGui]::ListCount($list) -ge 4 } 'independent archive loaded')
        }
        if ($processes[0].Id -eq $processes[1].Id -or $processes[0].HasExited -or $processes[1].HasExited) {
            throw 'Expected two live, independent processes'
        }
        Write-Host 'Multi-instance process isolation passed.'
    } finally {
        foreach ($p in $processes) {
            if (-not $p.HasExited) {
                [void]$p.CloseMainWindow()
                if (-not $p.WaitForExit(5000)) { $p.Kill(); $p.WaitForExit() }
            }
            $p.Dispose()
        }
    }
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
    # Include a multi-MiB fixture so screenshots demonstrate readable units.
    [IO.File]::WriteAllBytes((Join-Path $fixture 'sample.bin'),[byte[]]::new(1572864))
    $zip = Join-Path $work 'example.zip'
    Compress-Archive -Path (Join-Path $fixture '*') -DestinationPath $zip
    $secondZip = Join-Path $work 'second archive 中文.zip'
    Copy-Item $zip $secondZip
    foreach ($theme in @(@{Id=1;Name='main-light.png'},@{Id=2;Name='main-dark.png'})) {
        $ini = "[general]`nsingle_instance=1`n[appearance]`ntheme=$($theme.Id)`nfollow=0`n"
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
            [void](Wait-Until { [ChaosGui]::IsWindowEnabled($list) -and [ChaosGui]::ListCount($list) -ge 4 } 'archive fixture loaded')
            Write-Host "Fixture entry count: $([ChaosGui]::ListCount($list))"
            if (-not [ChaosGui]::HasFileImages($list) -or -not [ChaosGui]::HasAppIcon($main)) { throw 'Native icon resources missing' }
            $width = [Math]::Min(1100,[ChaosGui]::GetSystemMetrics(0)-40)
            $height = [Math]::Min(700,[ChaosGui]::GetSystemMetrics(1)-70)
            if($width -ge 780 -and $height -ge 450) { [void][ChaosGui]::SetWindowPos($main,[IntPtr]::Zero,20,20,$width,$height,0x40) }
            Save-Window $main $theme.Name
            if ($theme.Id -eq 1) {
                Show-Dialog $process $main 'Appearance...' 'Appearance' 'appearance.png'
                Show-Dialog $process $main 'Keyboard shortcuts...' 'Keyboard shortcuts' 'hotkeys.png'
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
    [IO.File]::WriteAllText((Join-Path $work 'chaoszip.ini'),"[general]`nsingle_instance=0`n",[Text.UTF8Encoding]::new($false))
    Test-MultipleInstances (Join-Path $work 'chaos.zip.exe') $zip $secondZip
} finally { Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue }
) { $hit=$y; break }
    }
    if ($hit -lt 0) { throw 'Clicking Size did not switch to SI' }
    if (-not [ChaosGui]::ClickCell($List,$packedX,$hit)) { throw 'Packed click failed' }
    if ((Get-Content $Config -Raw) -notmatch '(?m)^size_base=1024\r?
    # Exercise actual native controls and menu commands, independent of foreground focus.
    $tabs = [ChaosGui]::FindWindowEx($Main,[IntPtr]::Zero,'SysTabControl32',$null)
    if ($tabs -eq [IntPtr]::Zero) { throw 'Native tab control missing' }
    $entries = [ChaosGui]::ListCount($List)
    if ([ChaosGui]::TabCount($tabs) -ne 1 -or $entries -lt 4) { throw 'Unexpected initial tab state' }
    Invoke-Menu $Main 'New tab'
    [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 2 -and [ChaosGui]::TabSelected($tabs) -eq 1 -and [ChaosGui]::ListCount($List) -eq 0 } 'new empty tab')
    Invoke-Menu $Main 'Previous tab'
    [void](Wait-Until { [ChaosGui]::TabSelected($tabs) -eq 0 -and [ChaosGui]::ListCount($List) -eq $entries } 'restore archive tab')
    Save-Window $Main 'tabs.png'
    Invoke-Menu $Main 'Next tab'
    [void](Wait-Until { [ChaosGui]::TabSelected($tabs) -eq 1 -and [ChaosGui]::ListCount($List) -eq 0 } 'next empty tab')
    Invoke-Menu $Main 'Close tab'
    [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 1 -and [ChaosGui]::TabSelected($tabs) -eq 0 -and [ChaosGui]::ListCount($List) -eq $entries } 'close tab and restore archive')
    Write-Host 'Native tab open/switch/close smoke test passed.'
}
function Test-SingleInstance([IntPtr]$Main,[IntPtr]$List,[string]$Exe,[string]$Archive) {
    $tabs = [ChaosGui]::FindWindowEx($Main,[IntPtr]::Zero,'SysTabControl32',$null)
    $relay = Start-Process -FilePath $Exe -ArgumentList ('"'+$Archive+'"') -PassThru
    try {
        if (-not $relay.WaitForExit(20000)) { throw 'Second launch did not forward and exit' }
        if ($relay.ExitCode -ne 0) { throw "Single-instance relay failed: $($relay.ExitCode)" }
        [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 2 -and [ChaosGui]::TabSelected($tabs) -eq 1 -and [ChaosGui]::IsWindowEnabled($List) -and [ChaosGui]::ListCount($List) -ge 4 } 'external launch opens second tab')
        Invoke-Menu $Main 'Close tab'
        [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 1 -and [ChaosGui]::ListCount($List) -ge 4 } 'close relayed archive')
        Write-Host 'Single-instance process forwarding passed.'
    } finally {
        if (-not $relay.HasExited) { $relay.Kill(); $relay.WaitForExit() }
        $relay.Dispose()
    }
}
function Test-MultipleInstances([string]$Exe,[string]$Archive,[string]$OtherArchive) {
    $processes = [Collections.Generic.List[Diagnostics.Process]]::new()
    try {
        foreach ($path in @($Archive,$OtherArchive)) {
            $p = Start-Process -FilePath $Exe -ArgumentList ('"'+$path+'"') -PassThru
            $processes.Add($p)
            $main = Wait-Until {
                if ($p.HasExited) { throw "Independent process exited: $($p.ExitCode)" }
                $h = [ChaosGui]::Find($p.Id,'chaoszip.Main','chaos.zip')
                if ($h -ne [IntPtr]::Zero) { $h }
            } 'independent process window'
            $list = [ChaosGui]::GetDlgItem($main,107)
            $tabs = [ChaosGui]::FindWindowEx($main,[IntPtr]::Zero,'SysTabControl32',$null)
            [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 1 -and [ChaosGui]::IsWindowEnabled($list) -and [ChaosGui]::ListCount($list) -ge 4 } 'independent archive loaded')
        }
        if ($processes[0].Id -eq $processes[1].Id -or $processes[0].HasExited -or $processes[1].HasExited) {
            throw 'Expected two live, independent processes'
        }
        Write-Host 'Multi-instance process isolation passed.'
    } finally {
        foreach ($p in $processes) {
            if (-not $p.HasExited) {
                [void]$p.CloseMainWindow()
                if (-not $p.WaitForExit(5000)) { $p.Kill(); $p.WaitForExit() }
            }
            $p.Dispose()
        }
    }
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
    # Include a multi-MiB fixture so screenshots demonstrate readable units.
    [IO.File]::WriteAllBytes((Join-Path $fixture 'sample.bin'),[byte[]]::new(1572864))
    $zip = Join-Path $work 'example.zip'
    Compress-Archive -Path (Join-Path $fixture '*') -DestinationPath $zip
    $secondZip = Join-Path $work 'second archive 中文.zip'
    Copy-Item $zip $secondZip
    foreach ($theme in @(@{Id=1;Name='main-light.png'},@{Id=2;Name='main-dark.png'})) {
        $ini = "[general]`nsingle_instance=1`n[appearance]`ntheme=$($theme.Id)`nfollow=0`n"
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
            [void](Wait-Until { [ChaosGui]::IsWindowEnabled($list) -and [ChaosGui]::ListCount($list) -ge 4 } 'archive fixture loaded')
            Write-Host "Fixture entry count: $([ChaosGui]::ListCount($list))"
            $width = [Math]::Min(1100,[ChaosGui]::GetSystemMetrics(0)-40)
            $height = [Math]::Min(700,[ChaosGui]::GetSystemMetrics(1)-70)
            if($width -ge 780 -and $height -ge 450) { [void][ChaosGui]::SetWindowPos($main,[IntPtr]::Zero,20,20,$width,$height,0x40) }
            Save-Window $main $theme.Name
            if ($theme.Id -eq 1) {
                Show-Dialog $process $main 'Appearance...' 'Appearance' 'appearance.png'
                Show-Dialog $process $main 'Keyboard shortcuts...' 'Keyboard shortcuts' 'hotkeys.png'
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
    [IO.File]::WriteAllText((Join-Path $work 'chaoszip.ini'),"[general]`nsingle_instance=0`n",[Text.UTF8Encoding]::new($false))
    Test-MultipleInstances (Join-Path $work 'chaos.zip.exe') $zip $secondZip
} finally { Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue }
) { throw 'Clicking Packed did not restore IEC' }
    Write-Host 'Size/Packed cell click and persistence test passed.'
}
function Test-Tabs([IntPtr]$Main,[IntPtr]$List) {
    # Exercise actual native controls and menu commands, independent of foreground focus.
    $tabs = [ChaosGui]::FindWindowEx($Main,[IntPtr]::Zero,'SysTabControl32',$null)
    if ($tabs -eq [IntPtr]::Zero) { throw 'Native tab control missing' }
    $entries = [ChaosGui]::ListCount($List)
    if ([ChaosGui]::TabCount($tabs) -ne 1 -or $entries -lt 4) { throw 'Unexpected initial tab state' }
    Invoke-Menu $Main 'New tab'
    [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 2 -and [ChaosGui]::TabSelected($tabs) -eq 1 -and [ChaosGui]::ListCount($List) -eq 0 } 'new empty tab')
    Invoke-Menu $Main 'Previous tab'
    [void](Wait-Until { [ChaosGui]::TabSelected($tabs) -eq 0 -and [ChaosGui]::ListCount($List) -eq $entries } 'restore archive tab')
    Save-Window $Main 'tabs.png'
    Invoke-Menu $Main 'Next tab'
    [void](Wait-Until { [ChaosGui]::TabSelected($tabs) -eq 1 -and [ChaosGui]::ListCount($List) -eq 0 } 'next empty tab')
    Invoke-Menu $Main 'Close tab'
    [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 1 -and [ChaosGui]::TabSelected($tabs) -eq 0 -and [ChaosGui]::ListCount($List) -eq $entries } 'close tab and restore archive')
    Write-Host 'Native tab open/switch/close smoke test passed.'
}
function Test-SingleInstance([IntPtr]$Main,[IntPtr]$List,[string]$Exe,[string]$Archive) {
    $tabs = [ChaosGui]::FindWindowEx($Main,[IntPtr]::Zero,'SysTabControl32',$null)
    $relay = Start-Process -FilePath $Exe -ArgumentList ('"'+$Archive+'"') -PassThru
    try {
        if (-not $relay.WaitForExit(20000)) { throw 'Second launch did not forward and exit' }
        if ($relay.ExitCode -ne 0) { throw "Single-instance relay failed: $($relay.ExitCode)" }
        [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 2 -and [ChaosGui]::TabSelected($tabs) -eq 1 -and [ChaosGui]::IsWindowEnabled($List) -and [ChaosGui]::ListCount($List) -ge 4 } 'external launch opens second tab')
        Invoke-Menu $Main 'Close tab'
        [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 1 -and [ChaosGui]::ListCount($List) -ge 4 } 'close relayed archive')
        Write-Host 'Single-instance process forwarding passed.'
    } finally {
        if (-not $relay.HasExited) { $relay.Kill(); $relay.WaitForExit() }
        $relay.Dispose()
    }
}
function Test-MultipleInstances([string]$Exe,[string]$Archive,[string]$OtherArchive) {
    $processes = [Collections.Generic.List[Diagnostics.Process]]::new()
    try {
        foreach ($path in @($Archive,$OtherArchive)) {
            $p = Start-Process -FilePath $Exe -ArgumentList ('"'+$path+'"') -PassThru
            $processes.Add($p)
            $main = Wait-Until {
                if ($p.HasExited) { throw "Independent process exited: $($p.ExitCode)" }
                $h = [ChaosGui]::Find($p.Id,'chaoszip.Main','chaos.zip')
                if ($h -ne [IntPtr]::Zero) { $h }
            } 'independent process window'
            $list = [ChaosGui]::GetDlgItem($main,107)
            $tabs = [ChaosGui]::FindWindowEx($main,[IntPtr]::Zero,'SysTabControl32',$null)
            [void](Wait-Until { [ChaosGui]::TabCount($tabs) -eq 1 -and [ChaosGui]::IsWindowEnabled($list) -and [ChaosGui]::ListCount($list) -ge 4 } 'independent archive loaded')
        }
        if ($processes[0].Id -eq $processes[1].Id -or $processes[0].HasExited -or $processes[1].HasExited) {
            throw 'Expected two live, independent processes'
        }
        Write-Host 'Multi-instance process isolation passed.'
    } finally {
        foreach ($p in $processes) {
            if (-not $p.HasExited) {
                [void]$p.CloseMainWindow()
                if (-not $p.WaitForExit(5000)) { $p.Kill(); $p.WaitForExit() }
            }
            $p.Dispose()
        }
    }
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
    # Include a multi-MiB fixture so screenshots demonstrate readable units.
    [IO.File]::WriteAllBytes((Join-Path $fixture 'sample.bin'),[byte[]]::new(1572864))
    $zip = Join-Path $work 'example.zip'
    Compress-Archive -Path (Join-Path $fixture '*') -DestinationPath $zip
    $secondZip = Join-Path $work 'second archive 中文.zip'
    Copy-Item $zip $secondZip
    foreach ($theme in @(@{Id=1;Name='main-light.png'},@{Id=2;Name='main-dark.png'})) {
        $ini = "[general]`nsingle_instance=1`n[appearance]`ntheme=$($theme.Id)`nfollow=0`n"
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
            [void](Wait-Until { [ChaosGui]::IsWindowEnabled($list) -and [ChaosGui]::ListCount($list) -ge 4 } 'archive fixture loaded')
            Write-Host "Fixture entry count: $([ChaosGui]::ListCount($list))"
            $width = [Math]::Min(1100,[ChaosGui]::GetSystemMetrics(0)-40)
            $height = [Math]::Min(700,[ChaosGui]::GetSystemMetrics(1)-70)
            if($width -ge 780 -and $height -ge 450) { [void][ChaosGui]::SetWindowPos($main,[IntPtr]::Zero,20,20,$width,$height,0x40) }
            Save-Window $main $theme.Name
            if ($theme.Id -eq 1) {
                Show-Dialog $process $main 'Appearance...' 'Appearance' 'appearance.png'
                Show-Dialog $process $main 'Keyboard shortcuts...' 'Keyboard shortcuts' 'hotkeys.png'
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
    [IO.File]::WriteAllText((Join-Path $work 'chaoszip.ini'),"[general]`nsingle_instance=0`n",[Text.UTF8Encoding]::new($false))
    Test-MultipleInstances (Join-Path $work 'chaos.zip.exe') $zip $secondZip
} finally { Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue }
