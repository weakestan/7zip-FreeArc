# install_context_menu.ps1
# Registers the FreeArc 7-Zip context menu for the current user.
# Uses -LiteralPath so the "*" registry key is not treated as a wildcard.

$ErrorActionPreference = 'Stop'

$candidates = @(
  (Join-Path $PSScriptRoot '7zG.exe'),
  (Join-Path (Join-Path $PSScriptRoot '..') 'build\7zG.exe'),
  (Join-Path $PSScriptRoot 'build\7zG.exe')
)
$exe = $null
foreach ($c in $candidates) {
  if (Test-Path $c) { $exe = (Resolve-Path $c).Path; break }
}
if (-not $exe) {
  Write-Host '7zG.exe not found. Put this script next to 7zG.exe (or build\7zG.exe).' -ForegroundColor Red
  exit 1
}
Write-Host "Using: $exe"

function Set-Menu([string]$key, [string]$text, [string]$command) {
  if (-not (Test-Path -LiteralPath $key)) {
    New-Item -Path $key -Force | Out-Null
  }
  Set-ItemProperty -LiteralPath $key -Name '(default)' -Value $text
  $cmdKey = $key + '\command'
  if (-not (Test-Path -LiteralPath $cmdKey)) {
    New-Item -Path $cmdKey -Force | Out-Null
  }
  Set-ItemProperty -LiteralPath $cmdKey -Name '(default)' -Value $command
}

$exts = @('.arc','.7z','.zip','.rar','.tar','.gz','.tgz','.bz2','.xz','.cab','.iso','.lzma','.zst')
$q = [char]34

$addText = [string]::Concat([char]0x6DFB, [char]0x52A0, [char]0x5230, [char]0x538B, [char]0x7F29, [char]0x5305, [char]0x2E, [char]0x2E, [char]0x2E)
$addZipText = [string]::Concat([char]0x6DFB, [char]0x52A0, [char]0x5230, [char]0x20, '"%1.zip"')
$extractText = [string]::Concat([char]0x89E3, [char]0x538B, [char]0x5230, [char]0x5F53, [char]0x524D, [char]0x76EE, [char]0x5F55)
$extractCmd = 'cmd /c ' + $q + 'for %f in (' + $q + '%1' + $q + ') do ' + $q + $exe + $q + ' x ' + $q + '%f' + $q + ' -o' + $q + '%~dpf' + $q + $q

foreach ($base in @('*','Directory')) {
  $root = 'HKCU:\Software\Classes\' + $base + '\shell'
  Set-Menu ($root + '\FreeArcAdd') $addText ($q + $exe + $q + ' a -ad "%1"')
  Set-Menu ($root + '\FreeArcAddZip') $addZipText ($q + $exe + $q + ' a -tzip "%1.zip" "%1"')
}
foreach ($e in $exts) {
  $root = 'HKCU:\Software\Classes\SystemFileAssociations\' + $e + '\shell'
  Set-Menu ($root + '\FreeArcExtractHere') $extractText $extractCmd
}
Write-Host 'Context menu installed. Restart Explorer if needed.' -ForegroundColor Green
