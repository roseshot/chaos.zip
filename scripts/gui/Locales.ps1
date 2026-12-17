# Read the same locale descriptors and embedded messages as the C++ application.
function Get-ChaosLocaleCaptures([string]$Root) {
    $descriptors = Get-Content (Join-Path $Root 'src/i18n/locales.inc') -Encoding UTF8
    foreach ($line in $descriptors) {
        if ($line -notmatch '^CZ_LOCALE\(\w+, "([^"]+)", L"[^"]+", L"[^"]+", \d+, \d+, (true|false)\)$') { continue }
        $tag = $Matches[1]
        $rtl = $Matches[2] -eq 'true'
        if ($tag -eq 'en-US') { continue }
        $messages = Get-Content (Join-Path $Root "src/i18n/messages/$tag.inc") -Raw -Encoding UTF8
        $resources = Get-Content (Join-Path $Root "resources/locales/$tag.h") -Raw -Encoding UTF8
        $menu = [regex]::Match($messages, '(?m)^CZ_TEXT\(menu_appearance,\s*L"([^"]*)"\)')
        $caption = [regex]::Match($resources, '(?m)^#define CZ_DLG_appearance "([^"]*)"')
        if (-not $menu.Success -or -not $caption.Success) { throw "Missing appearance captions for $tag" }
        @{
            Id=1; Name="main-$tag.png"; Language=$tag; Rtl=$rtl
            Appearance=$caption.Groups[1].Value
            Menu=$menu.Groups[1].Value.Replace('&','').Split([string[]]@('\t'),[StringSplitOptions]::None)[0]
            Dialog="appearance-$tag.png"
        }
    }
}
