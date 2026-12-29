# -*- coding: utf-8 -*-
"""Windows 11 倉頡 TSF：碼表轉換、CMake 編譯、COM/TSF 註冊。
放在 CangjieTSF.cpp、CMakeLists.txt、prepare_dictionary.py 同一目錄。
用法：py 建置安裝.py [all|build|install|uninstall] [--dry-run]
"""
import argparse
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
DLL = ROOT / "CangjieTSF.dll"
DICT = ROOT / "cangjie.tsv"


def run(args, *, dry_run=False, cwd=ROOT):
    print("執行：", subprocess.list2cmdline([str(a) for a in args]), flush=True)
    if not dry_run:
        subprocess.run([str(a) for a in args], cwd=cwd, check=True)


def find_vswhere():
    base = os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
    p = Path(base) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    return p if p.is_file() else None


def find_vs():
    vswhere = find_vswhere()
    if not vswhere:
        return None
    result = subprocess.run([str(vswhere), "-latest", "-products", "*", "-requires",
                             "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                             "-property", "installationPath"], capture_output=True, text=True)
    if result.returncode != 0 or not result.stdout.strip():
        return None
    root = Path(result.stdout.strip())
    version = root / "VC" / "Auxiliary" / "Build" / "Microsoft.VCToolsVersion.default.txt"
    return root


def find_cmake(vs):
    found = shutil.which("cmake")
    if found:
        return found
    if vs:
        for relative in ("Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe",
                         "Common7/IDE/CommonExtensions/Microsoft/CMake/bin/cmake.exe"):
            candidate = vs / relative
            if candidate.is_file():
                return str(candidate)
    raise RuntimeError("找不到 CMake，請在 Visual Studio Installer 安裝 C++ CMake tools for Windows。")


def generator(vs):
    # VS 2026 = 18, VS 2022 = 17. 以實際安裝路徑判定。
    if vs:
        parts = vs.parts
        for major, name in (("18", "Visual Studio 18 2026"), ("2026", "Visual Studio 18 2026"),
                            ("2022", "Visual Studio 17 2022"), ("17", "Visual Studio 17 2022")):
            if major in parts:
                return name
    raise RuntimeError("找不到已安裝的 Visual Studio C++ 編譯工具。請安裝「使用 C++ 的桌面開發」。")


def convert_dictionary(dry_run=False):
    src = ROOT / "Cangjie5_TC.txt"
    freq = ROOT / "BIAU1.TXT"
    if not src.is_file():
        raise FileNotFoundError(f"找不到倉頡碼表：{src}")
    script = ROOT / "prepare_dictionary.py"
    if not script.is_file():
        raise FileNotFoundError(f"找不到轉換程式：{script}")
    cmd = [sys.executable, str(script), str(src)]
    if freq.is_file():
        cmd.append(str(freq))
    else:
        print("提醒：沒有 BIAU1.TXT，候選字無法依臺灣字頻排序。")
    run(cmd, dry_run=dry_run)
    if not dry_run and (not DICT.is_file() or DICT.stat().st_size == 0):
        raise RuntimeError("碼表轉換後未產生有效的 cangjie.tsv")


def build(dry_run=False):
    for name in ("CangjieTSF.cpp", "CangjieTSF.def", "CMakeLists.txt"):
        if not (ROOT / name).is_file():
            raise FileNotFoundError(f"缺少專案檔：{name}")
    convert_dictionary(dry_run)
    vs = find_vs()
    cmake = find_cmake(vs)
    gen = generator(vs)
    folder = ROOT / "build"
    cache = folder / "CMakeCache.txt"
    if cache.is_file():
        content = cache.read_text(encoding="utf-8", errors="replace")
        if f"CMAKE_GENERATOR:INTERNAL={gen}" not in content:
            raise RuntimeError("build 目錄使用不同的 CMake Generator。請先備份並刪除 build 目錄後重試。")
    run([cmake, "-S", str(ROOT), "-B", str(folder), "-G", gen, "-A", "x64"], dry_run=dry_run)
    run([cmake, "--build", str(folder), "--config", "Release"], dry_run=dry_run)
    result = folder / "Release" / "CangjieTSF.dll"
    if not dry_run:
        if not result.is_file():
            raise FileNotFoundError(f"編譯沒有產生 DLL：{result}")
        shutil.copy2(result, DLL)
        print(f"已複製 DLL：{DLL}")


def register(uninstall=False, dry_run=False):
    if platform.system() != "Windows":
        raise RuntimeError("COM/TSF 註冊必須在 Windows 執行。")
    if not DLL.is_file() and not dry_run:
        raise FileNotFoundError("找不到 CangjieTSF.dll，請先執行 build。")
    if not uninstall and not DICT.is_file() and not dry_run:
        raise FileNotFoundError("找不到 cangjie.tsv，請先執行 build。")
    # 64 位元 Python 下使用 System32；32 位元 Python 下用 Sysnative 避免 WOW64 重新導向。
    windir = Path(os.environ.get("WINDIR", r"C:\Windows"))
    reg = windir / ("Sysnative" if sys.maxsize <= 2**32 else "System32") / "regsvr32.exe"
    cmd = [str(reg), "/s"]
    if uninstall:
        cmd.append("/u")
    cmd.append(str(DLL))
    run(cmd, dry_run=dry_run)
    print("取消註冊已執行。" if uninstall else "regsvr32 已回報成功；請登出再登入並檢查輸入法清單。")


def main():
    ap = argparse.ArgumentParser(description="倉頡輸入法安裝")
    ap.add_argument("action", nargs="?", choices=("all", "build", "install", "uninstall"), default="all")
    ap.add_argument("--dry-run", action="store_true", help="顯示指令，不實際執行（仍檢查必要檔案）")
    args = ap.parse_args()
    if args.action in ("all", "build"):
        build(args.dry_run)
    if args.action in ("all", "install"):
        register(dry_run=args.dry_run)
    if args.action == "uninstall":
        register(uninstall=True, dry_run=args.dry_run)
    print("完成。")


if __name__ == "__main__":
    try:
        main()
    except (OSError, subprocess.CalledProcessError, RuntimeError) as exc:
        print(f"失敗：{exc}", file=sys.stderr)
        sys.exit(1)
