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
