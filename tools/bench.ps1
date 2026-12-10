# Measures click-to-menu time for folders with 50 / 500 / 5000 items, plus a
# small mixed folder of programs and shortcuts (icons that need real work).
#
#   pwsh tools\bench.ps1 [-Runs 15]
#
# Each run starts FolderMenu.exe like a pinned shortcut would, with
# FOLDERMENU_TRACE=1 (log timings) and FOLDERMENU_AUTOCLOSE=1 (close the menu
# as soon as it is on screen with all its icons). Menus flash briefly while this runs.
#
#   resident = a resident instance is running and the stub only forwards
#   fallback = no resident: the stub process does everything itself
#
# "total" is process creation (GetProcessTimes) -> menu on screen and idle.
param(
    [int]$Runs = 15,
    [string]$Exe = (Join-Path $PSScriptRoot '..\bin\FolderMenu.exe')
)

$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$root = Join-Path $env:TEMP 'FolderMenuBench'
$log = Join-Path $env:TEMP 'FolderMenu.trace.log'
$sizes = 50, 500, 5000
$exts = '.txt', '.pdf', '.docx', '.png', '.zip', '.mp3'

foreach ($n in $sizes) {
    $dir = Join-Path $root $n
    if (Test-Path $dir) { continue }
    Write-Host "Creating test folder with $n items..."
    New-Item -ItemType Directory $dir | Out-Null
    $folders = [int]($n / 10)
    foreach ($i in 1..$folders) { [IO.Directory]::CreateDirectory((Join-Path $dir "Folder $i")) | Out-Null }
    foreach ($i in 1..($n - $folders)) {
        [IO.File]::WriteAllBytes((Join-Path $dir ("File $i" + $exts[$i % $exts.Count])), [byte[]]@())
    }
}

# A small folder the way people actually use this: programs, shortcuts, documents.
$mixed = Join-Path $root 'mixed'
if (-not (Test-Path $mixed)) {
    Write-Host 'Creating mixed test folder (exe, shortcuts, documents)...'
    New-Item -ItemType Directory $mixed, (Join-Path $mixed 'Projects'), (Join-Path $mixed 'Photos & Videos') | Out-Null
    Copy-Item "$env:WINDIR\System32\notepad.exe", "$env:WINDIR\regedit.exe" $mixed -ErrorAction SilentlyContinue
    $ws = New-Object -ComObject WScript.Shell
    foreach ($t in @(@('Calculator', 'calc.exe'), @('Command Prompt', 'cmd.exe'), @('Task Manager', 'taskmgr.exe'), @('Control Panel', 'control.exe'))) {
        $l = $ws.CreateShortcut((Join-Path $mixed ($t[0] + '.lnk'))); $l.TargetPath = "$env:WINDIR\System32\$($t[1])"; $l.Save()
    }
    Get-ChildItem "$env:ProgramData\Microsoft\Windows\Start Menu\Programs" -Filter *.lnk -Recurse -ErrorAction SilentlyContinue |
        Select-Object -First 6 | Copy-Item -Destination $mixed
    "[InternetShortcut]`r`nURL=https://example.com/" | Set-Content (Join-Path $mixed 'Example site.url') -Encoding ascii
    foreach ($f in 'Notes.txt', 'Report 2.pdf', 'Report 10.pdf', 'Budget.xlsx', 'Letter.docx', 'Photo.jpg', 'Archive.zip', 'Song.mp3', 'script.ps1', 'readme') {
        [IO.File]::WriteAllBytes((Join-Path $mixed $f), [byte[]]@())
    }
}
$dirs = @($mixed) + ($sizes | ForEach-Object { Join-Path $root $_ })

function Invoke-Stub([string]$Dir) {
    $p = Start-Process -FilePath $Exe -ArgumentList "`"$Dir`"" -PassThru
    if (-not $p.WaitForExit(5000)) { $p.Kill(); Write-Warning "stub did not exit for $Dir" }
}

function Stop-Resident { Start-Process -FilePath $Exe -ArgumentList '/quit' -Wait }

$env:FOLDERMENU_TRACE = '1'
$env:FOLDERMENU_AUTOCLOSE = '1'
Stop-Resident
Remove-Item $log -ErrorAction SilentlyContinue

# Fallback path: no resident, and don't let the stub start one.
$env:FOLDERMENU_NORESIDENT = '1'
foreach ($d in $dirs) {
    foreach ($i in 1..$Runs) { Invoke-Stub $d }
}
Remove-Item Env:FOLDERMENU_NORESIDENT

# Resident path.
Start-Process -FilePath $Exe -ArgumentList '/resident'
Start-Sleep -Milliseconds 700
foreach ($d in $dirs) {
    foreach ($i in 1..$Runs) {
        Invoke-Stub $d
        Start-Sleep -Milliseconds 250   # let the resident show + close the menu
    }
}
Start-Sleep -Milliseconds 300
Stop-Resident
Remove-Item Env:FOLDERMENU_TRACE, Env:FOLDERMENU_AUTOCLOSE

function Median([double[]]$v) {
    $s = $v | Sort-Object
    if ($s.Count -eq 0) { return [double]::NaN }
    $s[[int][Math]::Floor(($s.Count - 1) / 2)]
}

$rows = foreach ($line in Get-Content $log) {
    if ($line -notmatch '\[(resident|fallback)\] items=(\d+)/(\d+)(.*) fg=(\d) path=(.*)$') { continue }
    $o = [ordered]@{ mode = $Matches[1]; shown = [int]$Matches[2]; items = [int]$Matches[3]; fg = [int]$Matches[5]; path = $Matches[6] }
    foreach ($m in [regex]::Matches($Matches[4], '(\w+)=(-?[\d.]+)')) {
        $o[$m.Groups[1].Value] = [double]$m.Groups[2].Value
    }
    [pscustomobject]$o
}

$rows | Group-Object mode, path | Sort-Object { $_.Group[0].mode }, { $_.Group[0].items } | ForEach-Object {
    $g = $_.Group
    # The first resident open of a folder still has icons to resolve; report it separately.
    $warm = @($g | Where-Object { $_.iconsPending -eq 0 })
    $first = @($g | Where-Object { $_.iconsPending -gt 0 })
    foreach ($set in @(@('cached', $warm), @('first open', $first))) {
        $r = $set[1]
        if ($r.Count -eq 0) { continue }
        '{0,-8} {1,-10} items={2,-5} shown={3,-4} runs={4,-3} startup={5,5:N1} enum={6,5:N2} sort={7,5:N2} build={8,5:N2} show={9,5:N1} | total med={10,5:N1} min={11,5:N1} max={12,5:N1} ms' -f `
            $g[0].mode, $set[0], $g[0].items, $g[0].shown, $r.Count, (Median $r.startup), (Median $r.enum), (Median $r.sort),
            (Median $r.build), (Median $r.show), (Median $r.total), (($r.total | Measure-Object -Minimum).Minimum), (($r.total | Measure-Object -Maximum).Maximum)
    }
}

$icons = Get-Content $log | Where-Object { $_ -match '\[icons\] resolved=(\d+) afterTrack=([\d.]+) total=([\d.]+)' } |
    ForEach-Object { [void]($_ -match 'resolved=(\d+) afterTrack=([\d.]+) total=([\d.]+)'); [pscustomobject]@{ n = [int]$Matches[1]; total = [double]$Matches[3] } }
if ($icons) {
    ''
    'Icons that were not cached (click -> last icon on screen):'
    $icons | Group-Object n | Sort-Object { [int]$_.Name } | ForEach-Object {
        '  {0,4} icons: med={1,6:N1} max={2,6:N1} ms  ({3} runs)' -f $_.Name, (Median $_.Group.total), (($_.Group.total | Measure-Object -Maximum).Maximum), $_.Count
    }
}
''
$stub = Get-Content $log | Where-Object { $_ -match '\[stub\]' } | Select-Object -Last 1
Write-Host "Last stub line: $stub"
Write-Host "All times in ms. Log: $log"
