function Test-SizeUnits([IntPtr]$List,[string]$Config) {
    $x = [ChaosGui]::ColumnWidth($List,0) + [int]([ChaosGui]::ColumnWidth($List,1)/2)
    $packedX = [ChaosGui]::ColumnWidth($List,0) + [ChaosGui]::ColumnWidth($List,1) + [ChaosGui]::ColumnWidth($List,2) + [int]([ChaosGui]::ColumnWidth($List,3)/2)
    $first = [ChaosGui]::FirstRowY($List)
    if ($first -lt 0 -or $x -le 0) { throw 'Cannot locate size cells' }
    $hit = -1
    for ($y=$first+3; $y -lt $first+140; $y+=5) {
        if (-not [ChaosGui]::ClickCell($List,$x,$y)) { throw 'Size click could not be queued' }
        Start-Sleep -Milliseconds 250
        if ((Get-Content $Config -Raw) -match '(?m)^size_base=1000\r?$') { $hit=$y; break }
    }
    if ($hit -lt 0) { throw 'Clicking Size did not switch to SI' }
    if (-not [ChaosGui]::ClickCell($List,$packedX,$hit)) { throw 'Packed click failed' }
    [void](Wait-Until { (Get-Content $Config -Raw) -match '(?m)^size_base=1024\r?$' } 'click Packed and restore IEC')
    Write-Host 'Size/Packed cell click and persistence test passed.'
}
function Invoke-Menu([IntPtr]$Main,[string]$Label) {
    $command = [ChaosGui]::MenuCommand([ChaosGui]::GetMenu($Main),$Label)
    if ($command -eq 0 -or $command -eq [uint32]::MaxValue) { throw "Menu command unavailable: $Label" }
    if (-not [ChaosGui]::PostMessage($Main,0x111,[IntPtr]$command,[IntPtr]::Zero)) { throw "Cannot invoke $Label" }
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
function Show-Dialog($Process,[IntPtr]$Main,[string]$MenuLabel,[string]$Title,[string]$Name,[bool]$Rtl=$false) {
    $command = [ChaosGui]::MenuCommand([ChaosGui]::GetMenu($Main),$MenuLabel)
    if ($command -eq 0 -or $command -eq [uint32]::MaxValue) { throw "Menu command unavailable: $MenuLabel" }
    if (-not [ChaosGui]::PostMessage($Main,0x111,[IntPtr]$command,[IntPtr]::Zero)) { throw "Cannot open $Title" }
    $dialog = Wait-Until { $h=[ChaosGui]::Find($Process.Id,'#32770',$Title); if($h -ne [IntPtr]::Zero){$h} } $Title
    if ([ChaosGui]::IsMirrored($dialog) -ne $Rtl) { throw "Incorrect dialog direction: $Title" }
    Save-Window $dialog $Name
    [void][ChaosGui]::PostMessage($dialog,0x111,[IntPtr]2,[IntPtr]::Zero)
    [void](Wait-Until { [ChaosGui]::IsWindowEnabled($Main) } "close $Title")
}
