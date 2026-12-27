# Clones the upstream CrossPoint Reader firmware at the pinned revision, checks
# out its freeink-sdk submodule, and applies the small Android portability
# patches kept in patches/upstream-android.patch.
#
#   .\scripts\setup-upstream.ps1
#
# Run from anywhere; the checkout lands in <repo>/upstream.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$upstream = Join-Path $root 'upstream'
$pin = 'a61c79d95d4a9d8c2784d4a848c7ba5b795b9864'   # crosspoint-reader/crosspoint-reader develop, 2026-12-26
$url = 'https://github.com/crosspoint-reader/crosspoint-reader.git'

if (-not (Test-Path (Join-Path $upstream '.git'))) {
  git clone $url $upstream
  git -C $upstream checkout $pin
  git -C $upstream submodule update --init --depth 1 freeink-sdk
}

# Apply the Android patches when they are not in the working tree yet.
git -C $upstream diff --quiet -- lib/Epub/Epub/css/CssParser.cpp
if ($LASTEXITCODE -eq 0) {
  git -C $upstream apply (Join-Path $root 'patches/upstream-android.patch')
  Write-Host 'Applied patches/upstream-android.patch'
} else {
  Write-Host 'Upstream already patched'
}

# Two generated source sets are produced at build time (the same hooks the
# PlatformIO build runs). Re-run them if they are missing.
$i18n = Join-Path $upstream 'lib/I18n/I18nStrings.cpp'
if (-not (Test-Path $i18n)) {
  Push-Location $upstream
  python scripts/gen_i18n.py lib/I18n/translations lib/I18n
  Pop-Location
}
$html = Join-Path $upstream 'src/network/html/FilesPageHtml.generated.h'
if (-not (Test-Path $html)) {
  Push-Location $upstream
  python scripts/build_html.py
  Pop-Location
}
Write-Host 'upstream ready'
