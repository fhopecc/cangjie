# -*- coding: utf-8 -*-
"""CangjieTSF: build, safely detach the input method, log off, then update and restore."""
from __future__ import annotations
import argparse
import ctypes
import hashlib
import re
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import winreg

ROOT = Path(__file__).resolve().parent
TASK_NAME = 'CangjieTSF-PendingUpdate'
RUN_KEY = r'Software\Microsoft\Windows\CurrentVersion\Run'
STAGED = ROOT / 'CangjieTSF.pending.dll'
DEST = ROOT / 'CangjieTSF.dll'
LOG = ROOT / 'CangjieTSF-update.log'
STATE = ROOT / 'CangjieTSF-update-state.json'
VERSION = '1.0'
VERSION_PATTERN = re.compile(r'CangjieTSF-Version:([0-9]+(?:\.[0-9]+)*)')

def expected_version():
    source = (ROOT / 'CangjieTSF.cpp').read_text(encoding='utf-8-sig')
    match = VERSION_PATTERN.search(source)
    if not match:
        raise RuntimeError('CangjieTSF.cpp 未包含版本標記，請使用新版原始碼。')
    if match.group(1) != VERSION:
        raise RuntimeError(f'CPP 版本 {match.group(1)} 與安裝程式要求的 {VERSION} 不一致')
    return match.group()

def sha256(path):
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(chunk)
    return h.hexdigest()

def verify_binary(path):
    version = expected_version()
    if not path.is_file():
        raise RuntimeError(f'找不到 DLL：{path}')
    if version.encode('utf-16le') not in path.read_bytes():
        raise RuntimeError(f'DLL 沒有預期版本標記 {version}：{path}')
    log(f'DLL 版本標記確認：{version} ({path.name})')

def verify_installed():
    verify_binary(DEST)
    if sha256(STAGED) != sha256(DEST):
        raise RuntimeError('暫存 DLL 與已安裝 DLL 的 SHA256 不一致')
    log('SHA256 一致：暫存 DLL = 已安裝 DLL')
    clsid = '{9B9B08F5-8F51-4A6D-9A8B-B4E961770291}'
    path = rf'Software\Classes\CLSID\{clsid}\InprocServer32'
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path) as key:
        registered = winreg.QueryValueEx(key, None)[0]
    if Path(os.path.expandvars(registered)).resolve() != DEST.resolve():
        raise RuntimeError(f'COM 註冊路徑不符：{registered}')
    log(f'COM 註冊路徑確認：{registered}')
    log('磁碟版本、SHA256 與 COM 註冊均已驗證；程序實際載入須待啟用後查閱版本紀錄。')



def log(msg):
    print(msg, flush=True)
    with LOG.open('a', encoding='utf-8') as f:
        f.write(time.strftime('%Y-%m-%d %H:%M:%S ') + msg + '\n')


def run(args):
    log('執行：' + subprocess.list2cmdline(list(map(str, args))))
    subprocess.run(args, cwd=ROOT, check=True)


def powershell(script, payload=None):
    import base64
    if payload is not None:
        raw = base64.b64encode(json.dumps(payload, ensure_ascii=False).encode('utf-8')).decode()
        script = "$p = [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('" + raw + "')) | ConvertFrom-Json\n" + script
    encoded = base64.b64encode(script.encode('utf-16le')).decode('ascii')
    result = subprocess.run(['powershell.exe', '-NoProfile', '-NonInteractive', '-EncodedCommand', encoded],
                            cwd=ROOT, capture_output=True, text=True, errors='replace')
    if result.returncode:
        raise RuntimeError('PowerShell 失敗：' + (result.stderr or result.stdout).strip())
    return result.stdout.strip()


def cmake_path():
    for edition in ('Community', 'Professional', 'Enterprise'):
        p = Path(fr'C:\Program Files\Microsoft Visual Studio\18\{edition}\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe')
        if p.is_file():
            return str(p)
    p = shutil.which('cmake')
    if p:
        return p
    raise FileNotFoundError('找不到 Visual Studio 2026 的 cmake.exe')


def is_admin():
    return bool(ctypes.windll.shell32.IsUserAnAdmin())


def elevate_finish():
    params = subprocess.list2cmdline([str(ROOT / '安裝.py'), '--finish-update', '--elevated'])
    result = ctypes.windll.shell32.ShellExecuteW(None, 'runas', sys.executable, params, str(ROOT), 1)
    if result <= 32:
        log(f'UAC 未啟動：{result}')
        return False
    log('已啟動管理員續裝程序，請查看更新紀錄確認結果。')
    return True


def install_run_key():
    command = subprocess.list2cmdline([sys.executable, str(ROOT / '安裝.py'), '--finish-update'])
    with winreg.CreateKeyEx(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_SET_VALUE) as key:
        winreg.SetValueEx(key, TASK_NAME, 0, winreg.REG_SZ, command)
    log('已設定下次登入自動續裝。')


def remove_run_key():
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_SET_VALUE) as key:
            winreg.DeleteValue(key, TASK_NAME)
    except FileNotFoundError:
        pass


def registered_clsids():
    """Find COM CLSIDs whose InprocServer32 points to our actual DLL, without guessing GUIDs."""
    found = set()
    for hive, prefix in ((winreg.HKEY_CURRENT_USER, r'Software\Classes\CLSID'),
                         (winreg.HKEY_LOCAL_MACHINE, r'Software\Classes\CLSID')):
        try:
            with winreg.OpenKey(hive, prefix) as root:
                for i in range(winreg.QueryInfoKey(root)[0]):
                    clsid = winreg.EnumKey(root, i)
                    try:
                        with winreg.OpenKey(root, clsid + r'\InprocServer32') as key:
                            path = winreg.QueryValueEx(key, None)[0]
                        if Path(os.path.expandvars(path)).resolve() == DEST.resolve():
                            found.add(clsid.upper())
                    except (OSError, ValueError):
                        pass
        except OSError:
            pass
    return sorted(found)


def detach_tip():
    """Preserve original user language list and temporarily remove only matching TSF TIP."""
    clsids = registered_clsids()
    if not clsids:
        log('COM 註冊表未找到對應 DLL 的 CLSID；不修改語言清單，仍保留登入後續裝。')
        return False
    script = r'''
$ErrorActionPreference = 'Stop'
$list = Get-WinUserLanguageList
$before = @()
foreach ($lang in $list) {
  $before += @{ tag = [string]$lang.LanguageTag; tips = @($lang.InputMethodTips | ForEach-Object { [string]$_ }) }
}
$matched = @()
foreach ($lang in $list) {
  foreach ($tip in @($lang.InputMethodTips)) {
    foreach ($id in $p.clsids) {
      if ([string]$tip -match [regex]::Escape([string]$id)) { $matched += [string]$tip; break }
    }
  }
}
if ($matched.Count -eq 0) {
  @{ before = $before; matched = @(); addedEnglish = $false } | ConvertTo-Json -Depth 8 -Compress
  return
}
$added = $false
if (-not @($list | Where-Object { $_.LanguageTag -eq 'en-US' }).Count) {
  $list.Add('en-US'); $added = $true
}
# Ensure a usable fallback keyboard exists before removing the custom TIP.
$english = @($list | Where-Object { $_.LanguageTag -eq 'en-US' })[0]
if (-not (@($english.InputMethodTips) -contains '0409:00000409')) {
  $english.InputMethodTips.Add('0409:00000409')
}
foreach ($lang in $list) {
  foreach ($tip in @($lang.InputMethodTips)) {
    if ($matched -contains [string]$tip) { [void]$lang.InputMethodTips.Remove([string]$tip) }
  }
}
Set-WinUserLanguageList -LanguageList $list -Force
@{ before = $before; matched = @($matched); addedEnglish = $added } | ConvertTo-Json -Depth 8 -Compress
'''
    result = powershell(script, {'clsids': clsids})
    data = json.loads(result.splitlines()[-1])
    if not data.get('matched'):
        log('語言清單無相符 TIP，未修改清單；保留登入續裝。')
        return False
    STATE.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding='utf-8')
    log('已暫時停用 CangjieTSF TIP，保留其他輸入法；新增/確保英文鍵盤作為備援。')
    return True


def restore_tip():
    if not STATE.is_file():
        return
    data = json.loads(STATE.read_text(encoding='utf-8'))
    script = r'''
$ErrorActionPreference = 'Stop'
$list = Get-WinUserLanguageList
foreach ($saved in $p.before) {
  $lang = @($list | Where-Object { $_.LanguageTag -eq $saved.tag }) | Select-Object -First 1
  if ($null -eq $lang) { $list.Add([string]$saved.tag); $lang = @($list | Where-Object { $_.LanguageTag -eq $saved.tag })[0] }
  foreach ($tip in @($saved.tips)) {
    if (-not (@($lang.InputMethodTips) -contains [string]$tip)) { $lang.InputMethodTips.Add([string]$tip) }
  }
}
# Only remove the temporary en-US entry when we created it.
if ($p.addedEnglish) {
  for ($i = $list.Count - 1; $i -ge 0; $i--) {
    if ($list[$i].LanguageTag -eq 'en-US') { $list.RemoveAt($i) }
  }
}
Set-WinUserLanguageList -LanguageList $list -Force
'''
    powershell(script, data)
    STATE.unlink()
    log('已恢復原本的 CangjieTSF 輸入法設定。')


def ask_logoff(message):
    result = ctypes.windll.user32.MessageBoxW(None, message, '自訂倉頡五代', 0x04 | 0x30 | 0x100)
    if result == 6:
        log('使用者確認登出。')
        run(['shutdown', '/l'])
    else:
        log('使用者選擇稍後登出。')


def regsvr32():
    exe = Path(os.environ.get('WINDIR', r'C:\Windows')) / 'System32' / 'regsvr32.exe'
    run([str(exe), '/s', str(DEST)])


def try_finish(attempts=1):
    if not STAGED.is_file():
        raise FileNotFoundError(f'找不到待安裝 DLL：{STAGED}')
    # Never attempt registration if the new binary could not be copied.
    for i in range(attempts):
        try:
            shutil.copy2(STAGED, DEST)
            log(f'DLL 複製成功：{DEST}')
            break
        except OSError as exc:
            log(f'DLL 被占用（第 {i + 1}/{attempts} 次）：{exc}')
            if i + 1 == attempts:
                return False
            time.sleep(2)
    try:
        regsvr32()
    except (OSError, subprocess.CalledProcessError) as exc:
        log(f'regsvr32 註冊失敗：{exc}')
        return False
    try:
        verify_installed()
    except Exception as exc:
        log(f'安裝後驗證失敗，保留暫存檔：{exc}')
        return False
    try:
        restore_tip()
    except Exception as exc:
        log(f'DLL 已更新，但恢復輸入法失敗；保留狀態檔供重試：{exc}')
        return False
    remove_run_key()
    STAGED.unlink()
    log('新版 DLL 安裝與輸入法恢復完成。')
    return True


def compile_and_stage():
    for name in ('prepare_dictionary.py', 'Cangjie5_TC.txt', 'BIAU1.TXT', 'CMakeLists.txt', 'CangjieTSF.cpp'):
        if not (ROOT / name).is_file():
            raise FileNotFoundError(f'缺少檔案：{ROOT / name}')
    run([sys.executable, str(ROOT / 'prepare_dictionary.py'), str(ROOT / 'Cangjie5_TC.txt'), str(ROOT / 'BIAU1.TXT')])
    if not (ROOT / 'cangjie.tsv').is_file():
        raise FileNotFoundError('未產生 cangjie.tsv')
    cmake = cmake_path()
    build = ROOT / 'build'
    run([cmake, '-S', str(ROOT), '-B', str(build), '-G', 'Visual Studio 18 2026', '-A', 'x64'])
    run([cmake, '--build', str(build), '--config', 'Release'])
    source = build / 'Release' / 'CangjieTSF.dll'
    if not source.is_file():
        raise FileNotFoundError(f'編譯後找不到 {source}')
    shutil.copy2(source, STAGED)
    verify_binary(STAGED)
    log(f'已暫存新版 DLL：{STAGED}')


def main():
    parser = argparse.ArgumentParser(description='CangjieTSF 安全兩階段更新')
    parser.add_argument('--finish-update', action='store_true', help='登入後續裝（免編譯）')
    parser.add_argument('--verify', action='store_true', help='檢查已安裝 DLL 版本、COM 路徑及執行紀錄')
    parser.add_argument('--elevated', action='store_true', help=argparse.SUPPRESS)
    parser.add_argument('--no-logoff-prompt', action='store_true', help='不詢問登出')
    args = parser.parse_args()
    if os.name != 'nt':
        parser.error('僅支援 Windows')
    try:
        if args.verify:
            verify_binary(DEST)
            if STAGED.is_file():
                log('待更新 DLL 存在；' + ('SHA256 一致' if sha256(STAGED)==sha256(DEST) else 'SHA256 不同，仍有待更新版本'))
            clsid = '{9B9B08F5-8F51-4A6D-9A8B-B4E961770291}'
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, rf'Software\Classes\CLSID\{clsid}\InprocServer32') as key:
                registered = winreg.QueryValueEx(key, None)[0]
            log('COM 路徑：' + registered)
            if Path(os.path.expandvars(registered)).resolve()!=DEST.resolve():
                raise RuntimeError('COM 路徑與專案 DLL 不一致')
            # Activation is the only proof that a particular host loaded this build.
            temp_log = Path(os.environ.get('TEMP', '')) / 'CangjieTSF-input.log'
            expected = expected_version()
            if temp_log.is_file():
                lines = temp_log.read_bytes().decode('utf-16le', errors='replace').splitlines()
                matches = [line for line in lines if expected in line]
                if matches:
                    log('執行紀錄包含版本標記：' + matches[-1])
                    log('注意：請確認該紀錄是在本次登入後，於目標程式啟用輸入法時新增。')
                else:
                    log('尚無此版本的啟用紀錄；請在記事本選取自訂倉頡後再執行 --verify。')
            else:
                log('尚無輸入法啟用紀錄。')
            process_log = Path(os.environ.get('TEMP', '')) / 'CangjieTSF-process.log'
            if process_log.is_file():
                events = process_log.read_bytes().decode('utf-16le', errors='replace').splitlines()
                log('程序專屬啟用紀錄（最近 15 筆）：')
                for event in events[-15:]:
                    log('  ' + event)
                log('注意：程序紀錄需依 EXE、PID 與時間判讀，不能僅憑其他程序成功啟用推論 Terminal 已啟用。')
            else:
                log('尚無程序專屬啟用紀錄：請先在記事本啟用輸入法，再測試 Windows Terminal。')
            return 0
        if args.finish_update:
            log('登入後續裝開始。')
            if not STAGED.is_file():
                if STATE.exists():
                    restore_tip()
                remove_run_key()
                log('沒有待更新 DLL，已清除續裝設定。')
                return 0
            if not is_admin():
                return 0 if elevate_finish() else 1
            if try_finish(attempts=8):
                log('續裝完成；建議重新登入以載入新版。')
                return 0
            remove_run_key()
            log('續裝失敗，已停止自動重試；請手動執行 --finish-update。')
            return 1

        if STATE.exists():
            raise RuntimeError('存在未完成更新狀態，請先執行 py 安裝.py --finish-update，避免覆蓋備份。')
        compile_and_stage()
        if try_finish():
            log('安裝完成。')
            if not args.no_logoff_prompt:
                ask_logoff('CangjieTSF 已安裝成功。\n是否立即登出以載入新版？\n請先儲存工作。')
            return 0
        # Install the logon continuation before modifying the user language list.
        install_run_key()
        try:
            detached = detach_tip()
        except Exception:
            remove_run_key()
            raise
        log('已安排登入續裝。' + ('TIP 已暫時移除。' if detached else 'TIP 未移除。'))
        if not args.no_logoff_prompt:
            ask_logoff(('已暫時移除倉頡輸入法並保留英文鍵盤。' if detached else '輸入法清單未變更。') + '\n是否立即登出，以更新 DLL？\n請先儲存工作。')
        return 0
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as exc:
        log(f'失敗：{exc}')
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
