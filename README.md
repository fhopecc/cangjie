# 自訂倉頡五代 TSF / COM 原型

這是 **Windows 11 x64 原生 TSF in-process COM DLL 的最小原型**，不是 Python 鍵盤攔截程式，也不是 PIME。

## 實作範圍

- COM：`IClassFactory`、`DllGetClassObject`、`DllCanUnloadNow`、`DllRegisterServer`、`DllUnregisterServer`。
- TSF：`ITfTextInputProcessor`、`ITfKeyEventSink`、`ITfEditSession`，透過 `ITfInsertAtSelection` 寫入候選字。
- 語言：繁體中文（臺灣），LANGID `0x0404`。
- 倉頡五代：a-y、最長 5 碼、前綴查詢、依碼長／字頻序號／字序排序。
- 候選字：空白或 Enter 選第一個，數字 1-9 選本頁，PageUp/PageDown 換頁，Backspace 刪碼，Esc 取消。

**目前限制**：尚無候選字視窗、預編輯底線與字根顯示；輸入時不會看到候選清單。未做焦點切換清理、Shift/Ctrl/Alt 旁路、完整組字生命週期、密碼欄位判斷及 Microsoft Store/UWP 相容性處理。這是可擴充的 COM/TSF 核心，不是可正式日常使用的完整 IME。尤其選字目前必須憑排序與序號操作。

## 建置（Windows 11，Visual Studio 2022 C++ 桌面開發工作負載）

在 **x64 Native Tools Command Prompt for VS 2022**：

1. `cmake -S . -B build -A x64`
2. `cmake --build build --config Release`
3. `copy build\Release\CangjieTSF.dll .`

## 準備碼表

請自行取得與 `文.py` 相同的 `Cangjie5_TC.txt`，放在本資料夾。

- `py prepare_dictionary.py Cangjie5_TC.txt`
- 如有 `zhongwen/resource/BIAU1.TXT`，用 `py prepare_dictionary.py Cangjie5_TC.txt BIAU1.TXT`，才能依原有臺灣字頻排序。

輸出 `cangjie.tsv` 必須與 DLL 放在同一資料夾。請先檢查檔案內容是否為 `碼<TAB>字<TAB>字頻序號`。

## 安裝與移除

- 在 PowerShell 執行 `./install.ps1`。此腳本呼叫 64 位元 regsvr32，註冊 HKCU COM 類別與 TSF 語言設定檔。
- Windows 設定 > 時間與語言 > 語言與地區 > 中文（繁體，台灣） > 語言選項，檢查是否出現「自訂倉頡五代」。可能需要登出後再登入。
- 移除：先切換其他輸入法，再執行 `./uninstall.ps1`。

## 驗證狀態

本交付在 Linux 容器內產生，**未在 Windows SDK/Visual Studio 編譯，也未在 Windows 11 實機測試 COM 註冊、TSF 啟用、輸入或相容性**。不要將其視為已驗證可安裝的產品。建議先在測試帳號或 VM 操作，並保留系統內建輸入法。

## 後續必須補上的功能

1. `ITfContextComposition` 開始／更新／結束組字與焦點清理。
2. `ITfUIElement` 或自訂候選字視窗，顯示字、倉頡字根與頁碼。
3. 正確處理修飾鍵、無候選字、輸入碼超長、不同文件 Context、取消／提交競態。
4. 以 Windows SDK 的 x64 編譯及 Windows 11 實機整合測試。
