$ErrorActionPreference = 'Stop'
$dll = Join-Path $PSScriptRoot 'CangjieTSF.dll'
if (-not (Test-Path $dll)) { throw "找不到 $dll" }
& "$env:WINDIR\System32\regsvr32.exe" /u $dll
if ($LASTEXITCODE -ne 0) { throw "取消註冊失敗：$LASTEXITCODE" }
Write-Host '已嘗試取消註冊。'
