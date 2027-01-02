# Builds the firmware twice in the upstream CrossPoint desktop simulator and
# compares the rendered UI byte-for-byte:
#   A) upstream a61c79d, unmodified           (the parity reference)
#   B) upstream + patches/upstream-android.patch (the Android port's firmware edits)
#
# Both use the simulator's X4 Pro touch profile (SIMULATOR_DEVICE_X4_PRO, the
# closest match to the Android profile) and the same SD fixture, settings,
# scripted taps/swipes, and screenshots. Every screenshot's pixel payload must
# match and the CROSSPOINT_SIM_SCREEN_TEXT lines must be identical: the Android
# patches do not change what the firmware draws on a non-Android build.
#
# Requirements: PlatformIO (pio), MSYS2 UCRT64 gcc + SDL2 + OpenSSL (Windows),
# network access for the simulator repo and PlatformIO libraries.
#
#   .\tools\simulator_parity.ps1 [-KeepClones]
param([switch]$KeepClones)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$upstream = Join-Path $root 'upstream'
$work = Join-Path $env:TEMP 'crosspoint-sim-parity'
$simDir = Join-Path $work 'crosspoint-simulator'
$cleanDir = Join-Path $work 'upstream-clean'
$art = Join-Path $work 'artifacts'
$pio = (Get-Command pio -ErrorAction SilentlyContinue)?.Source
if (-not $pio) { $pio = Join-Path $env:USERPROFILE '.local\bin\pio.exe' }
if (-not (Test-Path $pio)) { throw 'PlatformIO not found (pio / %USERPROFILE%\.local\bin\pio.exe)' }
if (-not (Test-Path (Join-Path $upstream '.git'))) { throw 'upstream/ missing: run scripts/setup-upstream.ps1 first' }

New-Item -ItemType Directory -Path $work, $art -Force | Out-Null
if (-not (Test-Path $simDir)) {
  git clone --depth 1 https://github.com/crosspoint-reader/crosspoint-simulator.git $simDir | Out-Null
  git -C $simDir apply (Join-Path $root 'patches/simulator-host.patch')
}
if (-not (Test-Path $cleanDir)) {
  # Copy of the checkout with all Android patches reverted, so both builds see
  # the same generated sources and freeink-sdk submodule.
  robocopy $upstream $cleanDir /E /XD .pio .cache /NFL /NDL /NJH /NJS /NP | Out-Null
  git -C $cleanDir checkout -- .
}

function Write-LocalIni([string]$target) {
  $ini = Get-Content (Join-Path $simDir 'sample-platformio-windows.ini') -Raw
  $ini = $ini -replace 'simulator=https://github.com/crosspoint-reader/crosspoint-simulator', "simulator=symlink://$($simDir.Replace('\','/'))"
  $ini = $ini -replace '  -<platform/S31NimbleMemory\.cpp>', "  -<platform/S31NimbleMemory.cpp>`n  -<platform/S31StackWatchpoint.cpp>"
  $ini = $ini -replace '  -include stdint\.h', "  -include stdint.h`n  -include $((Join-Path $PSScriptRoot 'sim_win_time_compat.h').Replace('\','/'))"
  # A symlinked library is a .pio-link file, not a directory: point the extra
  # scripts at the checkout directly.
  $simPath = $simDir.Replace('\', '/')
  $ini = $ini -replace 'pre:\.pio/libdeps/\$PIOENV/simulator/skip_device_content_protection\.py', "pre:$simPath/skip_device_content_protection.py"
  $ini = $ini -replace 'post:\.pio/libdeps/\$PIOENV/simulator/run_simulator_project\.py', "post:$simPath/run_simulator_project.py"
  Set-Content (Join-Path $target 'platformio.local.ini') $ini -Encoding utf8
}
Write-LocalIni $upstream
Write-LocalIni $cleanDir

function Build-Sim([string]$dir) {
  $env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
  $env:PYTHONUTF8 = '1'
  $log = Join-Path $art ("build-" + (Split-Path $dir -Leaf) + '.log')
  & $pio run -e simulator_x4_pro --project-dir $dir *> $log
  if ($LASTEXITCODE -ne 0) { Get-Content $log | Select-String -Pattern 'error:|FAILED' | Select-Object -Last 15; throw "simulator build failed: $dir" }
  Join-Path $dir '.pio\build\simulator_x4_pro\program.exe'
}

function Run-Tour([string]$exe, [string]$tag, [string]$script, [string]$settings) {
  $sd = Join-Path $work "sd-$tag"
  $out = Join-Path $art $tag
  if (Test-Path $sd) { Remove-Item $sd -Recurse -Force }
  if (Test-Path $out) { Remove-Item $out -Recurse -Force }
  New-Item -ItemType Directory -Path "$sd\.crosspoint", "$sd\books", $out -Force | Out-Null
  Copy-Item (Join-Path $root 'books\alice-in-wonderland.epub'), (Join-Path $root 'books\tables-demo.epub'),
            (Join-Path $root 'books\test-xtc.xtc'), (Join-Path $root 'books\test-text.txt') "$sd\books\"
  Set-Content "$sd\.crosspoint\settings.json" $settings -Encoding ascii
  Set-Content "$sd\.crosspoint\state.json" '{"openEpubPath":"","showBootScreen":false}' -Encoding ascii
  $env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
  $env:SDL_VIDEODRIVER = 'dummy'
  $env:CROSSPOINT_SIM_SD = $sd
  $env:CROSSPOINT_SIM_SCREEN_TEXT = '1'
  $env:CROSSPOINT_SIM_INPUT_SCRIPT = $script.Replace('$ART', $out.Replace('\','/'))
  $log = Join-Path $art "$tag.log"
  $p = Start-Process -FilePath $exe -WorkingDirectory (Split-Path $exe) -RedirectStandardOutput $log -RedirectStandardError "$log.err" -PassThru -NoNewWindow
  if (-not $p.WaitForExit(60000)) { $p.Kill(); throw "simulator timeout: $tag" }
  Get-Content "$log.err" | Select-String -Pattern '\[SIM\] SCREEN:' | ForEach-Object { $_.Line -replace '^\[SIM\] SCREEN: ', '' } | Set-Content (Join-Path $art "$tag.screens.txt")
}

$cleanExe = Build-Sim $cleanDir
$patchedExe = Build-Sim $upstream

$day = '{"uiTheme":1,"sleepScreen":0,"orientation":0,"screenInverted":0,"showHiddenFiles":0,"refreshFrequency":3,"language":0,"clockTimezone":255}'
$night = $day -replace '"screenInverted":0','"screenInverted":1'
# Logical 480x800 coordinates. Library rows: XTC=180, txt=235, Alice=290, Tables=345.
$tours = @{
  nav = '1400:SHOT:$ART/01-home.bmp;1800:TAP:240,420;3200:SHOT:$ART/02-library.bmp;3600:BACK;4400:TAP:240,562;5800:SHOT:$ART/03-settings.bmp;6200:TAP:240,150;7600:SHOT:$ART/04-system.bmp;8000:BACK;8600:BACK;9400:TAP:240,490;10800:SHOT:$ART/05-filetransfer.bmp;11200:BACK;12200:TAP:240,345;13600:SHOT:$ART/06-filebrowser.bmp;14000:QUIT'
  reader = '1400:SHOT:$ART/01-home.bmp;1800:TAP:240,420;3200:SHOT:$ART/02-library.bmp;3600:TAP:240,290;5600:SHOT:$ART/03-reader.bmp;6000:TAP:240,400;6800:SHOT:$ART/04-reader-toolbar.bmp;7200:SWIPE:400,600,80,600,220;8600:SHOT:$ART/05-reader-nextpage.bmp;9000:QUIT'
}

$failed = 0
foreach ($tour in $tours.Keys) {
  Run-Tour $cleanExe "clean-$tour" $tours[$tour] $day
  Run-Tour $patchedExe "patched-$tour" $tours[$tour] $day
  foreach ($f in Get-ChildItem (Join-Path $art "clean-$tour") -Filter *.bmp | Sort-Object Name) {
    $other = Join-Path $art "patched-$tour\$($f.Name)"
    if (-not (Test-Path $other)) { "MISSING $($f.Name)"; $failed++; continue }
    $a = [IO.File]::ReadAllBytes($f.FullName); $b = [IO.File]::ReadAllBytes($other)
    $ha = (Get-FileHash -InputStream ([IO.MemoryStream]::new($a, 54, $a.Length - 54)) -Algorithm SHA256).Hash
    $hb = (Get-FileHash -InputStream ([IO.MemoryStream]::new($b, 54, $b.Length - 54)) -Algorithm SHA256).Hash
    $same = $ha -eq $hb
    if (-not $same) { $failed++ }
    "$tour $($f.Name): pixels identical=$same ($($ha.Substring(0,12)))"
  }
  $sa = Get-Content (Join-Path $art "clean-$tour.screens.txt"); $sb = Get-Content (Join-Path $art "patched-$tour.screens.txt")
  $sameText = -not (Compare-Object $sa $sb)
  if (-not $sameText) { $failed++ }
  "$tour screen text: identical=$sameText ($($sa.Count) frames)"
}
Run-Tour $cleanExe 'clean-night' $tours['nav'] $night
Run-Tour $patchedExe 'patched-night' $tours['nav'] $night
foreach ($f in Get-ChildItem (Join-Path $art 'clean-night') -Filter *.bmp | Sort-Object Name) {
  $a = [IO.File]::ReadAllBytes($f.FullName); $b = [IO.File]::ReadAllBytes((Join-Path $art "patched-night\$($f.Name)"))
  $ha = (Get-FileHash -InputStream ([IO.MemoryStream]::new($a, 54, $a.Length - 54)) -Algorithm SHA256).Hash
  $hb = (Get-FileHash -InputStream ([IO.MemoryStream]::new($b, 54, $b.Length - 54)) -Algorithm SHA256).Hash
  $same = $ha -eq $hb; if (-not $same) { $failed++ }
  "night $($f.Name): pixels identical=$same ($($ha.Substring(0,12)))"
}
if (-not $KeepClones) { }  # keep the clones: incremental rebuilds are fast
if ($failed -gt 0) { "PARITY FAILED: $failed mismatch(es)"; exit 1 }
"PARITY OK: all screenshots pixel-identical and screen text identical"
