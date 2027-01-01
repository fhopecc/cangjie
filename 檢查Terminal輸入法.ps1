# CangjieTSF Terminal activation diagnostics (read-only)
$ErrorActionPreference = 'Continue'
$clsid = '{9B9B08F5-8F51-4A6D-9A8B-B4E961770291}'
$profile = '{24DD97CC-9E81-4EB7-8870-B65392E36C12}'
Write-Host '=== CangjieTSF / Windows Terminal 診斷 ===' -ForegroundColor Cyan
Write-Host ('時間：' + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
Write-Host "`n[1] 使用者輸入法清單"
$found = $false
Get-WinUserLanguageList | ForEach-Object {
  Write-Host ('語言：' + $_.LanguageTag)
  foreach ($tip in $_.InputMethodTips) {
    Write-Host ('  ' + $tip)
    if ($tip -like "*$clsid*$profile*") { $found = $true }
  }
}
Write-Host ('自訂倉頡已列入清單：' + $found)
Write-Host "`n[2] COM DLL 路徑"
$reg = "Registry::HKEY_CURRENT_USER\Software\Classes\CLSID\$clsid\InprocServer32"
try {
  $key = Get-Item -LiteralPath $reg -ErrorAction Stop
  $dll = $key.GetValue('')
  Write-Host ('DLL：' + $dll)
  Write-Host ('檔案存在：' + (Test-Path -LiteralPath $dll))
} catch { Write-Host ('無法讀取 COM 登錄：' + $_.Exception.Message) -ForegroundColor Yellow }
Write-Host "`n[3] 終端機相關程序"
$names = @('WindowsTerminal','OpenConsole','conhost','cmd','powershell','pwsh')
Get-Process -ErrorAction SilentlyContinue | Where-Object { $names -contains $_.ProcessName } |
  Select-Object ProcessName,Id,Path | Format-Table -AutoSize
Write-Host "`n[4] DLL 是否載入（可能因權限或宿主架構而無法列舉）"
Get-Process -ErrorAction SilentlyContinue | Where-Object { $names -contains $_.ProcessName } | ForEach-Object {
  $proc = $_
  try {
    $mods = @($proc.Modules | Where-Object { $_.ModuleName -like '*CangjieTSF*' })
    foreach ($mod in $mods) { Write-Host ($proc.ProcessName + ' PID=' + $proc.Id + ' DLL=' + $mod.FileName) }
  } catch { Write-Host ($proc.ProcessName + ' PID=' + $proc.Id + ' 無法列舉模組') }
}
Write-Host "`n[5] 最新 TSF 記錄（跨程序共用，不能據此認定 Terminal 已啟用）"
$log = Join-Path $env:TEMP 'CangjieTSF-input.log'
if (Test-Path $log) {
  Get-Content $log -Encoding Unicode | Select-String 'CangjieTSF-Version|ActivateEx|AdviseKeyEventSink|OnSetFocus|WindowsTerminal|OpenConsole|conhost' | Select-Object -Last 20
} else { Write-Host '沒有輸入日誌' }
Write-Host "`n[6] 最新註冊記錄"
$log2 = Join-Path $env:TEMP 'CangjieTSF-register.log'
if (Test-Path $log2) {
  Get-Content $log2 -Encoding Unicode | Select-String 'EnableLanguageProfile|SysTraySupport|RegisterCategory' | Select-Object -Last 10
} else { Write-Host '沒有註冊日誌' }
Write-Host "`n請在 Windows Terminal 嘗試 Win+Space 選取倉頡五代後，再執行一次本檔，比較結果。"
