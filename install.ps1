$ErrorActionPreference = 'Stop'
$dll = Join-Path $PSScriptRoot 'CangjieTSF.dll'
$dict = Join-Path $PSScriptRoot 'cangjie.tsv'
if (-not (Test-Path $dll)) { throw "找不到 $dll，請先編譯。" }
if (-not (Test-Path $dict)) { throw "找不到 $dict，請先執行 prepare_dictionary.py。" }
& "$env:WINDIR\System32\regsvr32.exe" $dll
if ($LASTEXITCODE -ne 0) { throw "regsvr32 失敗：$LASTEXITCODE" }
Write-Host '已嘗試註冊。請在 Windows 語言選項中確認輸入法，必要時登出再登入。'
