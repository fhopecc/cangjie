#include <windows.h>
#include <msctf.h>
#include <oleauto.h>
#include <ocidl.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <fstream>
#include <algorithm>
#include <cwchar>
#include <mutex>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "oleaut32.lib")

static HMODULE g_module = nullptr;
static LONG g_objects = 0, g_locks = 0;
static const CLSID CLSID_Cangjie = {0x9b9b08f5,0x8f51,0x4a6d,{0x9a,0x8b,0xb4,0xe9,0x61,0x77,0x02,0x91}};
static const GUID GUID_Profile = {0x24dd97cc,0x9e81,0x4eb7,{0x88,0x70,0xb6,0x53,0x92,0xe3,0x6c,0x12}};
static constexpr LANGID LANG_ZHTW = 0x0404;
static constexpr const wchar_t* CANGJIE_VERSION = L"CangjieTSF-Version:1.0";

static std::wstring ModulePath() {
 wchar_t p[MAX_PATH]{};
 GetModuleFileNameW(g_module,p,MAX_PATH);
 return p;
}
static std::wstring DataPath() {
 auto p=ModulePath();
 return p.substr(0,p.find_last_of(L"\\/"))+L"\\cangjie.tsv";
}
static std::wstring Utf8ToWide(const std::string& s) {
 if(s.empty()) return L"";
 int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),(int)s.size(),nullptr,0);
 if(n<=0) return L"";
 std::wstring w(n,L'\0');
 MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),(int)s.size(),w.data(),n);
 return w;
}
struct Entry { std::wstring word, code; int freq; };
static std::unordered_map<std::wstring,std::vector<Entry>> g_dict;
static void LoadDictionary() {
 g_dict.clear();
 std::ifstream f(DataPath(),std::ios::binary);
 std::string line;
 while(std::getline(f,line)) {
  if(!line.empty() && line.back()=='\r') line.pop_back();
  auto p=line.find('\t');
  if(p==std::string::npos) continue;
  auto q=line.find('\t',p+1);
  if(q==std::string::npos) continue;
  auto code=Utf8ToWide(line.substr(0,p));
  auto word=Utf8ToWide(line.substr(p+1,q-p-1));
  int freq=5732;
  try {freq=std::stoi(line.substr(q+1));} catch(...) {}
  if(code.empty()||code.size()>5||word.empty()) continue;
  bool valid=true;
  for(wchar_t c:code) if(c<L'a'||c>L'y') valid=false;
  if(!valid) continue;
  for(size_t i=1;i<=code.size();++i)
   g_dict[code.substr(0,i)].push_back({word,code,freq});
 }
 for(auto& kv:g_dict) {
  auto& v=kv.second;
  std::stable_sort(v.begin(),v.end(),[](const Entry&a,const Entry&b){
   if(a.code.size()!=b.code.size()) return a.code.size()<b.code.size();
   if(a.freq!=b.freq) return a.freq<b.freq;
   return a.word<b.word;
  });
 }
}

static void LogCommit(const wchar_t* stage,HRESULT hr){
 wchar_t temp[MAX_PATH]{};
 DWORD n=GetTempPathW(MAX_PATH,temp);
 if(!n||n>=MAX_PATH)return;
 std::wstring path=std::wstring(temp)+L"CangjieTSF-input.log";
 HANDLE h=CreateFileW(path.c_str(),FILE_APPEND_DATA,FILE_SHARE_READ,nullptr,
  OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(h==INVALID_HANDLE_VALUE)return;
 wchar_t line[256]{};
 int count=swprintf_s(line,L"%s: 0x%08lX\r\n",stage,(unsigned long)hr);
 if(count>0){DWORD written=0;WriteFile(h,line,(DWORD)(count*sizeof(wchar_t)),&written,nullptr);}
 CloseHandle(h);
}
// Process-specific activation log; never call this from DllMain under loader lock.
static void LogProcessEvent(const wchar_t* stage,HRESULT hr){
 wchar_t temp[MAX_PATH]{};
 DWORD n=GetTempPathW(MAX_PATH,temp);
 if(!n||n>=MAX_PATH)return;
 std::wstring path=std::wstring(temp)+L"CangjieTSF-process.log";
 HANDLE h=CreateFileW(path.c_str(),FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,
  nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(h==INVALID_HANDLE_VALUE)return;
 SYSTEMTIME t{};GetLocalTime(&t);
 wchar_t host[MAX_PATH]{};GetModuleFileNameW(nullptr,host,MAX_PATH);
 const wchar_t* exe=wcsrchr(host,L'\\');exe=exe?exe+1:host;
 wchar_t line[640]{};
 int count=swprintf_s(line,L"%04u-%02u-%02u %02u:%02u:%02u.%03u PID=%lu TID=%lu EXE=%s EVENT=%s HR=0x%08lX\r\n",
  t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,t.wMilliseconds,
  GetCurrentProcessId(),GetCurrentThreadId(),exe,stage,(unsigned long)hr);
 if(count>0){DWORD written=0;WriteFile(h,line,(DWORD)(count*sizeof(wchar_t)),&written,nullptr);}
 CloseHandle(h);
}

// Diagnostics are UTF-16LE, appended to the existing log file.
static void LogKeyEvent(const wchar_t* stage, WPARAM vk, LPARAM lp,
                        BOOL eaten, bool held, bool chord, bool english){
 wchar_t temp[MAX_PATH]{};
 DWORD n=GetTempPathW(MAX_PATH,temp);
 if(!n||n>=MAX_PATH)return;
 std::wstring path=std::wstring(temp)+L"CangjieTSF-input.log";
 HANDLE h=CreateFileW(path.c_str(),FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,
                      nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(h==INVALID_HANDLE_VALUE)return;
 wchar_t line[256]{};
 int count=swprintf_s(line,L"%s vk=%04X scan=%02X eaten=%d held=%d chord=%d english=%d\r\n",
  stage,(unsigned int)vk,(unsigned int)((static_cast<unsigned long>(lp)>>16)&0xff),
  (int)eaten,(int)held,(int)chord,(int)english);
 if(count>0){DWORD written=0;WriteFile(h,line,(DWORD)(count*sizeof(wchar_t)),&written,nullptr);}
 CloseHandle(h);
}
static bool IsLeftShiftKey(WPARAM vk, LPARAM lp){
 if(vk==VK_LSHIFT)return true;
 if(vk!=VK_SHIFT)return false;
 return ((static_cast<unsigned long>(lp)>>16)&0xff)==0x2a;
}
static wchar_t Punctuation(WPARAM vk){
 switch(vk){
 case VK_OEM_COMMA:return (GetKeyState(VK_SHIFT)&0x8000)?L'「':L'，';
 case VK_OEM_PERIOD:return (GetKeyState(VK_SHIFT)&0x8000)?L'」':L'。';
 case VK_OEM_2:return (GetKeyState(VK_SHIFT)&0x8000)?L'？':L'、';
 case VK_OEM_1:return (GetKeyState(VK_SHIFT)&0x8000)?L'：':L'；';
 case VK_OEM_7:return L'、';
 case VK_OEM_4:return L'【';
 case VK_OEM_6:return L'】';
 case '1':return (GetKeyState(VK_SHIFT)&0x8000)?L'！':0;
 default:return 0;
 }
}
static const wchar_t* ROOTS=L"日月金木水火土竹戈十大中一弓人心手口尸廿山女田難卜";
static std::wstring Roots(const std::wstring& code){
 std::wstring r;for(wchar_t c:code)if(c>=L'a'&&c<=L'y')r+=ROOTS[c-L'a'];return r;
}
static LRESULT CALLBACK CandidateWndProc(HWND hwnd, UINT msg,
                                         WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        auto cs = reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rect{};
        GetClientRect(hwnd, &rect);
        HBRUSH brush = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
        int dpi = GetDeviceCaps(dc, LOGPIXELSY);
        int lineHeight = (std::min)(MulDiv(26, dpi, 96), 38);
        HFONT font = CreateFontW(-MulDiv(16, dpi, 72), 0, 0, 0,
            FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, FIXED_PITCH, L"PMingLiU");
        HFONT old = static_cast<HFONT>(SelectObject(dc, font));
        SetBkMode(dc, TRANSPARENT);
        auto text = reinterpret_cast<const std::wstring*>(
            GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (text) {
            size_t offset = 0;
            int row = 0;
            while (offset < text->size() && row < 11) {
                size_t end = text->find(L'\n', offset);
                if (end == std::wstring::npos) end = text->size();
                std::wstring line = text->substr(offset, end - offset);
                if (!line.empty() && line.back() == L'\r') line.pop_back();
                SetTextColor(dc, row == 0 ? RGB(255, 230, 0)
                                          : RGB(0, 255, 100));
                RECT rowRect{12, 8 + row * lineHeight,
                             rect.right - 8, 8 + (row + 1) * lineHeight};
                DrawTextW(dc, line.c_str(), -1, &rowRect,
                          DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
                offset = end + 1;
                ++row;
            }
        }
        SelectObject(dc, old);
        DeleteObject(font);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
static void RegisterCandidateWindow(){
 static std::once_flag once;std::call_once(once,[]{
  WNDCLASSW wc{};wc.lpfnWndProc=CandidateWndProc;wc.hInstance=g_module;
  wc.lpszClassName=L"CangjieTSFPopup";RegisterClassW(&wc);
 });
}
// Windows 8+ recognizes GUID_LBI_INPUTMODE as the language bar input-mode item.
// SDK headers may not expose this identifier; define the documented Windows GUID locally.
static const GUID CANGJIE_GUID_LBI_INPUTMODE = {0x2c77a81e,0x41cc,0x4178,{0xa3,0xa7,0x5f,0x8a,0x98,0x75,0x68,0xe6}};
class ModeButton final : public ITfLangBarItemButton, public ITfSource {
 LONG refs=1;
 ITfLangBarItemSink* sink=nullptr;
 DWORD cookie=0;
 bool english=false;
 void* clickContext=nullptr;
 void (*clickCallback)(void*)=nullptr;
 HICON MakeIcon() const {
  constexpr int side=32;
  BITMAPINFO bi{};
  bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth=side;
  bi.bmiHeader.biHeight=-side;
  bi.bmiHeader.biPlanes=1;
  bi.bmiHeader.biBitCount=32;
  bi.bmiHeader.biCompression=BI_RGB;
  void* pixels=nullptr;
  HDC screen=GetDC(nullptr);
  if(!screen)return nullptr;
  HBITMAP color=CreateDIBSection(screen,&bi,DIB_RGB_COLORS,
                                 &pixels,nullptr,0);
  HDC dc=CreateCompatibleDC(screen);
  HBITMAP mask=CreateBitmap(side,side,1,1,nullptr);
  if(!color||!dc||!mask||!pixels){
   if(color)DeleteObject(color);
   if(mask)DeleteObject(mask);
   if(dc)DeleteDC(dc);
   ReleaseDC(nullptr,screen);
   return nullptr;
  }
  auto old=(HBITMAP)SelectObject(dc,color);
  RECT rect{0,0,side,side};
  PatBlt(dc,0,0,side,side,BLACKNESS);
  SetBkMode(dc,TRANSPARENT);
  SetTextColor(dc,english?RGB(255,255,255):RGB(255,230,0));
  HFONT font=CreateFontW(-30,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,
      DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,
      ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Microsoft JhengHei");
  auto oldFont=(HFONT)SelectObject(dc,font);
  DrawTextW(dc,english?L"英":L"中",1,&rect,
      DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
  SelectObject(dc,oldFont);
  DeleteObject(font);
  GdiFlush();
  // GDI does not populate alpha: derive coverage from glyph pixels.
  auto data=static_cast<unsigned char*>(pixels);
  for(int i=0;i<side*side;++i){
   unsigned char* px=data+i*4;
   unsigned char coverage=english?px[0]:px[1];
   px[3]=coverage;
   // Color channels are already premultiplied by coverage.
  }
  SelectObject(dc,old);
  DeleteDC(dc);
  ReleaseDC(nullptr,screen);
  ICONINFO info{};
  info.fIcon=TRUE;
  info.hbmColor=color;
  info.hbmMask=mask;
  HICON icon=CreateIconIndirect(&info);
  DeleteObject(color);
  DeleteObject(mask);
  return icon;
 }public:
 ~ModeButton(){if(sink)sink->Release();}
 void SetEnglish(bool value){english=value;if(sink){HRESULT hr=sink->OnUpdate(TF_LBI_ICON|TF_LBI_TEXT);LogCommit(L"LangBar ModeIcon OnUpdate",hr);}}
 void SetClickHandler(void* context,void (*callback)(void*)){clickContext=context;clickCallback=callback;}
 STDMETHODIMP QueryInterface(REFIID iid,void** ppv) override {
  if(!ppv)return E_POINTER;*ppv=nullptr;
  if(iid==IID_IUnknown||iid==IID_ITfLangBarItem||iid==IID_ITfLangBarItemButton)
   *ppv=static_cast<ITfLangBarItemButton*>(this);
  else if(iid==IID_ITfSource)*ppv=static_cast<ITfSource*>(this);
  else return E_NOINTERFACE;
  AddRef();return S_OK;
 }
 STDMETHODIMP_(ULONG) AddRef() override{return InterlockedIncrement(&refs);}
 STDMETHODIMP_(ULONG) Release() override{ULONG n=InterlockedDecrement(&refs);if(!n)delete this;return n;}
 STDMETHODIMP GetInfo(TF_LANGBARITEMINFO* info) override {
  if(!info)return E_POINTER;*info={};
  info->clsidService=CLSID_Cangjie;info->guidItem=CANGJIE_GUID_LBI_INPUTMODE;
  info->dwStyle=TF_LBI_STYLE_BTN_BUTTON;
  LogCommit(L"LangBar GetInfo",S_OK);
  wcscpy_s(info->szDescription,L"倉頡五代 - 倉／英");return S_OK;
 }
 STDMETHODIMP GetStatus(DWORD* status) override{if(!status)return E_POINTER;*status=0;LogCommit(L"LangBar GetStatus",S_OK);return S_OK;}
 STDMETHODIMP Show(BOOL show) override{LogCommit(show?L"LangBar Show TRUE":L"LangBar Show FALSE",S_OK);return S_OK;}
 STDMETHODIMP GetTooltipString(BSTR* text) override{if(!text)return E_POINTER;*text=SysAllocString(english?L"英文輸入":L"倉頡輸入");return *text?S_OK:E_OUTOFMEMORY;}
 STDMETHODIMP OnClick(TfLBIClick,POINT,const RECT*) override{if(clickCallback)clickCallback(clickContext);return S_OK;}
 STDMETHODIMP InitMenu(ITfMenu*) override{return S_OK;}
 STDMETHODIMP OnMenuSelect(UINT) override{return S_OK;}
 STDMETHODIMP GetIcon(HICON* icon) override{if(!icon)return E_POINTER;*icon=MakeIcon();LogCommit(L"LangBar GetIcon",*icon?S_OK:E_OUTOFMEMORY);return *icon?S_OK:E_OUTOFMEMORY;}
 STDMETHODIMP GetText(BSTR* text) override{if(!text)return E_POINTER;*text=SysAllocString(english?L"英":L"中");LogCommit(L"LangBar GetText",*text?S_OK:E_OUTOFMEMORY);return *text?S_OK:E_OUTOFMEMORY;}
 STDMETHODIMP AdviseSink(REFIID iid,IUnknown* unknown,DWORD* outCookie) override {
  if(!unknown||!outCookie)return E_POINTER;
  if(iid!=IID_ITfLangBarItemSink)return E_NOINTERFACE;
  if(sink)return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
  HRESULT hr=unknown->QueryInterface(IID_PPV_ARGS(&sink));
  if(FAILED(hr))return hr;
  *outCookie=cookie=1;LogCommit(L"LangBar AdviseSink",S_OK);return S_OK;
 }
 STDMETHODIMP UnadviseSink(DWORD value) override {
  if(!sink||value!=cookie)return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
  sink->Release();sink=nullptr;cookie=0;return S_OK;
 }
};
class TextService;
class CaretSession final : public ITfEditSession {
 LONG refs=1;
 ITfContext* context;
public:
 RECT caret{};
 bool found=false;
 explicit CaretSession(ITfContext* c):context(c){context->AddRef();}
 ~CaretSession(){context->Release();}
 STDMETHODIMP QueryInterface(REFIID iid,void** out) override {
  if(!out)return E_POINTER;*out=nullptr;
  if(iid==IID_IUnknown||iid==IID_ITfEditSession){*out=static_cast<ITfEditSession*>(this);AddRef();return S_OK;}
  return E_NOINTERFACE;
 }
 STDMETHODIMP_(ULONG) AddRef() override{return InterlockedIncrement(&refs);}
 STDMETHODIMP_(ULONG) Release() override{ULONG n=InterlockedDecrement(&refs);if(!n)delete this;return n;}
 STDMETHODIMP DoEditSession(TfEditCookie cookie) override {
  TF_SELECTION selection{};ULONG fetched=0;
  if(FAILED(context->GetSelection(cookie,TF_DEFAULT_SELECTION,1,&selection,&fetched))||!fetched)return S_OK;
  ITfContextView* view=nullptr;BOOL clipped=FALSE;
  if(SUCCEEDED(context->GetActiveView(&view))){
   if(SUCCEEDED(view->GetTextExt(cookie,selection.range,&caret,&clipped)) &&
      caret.right>=caret.left && caret.bottom>=caret.top)found=true;
   view->Release();
  }
  if(selection.range)selection.range->Release();
  return S_OK;
 }
};

class CommitSession final : public ITfEditSession {
 LONG refs=1;
 TextService* owner;
 ITfContext* context;
 std::wstring text;
public:
 CommitSession(TextService* o,ITfContext* c,std::wstring s);
 ~CommitSession();
 STDMETHODIMP QueryInterface(REFIID,void**) override;
 STDMETHODIMP_(ULONG) AddRef() override {return InterlockedIncrement(&refs);}
 STDMETHODIMP_(ULONG) Release() override {auto n=InterlockedDecrement(&refs);if(!n)delete this;return n;}
 STDMETHODIMP DoEditSession(TfEditCookie) override;
};

static void AddJapaneseCandidates(const std::wstring& code,
                                  std::vector<Entry>& items) {
    static const struct { const wchar_t* code; const wchar_t* kana; }
        kanaMap[] = {
            {L"a", L"あ"},
            {L"i", L"い"},
            {L"u", L"う"},
            {L"e", L"え"},
            {L"o", L"お"},
            {L"ka", L"か"},
            {L"ki", L"き"},
            {L"ku", L"く"},
            {L"ke", L"け"},
            {L"ko", L"こ"},
            {L"sa", L"さ"},
            {L"shi", L"し"},
            {L"su", L"す"},
            {L"se", L"せ"},
            {L"so", L"そ"},
            {L"ta", L"た"},
            {L"chi", L"ち"},
            {L"tsu", L"つ"},
            {L"te", L"て"},
            {L"to", L"と"},
            {L"na", L"な"},
            {L"ni", L"に"},
            {L"nu", L"ぬ"},
            {L"ne", L"ね"},
            {L"no", L"の"},
            {L"ha", L"は"},
            {L"hi", L"ひ"},
            {L"fu", L"ふ"},
            {L"he", L"へ"},
            {L"ho", L"ほ"},
            {L"ma", L"ま"},
            {L"mi", L"み"},
            {L"mu", L"む"},
            {L"me", L"め"},
            {L"mo", L"も"},
            {L"ya", L"や"},
            {L"yu", L"ゆ"},
            {L"yo", L"よ"},
            {L"ra", L"ら"},
            {L"ri", L"り"},
            {L"ru", L"る"},
            {L"re", L"れ"},
            {L"ro", L"ろ"},
            {L"wa", L"わ"},
            {L"wo", L"を"},
            {L"nn", L"ん"},
            {L"ga", L"が"},
            {L"gi", L"ぎ"},
            {L"gu", L"ぐ"},
            {L"ge", L"げ"},
            {L"go", L"ご"},
            {L"za", L"ざ"},
            {L"ji", L"じ"},
            {L"zu", L"ず"},
            {L"ze", L"ぜ"},
            {L"zo", L"ぞ"},
            {L"da", L"だ"},
            {L"de", L"で"},
            {L"do", L"ど"},
            {L"ba", L"ば"},
            {L"bi", L"び"},
            {L"bu", L"ぶ"},
            {L"be", L"べ"},
            {L"bo", L"ぼ"},
            {L"pa", L"ぱ"},
            {L"pi", L"ぴ"},
            {L"pu", L"ぷ"},
            {L"pe", L"ぺ"},
            {L"po", L"ぽ"},
            {L"kya", L"きゃ"},
            {L"kyu", L"きゅ"},
            {L"kyo", L"きょ"},
            {L"sha", L"しゃ"},
            {L"shu", L"しゅ"},
            {L"sho", L"しょ"},
            {L"cha", L"ちゃ"},
            {L"chu", L"ちゅ"},
            {L"cho", L"ちょ"},
            {L"nya", L"にゃ"},
            {L"nyu", L"にゅ"},
            {L"nyo", L"にょ"},
            {L"hya", L"ひゃ"},
            {L"hyu", L"ひゅ"},
            {L"hyo", L"ひょ"},
            {L"mya", L"みゃ"},
            {L"myu", L"みゅ"},
            {L"myo", L"みょ"},
            {L"rya", L"りゃ"},
            {L"ryu", L"りゅ"},
            {L"ryo", L"りょ"},
            {L"gya", L"ぎゃ"},
            {L"gyu", L"ぎゅ"},
            {L"gyo", L"ぎょ"},
            {L"ja", L"じゃ"},
            {L"ju", L"じゅ"},
            {L"jo", L"じょ"},
            {L"bya", L"びゃ"},
            {L"byu", L"びゅ"},
            {L"byo", L"びょ"},
            {L"pya", L"ぴゃ"},
            {L"pyu", L"ぴゅ"},
            {L"pyo", L"ぴょ"},
        };
    for (const auto& entry : kanaMap) {
        if (code != entry.code) continue;
        std::wstring hira = entry.kana;
        std::wstring kata = hira;
        for (auto& c : kata) {
            if (c >= L'ぁ' && c <= L'ゖ') c += 0x60;
        }
        size_t at = (std::min)(size_t(2), items.size());
        items.insert(items.begin() + at, {hira, code, 0});
        items.insert(items.begin() + at + 1, {kata, code, 0});
        break;
    }
}
class CompositionSession final : public ITfEditSession {
    LONG refs = 1;
    TextService* owner;
    ITfContext* context;
    std::wstring text;
    bool finish;
public:
    CompositionSession(TextService* service, ITfContext* ctx,
                       std::wstring value, bool end);
    ~CompositionSession();
    STDMETHODIMP QueryInterface(REFIID iid, void** out) override;
    STDMETHODIMP_(ULONG) AddRef() override {
        return InterlockedIncrement(&refs);
    }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG n = InterlockedDecrement(&refs);
        if (!n) delete this;
        return n;
    }
    STDMETHODIMP DoEditSession(TfEditCookie cookie) override;
};
class TextService final : public ITfTextInputProcessorEx,
                          public ITfKeyEventSink,
                          public ITfCompositionSink {
    friend class CompositionSession;
    friend class CommitSession;
 LONG refs=1;
 ITfThreadMgr* mgr=nullptr;
 TfClientId client=TF_CLIENTID_NULL;
 std::wstring buffer;
 bool englishMode=false;
 bool leftShiftHeld=false;
 bool shiftChord=false;
 ModeButton* modeButton=nullptr;
 ITfLangBarItemMgr* langbar=nullptr;
 size_t page=0;
 std::vector<Entry> candidates;
 HWND popup=nullptr;
 std::wstring popupText;
 ITfContext* caretContext=nullptr;
   ITfComposition* composition=nullptr;
   bool endingComposition=false;
   ITfContext* compositionContext=nullptr;
   void ReleaseComposition() {
    if (composition) { composition->Release(); composition=nullptr; }
    if (compositionContext) {
     compositionContext->Release(); compositionContext=nullptr;
    }
   }
   HRESULT ApplyComposition(TfEditCookie cookie, ITfContext* ctx,
                            const std::wstring& text, bool finish) {
    if (!ctx) return E_INVALIDARG;
    if (composition && compositionContext != ctx) {
     LogProcessEvent(L"Composition context changed",S_FALSE);
     return E_FAIL;
    }
    if (!composition && !finish && !text.empty()) {
     ITfContextComposition* manager=nullptr;
     HRESULT hr=ctx->QueryInterface(IID_PPV_ARGS(&manager));
     if (FAILED(hr)) return hr;
     ITfInsertAtSelection* insert=nullptr;
     hr=ctx->QueryInterface(IID_PPV_ARGS(&insert));
     ITfRange* range=nullptr;
     if (SUCCEEDED(hr)) {
      hr=insert->InsertTextAtSelection(cookie,TF_IAS_QUERYONLY,
                                       nullptr,0,&range);
      insert->Release();
     }
     if (SUCCEEDED(hr) && range) {
      hr=manager->StartComposition(cookie,range,this,&composition);
      if (SUCCEEDED(hr) && composition) {
       compositionContext=ctx;
       compositionContext->AddRef();
      }
     }
     if (range) range->Release();
     manager->Release();
     LogProcessEvent(L"Composition Start",hr);
     if (FAILED(hr)) return hr;
    }
    if (!composition) return S_FALSE;
    ITfRange* range=nullptr;
    HRESULT hr=composition->GetRange(&range);
    if (SUCCEEDED(hr) && range) {
     hr=range->SetText(cookie,0,text.c_str(),(LONG)text.size());
     if (SUCCEEDED(hr)) {
      TF_SELECTION sel{};
      ITfRange* caretRange=nullptr;
      if(SUCCEEDED(range->Clone(&caretRange)) && caretRange){
       caretRange->Collapse(cookie,TF_ANCHOR_END);
       sel.range=caretRange;
       sel.style.ase=TF_AE_NONE;
       sel.style.fInterimChar=FALSE;
       ctx->SetSelection(cookie,1,&sel);
       caretRange->Release();
      }
     }
     range->Release();
    }
    if (finish) {
     endingComposition=true;
     HRESULT endHr=composition->EndComposition(cookie);
     endingComposition=false;
     LogProcessEvent(L"Composition End",endHr);
     ReleaseComposition();
     if (SUCCEEDED(hr)) hr=endHr;
    }
    return hr;
   }
   void SyncComposition(ITfContext* ctx, bool finish=false) {
    if (!ctx || !mgr) return;
    auto session=new CompositionSession(this,ctx,
                                        finish?L"":buffer,finish);
    HRESULT result=E_FAIL;
    HRESULT hr=ctx->RequestEditSession(client,session,
                 TF_ES_SYNC|TF_ES_READWRITE,&result);
    LogProcessEvent(finish?L"Composition Clear":L"Composition Update",
                    FAILED(hr)?hr:result);
    session->Release();
   }
 void ShowPopup(){
  if(!popup)return;
  if(buffer.empty()){ShowWindow(popup,SW_HIDE);return;}
  popupText=Roots(buffer)+L" "+buffer;
  std::vector<Entry> kanaPreview;
  AddJapaneseCandidates(buffer, kanaPreview);
  if(kanaPreview.size()==2)
   popupText+=L"("+kanaPreview[0].word+L")";
  popupText+=L"\r\n";
  if(candidates.empty())popupText+=L"無候選字";
  for(size_t i=page*10;i<candidates.size()&&i<(page+1)*10;++i)
   popupText+=std::to_wstring((i-page*10+1)%10)+L" "+candidates[i].word+L" "+Roots(candidates[i].code)+L"\r\n";
  constexpr int popupWidth=440,popupHeight=450,gap=8;
  RECT caret{};bool located=false;
  if(caretContext && mgr){
   auto session=new CaretSession(caretContext);
   HRESULT sessionHr=E_FAIL;
   HRESULT requestHr=caretContext->RequestEditSession(client,session,TF_ES_SYNC|TF_ES_READ,&sessionHr);
   if(SUCCEEDED(requestHr)&&SUCCEEDED(sessionHr)&&session->found){caret=session->caret;located=true;}
   session->Release();
  }
  if(!located){
   GUITHREADINFO gi{};gi.cbSize=sizeof(gi);
   HWND foreground=GetForegroundWindow();
   DWORD tid=foreground?GetWindowThreadProcessId(foreground,nullptr):0;
   if(tid && GetGUIThreadInfo(tid,&gi) && gi.hwndCaret){
    POINT top{gi.rcCaret.left,gi.rcCaret.top},bottom{gi.rcCaret.right,gi.rcCaret.bottom};
    if(ClientToScreen(gi.hwndCaret,&top)&&ClientToScreen(gi.hwndCaret,&bottom)){
     caret={top.x,top.y,bottom.x,bottom.y};located=true;
    }
   }
  }
  if(!located){
   LogCommit(L"Popup caret unavailable",S_FALSE);
   ShowWindow(popup,SW_HIDE);return;
  }
  POINT pos{caret.left,caret.bottom+gap};
  MONITORINFO mi{};mi.cbSize=sizeof(mi);
  if(GetMonitorInfoW(MonitorFromRect(&caret,MONITOR_DEFAULTTONEAREST),&mi)){
   const RECT& work=mi.rcWork;
   int below=work.bottom-caret.bottom-gap;
   int above=caret.top-work.top-gap;
   pos.y=(below>=popupHeight || below>=above)?caret.bottom+gap:caret.top-popupHeight-gap;
   pos.x=(std::max)(work.left,(std::min)(pos.x,work.right-popupWidth));
   pos.y=(std::max)(work.top,(std::min)(pos.y,work.bottom-popupHeight));
  }
  SetWindowPos(popup,HWND_TOPMOST,pos.x,pos.y,440,450,SWP_NOACTIVATE|SWP_SHOWWINDOW);
  InvalidateRect(popup,nullptr,TRUE);
 }
 void Update() {
  candidates.clear();page=0;
  auto it=g_dict.find(buffer);
  if(it!=g_dict.end()) candidates=it->second;
  SyncComposition(caretContext);
  ShowPopup();
 }
 void Clear(){
  if(compositionContext) SyncComposition(compositionContext,true);
  buffer.clear();candidates.clear();page=0;ShowPopup();
 }
 void ToggleEnglish(){englishMode=!englishMode;Clear();if(modeButton)modeButton->SetEnglish(englishMode);LogCommit(L"EnglishMode",englishMode?S_OK:S_FALSE);}
 static void OnModeButtonClick(void* context){static_cast<TextService*>(context)->ToggleEnglish();}
 bool IsGvimHost() const {
  wchar_t host[MAX_PATH]{};
  if(!GetModuleFileNameW(nullptr,host,MAX_PATH))return false;
  const wchar_t* exe=wcsrchr(host,L'\\');
  return _wcsicmp(exe?exe+1:host,L"gvim.exe")==0;
 }
 void HandleGvimEscape(){
  if(!IsGvimHost())return;
  LogCommit(L"gVim Esc observed",S_OK);
  if(!englishMode){ToggleEnglish();LogCommit(L"gVim Esc English",S_OK);}
 }
 bool IsHandled(WPARAM vk) const {
  if(vk==VK_ESCAPE && IsGvimHost())return false;
  if(englishMode)return false;
  if((GetKeyState(VK_CONTROL)&0x8000)||(GetKeyState(VK_MENU)&0x8000))return false;
  if((vk==VK_OEM_1||vk==VK_OEM_COMMA||vk==VK_OEM_PERIOD) && (GetKeyState(VK_SHIFT)&0x8000))return true;
  if(GetKeyState(VK_SHIFT)&0x8000) {
     if(vk=='Z' && !buffer.empty())return true;
     return (vk=='1'||vk==VK_OEM_2)&&Punctuation(vk)!=0;
    }
  if(Punctuation(vk))return true;
  if(vk>='A'&&vk<='Z')return true;
  if(buffer.empty())return false;
  return vk==VK_SPACE||vk==VK_RETURN||vk==VK_ESCAPE||vk==VK_BACK||
   vk==VK_NEXT||vk==VK_PRIOR||(vk>='0'&&vk<='9');
 }
 void Commit(ITfContext* ctx,const std::wstring& word) {
  if(!ctx||!mgr||word.empty()) return;
  auto session=new CommitSession(this,ctx,word);
  HRESULT sessionHr=E_FAIL;
  HRESULT requestHr=ctx->RequestEditSession(client,session,
      TF_ES_SYNC|TF_ES_READWRITE,&sessionHr);
  // During OnKeyDown, synchronous sessions are supported by TSF.
  // If unavailable, do not enqueue an unchecked asynchronous write.
  LogCommit(L"RequestEditSession",requestHr);
  LogCommit(L"EditSession result",sessionHr);
  if(FAILED(requestHr)||FAILED(sessionHr))LogCommit(L"Commit FAILED",FAILED(requestHr)?requestHr:sessionHr);
  session->Release();
 }
public:
 TextService(){InterlockedIncrement(&g_objects);}
 ~TextService(){if(mgr)mgr->Release();InterlockedDecrement(&g_objects);}
 STDMETHODIMP QueryInterface(REFIID id,void** out) override {
  if(!out)return E_POINTER;
  *out=nullptr;
  if(id==IID_IUnknown||id==IID_ITfTextInputProcessor)
   *out=static_cast<ITfTextInputProcessor*>(this);
  else if(id==IID_ITfTextInputProcessorEx)
   *out=static_cast<ITfTextInputProcessorEx*>(this);
  else if(id==IID_ITfKeyEventSink)
   *out=static_cast<ITfKeyEventSink*>(this);
    else if(id==IID_ITfCompositionSink)
     *out=static_cast<ITfCompositionSink*>(this);
  else {
   wchar_t iidText[64]{};StringFromGUID2(id,iidText,64);
   std::wstring stage=L"TextService unsupported IID=";
   stage+=iidText;
   LogProcessEvent(stage.c_str(),E_NOINTERFACE);
   return E_NOINTERFACE;
  }
  AddRef();return S_OK;
 }
   STDMETHODIMP OnCompositionTerminated(TfEditCookie,
                                         ITfComposition* ended) override {
    if (ended==composition && !endingComposition)
     ReleaseComposition();
    LogProcessEvent(L"Composition terminated externally",S_OK);
    return S_OK;
   }
 STDMETHODIMP_(ULONG) AddRef() override{return InterlockedIncrement(&refs);}
 STDMETHODIMP_(ULONG) Release() override{auto n=InterlockedDecrement(&refs);if(!n)delete this;return n;}
 STDMETHODIMP ActivateEx(ITfThreadMgr* tm,TfClientId id,DWORD flags) override {
  LogProcessEvent(L"ActivateEx",static_cast<HRESULT>(flags));
  LogCommit(L"TSF ActivateEx",S_OK);
  LogCommit(L"TSF ActivateEx flags",static_cast<HRESULT>(flags));
  return Activate(tm,id);
 }
 STDMETHODIMP Activate(ITfThreadMgr* tm,TfClientId id) override {
  LogProcessEvent(L"Activate entry",S_OK);
  HANDLE token=nullptr;
  if(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)){
   DWORD appContainer=0,returned=0;
   if(GetTokenInformation(token,TokenIsAppContainer,&appContainer,sizeof(appContainer),&returned))
    LogProcessEvent(appContainer?L"Host AppContainer YES":L"Host AppContainer NO",S_OK);
   else LogProcessEvent(L"Host AppContainer query failed",HRESULT_FROM_WIN32(GetLastError()));
   CloseHandle(token);
  }

  if(!tm)return E_INVALIDARG;
  LogCommit(CANGJIE_VERSION,S_OK);
  wchar_t host[MAX_PATH]{};
  GetModuleFileNameW(nullptr,host,MAX_PATH);
  LogCommit(host,S_OK);
  OutputDebugStringW(CANGJIE_VERSION);
  mgr=tm;mgr->AddRef();client=id;
  DWORD attributes=GetFileAttributesW(DataPath().c_str());
  if(attributes==INVALID_FILE_ATTRIBUTES)
   LogProcessEvent(L"Dictionary unavailable",HRESULT_FROM_WIN32(GetLastError()));
  else LogProcessEvent(L"Dictionary accessible",S_OK);
  LoadDictionary();
  RegisterCandidateWindow();
  popup=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST,
   L"CangjieTSFPopup",L"",WS_POPUP|WS_BORDER,0,0,440,450,nullptr,nullptr,g_module,&popupText);
  ITfKeystrokeMgr* keys=nullptr;
  HRESULT hr=mgr->QueryInterface(IID_PPV_ARGS(&keys));
  LogCommit(L"KeystrokeMgr QueryInterface",hr);
  if(SUCCEEDED(hr)){
   hr=keys->AdviseKeyEventSink(client,this,TRUE);
   LogCommit(L"AdviseKeyEventSink",hr);
   LogProcessEvent(L"AdviseKeyEventSink",hr);
   keys->Release();
  }
  if(SUCCEEDED(hr)){
   HRESULT barHr=mgr->QueryInterface(IID_PPV_ARGS(&langbar));
   LogCommit(L"LangBarItemMgr",barHr);
   if(SUCCEEDED(barHr)){
    modeButton=new ModeButton();
    modeButton->SetClickHandler(this,&TextService::OnModeButtonClick);
    barHr=langbar->AddItem(modeButton);
    LogCommit(L"LangBar AddItem",barHr);
    if(FAILED(barHr)){modeButton->Release();modeButton=nullptr;langbar->Release();langbar=nullptr;}
   }
  }
  LogProcessEvent(L"Activate result",hr);
  return hr;
 }
 STDMETHODIMP Deactivate() override {
  LogProcessEvent(L"Deactivate",S_OK);
   if(compositionContext) SyncComposition(compositionContext,true);
   ReleaseComposition();
  if(langbar){if(modeButton)langbar->RemoveItem(modeButton);langbar->Release();langbar=nullptr;}
  if(modeButton){modeButton->Release();modeButton=nullptr;}
  if(mgr){
   ITfKeystrokeMgr* keys=nullptr;
   if(SUCCEEDED(mgr->QueryInterface(IID_PPV_ARGS(&keys)))){
    keys->UnadviseKeyEventSink(client);
    keys->Release();
   }
   mgr->Release();mgr=nullptr;
  }
  Clear();if(caretContext){caretContext->Release();caretContext=nullptr;}if(popup){DestroyWindow(popup);popup=nullptr;}
  return S_OK;
 }
 STDMETHODIMP OnSetFocus(BOOL focus) override{
  LogCommit(focus?L"OnSetFocus TRUE":L"OnSetFocus FALSE",S_OK);
  LogProcessEvent(focus?L"OnSetFocus TRUE":L"OnSetFocus FALSE",S_OK);
  if(!focus){Clear();leftShiftHeld=false;shiftChord=false;}return S_OK;
 }
 // Left Shift alone toggles; Shift combined with any other key does not.
 STDMETHODIMP OnPreservedKey(ITfContext*,REFGUID,BOOL* eaten) override {
  if(!eaten)return E_POINTER;
  *eaten=FALSE;
  return S_OK;
 }
 STDMETHODIMP OnTestKeyDown(ITfContext*,WPARAM vk,LPARAM lp,BOOL* eaten) override {
  if(!eaten)return E_POINTER;
  // Some hosts only send OnTestKeyDown for the non-Shift key.
  // A key pressed while Left Shift is held makes this a chord, even in English mode.
  if(leftShiftHeld && !IsLeftShiftKey(vk,lp))shiftChord=true;
  if(vk==VK_ESCAPE)HandleGvimEscape();
  *eaten=IsLeftShiftKey(vk,lp)?TRUE:IsHandled(vk)?TRUE:FALSE;
  LogKeyEvent(L"TestDown",vk,lp,*eaten,leftShiftHeld,shiftChord,englishMode);
  return S_OK;
 }
 STDMETHODIMP OnTestKeyUp(ITfContext*,WPARAM vk,LPARAM lp,BOOL* eaten) override {
  if(!eaten)return E_POINTER;
  bool left=IsLeftShiftKey(vk,lp);
  *eaten=left?TRUE:FALSE;
  LogKeyEvent(L"TestUp",vk,lp,*eaten,leftShiftHeld,shiftChord,englishMode);
  if(left && leftShiftHeld){
   if(!shiftChord){ToggleEnglish();LogCommit(L"LeftShift TestUp Toggle",S_OK);}else LogCommit(L"LeftShift Chord Suppressed",S_OK);
   leftShiftHeld=false;shiftChord=false;
  }
  return S_OK;
 }
 STDMETHODIMP OnKeyUp(ITfContext*,WPARAM vk,LPARAM lp,BOOL* eaten) override {
  if(!eaten)return E_POINTER;
  if(IsLeftShiftKey(vk,lp)){
   *eaten=TRUE;
   if(leftShiftHeld && !shiftChord){ToggleEnglish();LogCommit(L"LeftShift Toggle",S_OK);}else if(leftShiftHeld)LogCommit(L"LeftShift Chord Suppressed",S_OK);
   leftShiftHeld=false;shiftChord=false;
  }else *eaten=FALSE;
  LogKeyEvent(L"KeyUp",vk,lp,*eaten,leftShiftHeld,shiftChord,englishMode);
  return S_OK;
 }
 STDMETHODIMP OnKeyDown(ITfContext* ctx,WPARAM vk,LPARAM lp,BOOL* eaten) override {
  if(!eaten)return E_POINTER;
  if(IsLeftShiftKey(vk,lp)){
   if(!leftShiftHeld){leftShiftHeld=true;shiftChord=false;}
   *eaten=TRUE;
   LogKeyEvent(L"LeftShift Down",vk,lp,*eaten,leftShiftHeld,shiftChord,englishMode);
   return S_OK;
  }
  if(ctx!=caretContext){if(ctx)ctx->AddRef();if(caretContext)caretContext->Release();caretContext=ctx;}
  if(leftShiftHeld)shiftChord=true;
  *eaten=IsHandled(vk)?TRUE:FALSE;
  LogKeyEvent(L"KeyDown",vk,lp,*eaten,leftShiftHeld,shiftChord,englishMode);
  if(!*eaten)return S_OK;
  if(wchar_t mark=Punctuation(vk)){
   std::wstring result;
   if(!buffer.empty()&&!candidates.empty()){
    size_t idx=page*10;
    if(idx>=candidates.size())idx=0;
    result=candidates[idx].word;
   }
   result+=mark;
   Commit(ctx,result);
   Clear();return S_OK;
  }
  if (vk == 'Z' && !buffer.empty()) {
   std::wstring romaji = buffer;
   // z can begin a syllable, as in zu; only a valid complete
   // syllable followed by z/Z triggers kana conversion.
   std::vector<Entry> kana;
   AddJapaneseCandidates(romaji, kana);
   if (kana.size() == 2) {
    bool katakana = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    Commit(ctx, kana[katakana ? 1 : 0].word);
    Clear();
    return S_OK;
   }
  }
  if(vk>='A'&&vk<='Z'){
   if(buffer.size()<5)buffer+=wchar_t(L'a'+vk-'A');
   Update();return S_OK;
  }
  if(vk==VK_ESCAPE){Clear();wchar_t host[MAX_PATH]{};GetModuleFileNameW(nullptr,host,MAX_PATH);const wchar_t* exe=wcsrchr(host,L'\\');exe=exe?exe+1:host;if(_wcsicmp(exe,L"gvim.exe")==0 && !englishMode)ToggleEnglish();return S_OK;}
  if(vk==VK_BACK){if(!buffer.empty())buffer.pop_back();Update();return S_OK;}
  if(vk==VK_NEXT){if((page+1)*10<candidates.size())++page;ShowPopup();return S_OK;}
  if(vk==VK_PRIOR){if(page)--page;ShowPopup();return S_OK;}
  size_t index=page*10;
  if(vk>='1'&&vk<='9')index+=vk-'1';
  if(vk=='0')index+=9;
  if(index<candidates.size())Commit(ctx,candidates[index].word);
  Clear();return S_OK;
 }
};

CompositionSession::CompositionSession(TextService* service,
        ITfContext* ctx, std::wstring value, bool end)
    :owner(service),context(ctx),text(std::move(value)),finish(end) {
    owner->AddRef();context->AddRef();
}
CompositionSession::~CompositionSession() {
    context->Release();owner->Release();
}
STDMETHODIMP CompositionSession::QueryInterface(REFIID iid,void** out) {
    if(!out) return E_POINTER;
    *out=nullptr;
    if(iid!=IID_IUnknown && iid!=IID_ITfEditSession) return E_NOINTERFACE;
    *out=static_cast<ITfEditSession*>(this);
    AddRef();return S_OK;
}
STDMETHODIMP CompositionSession::DoEditSession(TfEditCookie cookie) {
    return owner->ApplyComposition(cookie,context,text,finish);
}
CommitSession::CommitSession(TextService* o,ITfContext* c,std::wstring s)
 :owner(o),context(c),text(std::move(s)){
 owner->AddRef();context->AddRef();
}
CommitSession::~CommitSession(){context->Release();owner->Release();}
STDMETHODIMP CommitSession::QueryInterface(REFIID id,void** out){
 if(!out)return E_POINTER;
 *out=nullptr;
 if(id!=IID_IUnknown&&id!=IID_ITfEditSession)return E_NOINTERFACE;
 *out=static_cast<ITfEditSession*>(this);AddRef();return S_OK;
}
STDMETHODIMP CommitSession::DoEditSession(TfEditCookie cookie){
 if(owner->composition && owner->compositionContext==context) {
  HRESULT hr=owner->ApplyComposition(cookie,context,text,true);
  LogCommit(L"Composition Commit",hr);
  return hr;
 }
 ITfInsertAtSelection* ins=nullptr;
 HRESULT hr=context->QueryInterface(IID_PPV_ARGS(&ins));
 if(FAILED(hr))return hr;
 ITfRange* range=nullptr;
 hr=ins->InsertTextAtSelection(cookie,0,text.c_str(),(LONG)text.size(),&range);
 LogCommit(L"InsertTextAtSelection",hr);
 if(SUCCEEDED(hr) && range){
  HRESULT moveHr=range->Collapse(cookie,TF_ANCHOR_END);
  if(SUCCEEDED(moveHr)){
   TF_SELECTION sel{};
   sel.range=range;
   sel.style.ase=TF_AE_NONE;
   sel.style.fInterimChar=FALSE;
   moveHr=context->SetSelection(cookie,1,&sel);
  }
  LogCommit(L"MoveCaretToEnd",moveHr);
 }
 if(range)range->Release();
 ins->Release();return hr;
}

class Factory final : public IClassFactory {
 LONG refs=1;
public:
 STDMETHODIMP QueryInterface(REFIID id,void** out) override {
  if(!out)return E_POINTER;
  *out=nullptr;
  if(id!=IID_IUnknown&&id!=IID_IClassFactory)return E_NOINTERFACE;
  *out=static_cast<IClassFactory*>(this);AddRef();return S_OK;
 }
 STDMETHODIMP_(ULONG) AddRef() override{return InterlockedIncrement(&refs);}
 STDMETHODIMP_(ULONG) Release() override{auto n=InterlockedDecrement(&refs);if(!n)delete this;return n;}
 STDMETHODIMP CreateInstance(IUnknown* outer,REFIID id,void** out) override {
  if(outer)return CLASS_E_NOAGGREGATION;
  LogProcessEvent(L"Factory CreateInstance",S_OK);
  auto o=new TextService();
  HRESULT hr=o->QueryInterface(id,out);
  LogProcessEvent(L"Factory CreateInstance result",hr);
  o->Release();return hr;
 }
 STDMETHODIMP LockServer(BOOL lock) override {
  if(lock)InterlockedIncrement(&g_locks);
  else InterlockedDecrement(&g_locks);
  return S_OK;
 }
};

extern "C" BOOL WINAPI DllMain(HINSTANCE h,DWORD why,LPVOID){
 if(why==DLL_PROCESS_ATTACH){g_module=h;DisableThreadLibraryCalls(h);}
 return TRUE;
}
// Use the signatures declared by Windows SDK, exported through CangjieTSF.def.
STDAPI DllGetClassObject(REFCLSID clsid,REFIID iid,void** out){
 LogProcessEvent(L"DllGetClassObject entry",S_OK);
 if(clsid!=CLSID_Cangjie)return CLASS_E_CLASSNOTAVAILABLE;
 auto f=new Factory();
 auto hr=f->QueryInterface(iid,out);
 f->Release();LogProcessEvent(L"DllGetClassObject result",hr);return hr;
}
STDAPI DllCanUnloadNow(){return (g_objects==0&&g_locks==0)?S_OK:S_FALSE;}

static HRESULT ComRegistry(bool add){
 wchar_t cls[64]{};
 StringFromGUID2(CLSID_Cangjie,cls,64);
 std::wstring key=L"Software\\Classes\\CLSID\\"+std::wstring(cls);
 if(!add){RegDeleteTreeW(HKEY_CURRENT_USER,key.c_str());return S_OK;}
 HKEY h=nullptr;
 LONG r=RegCreateKeyExW(HKEY_CURRENT_USER,(key+L"\\InprocServer32").c_str(),
  0,nullptr,0,KEY_SET_VALUE,nullptr,&h,nullptr);
 if(r!=ERROR_SUCCESS)return HRESULT_FROM_WIN32(r);
 auto path=ModulePath();
 RegSetValueExW(h,nullptr,0,REG_SZ,(const BYTE*)path.c_str(),(DWORD)((path.size()+1)*sizeof(wchar_t)));
 const wchar_t* model=L"Apartment";
 RegSetValueExW(h,L"ThreadingModel",0,REG_SZ,(const BYTE*)model,(DWORD)((wcslen(model)+1)*sizeof(wchar_t)));
 RegCloseKey(h);return S_OK;
}
static void LogRegistration(const wchar_t* stage,HRESULT hr);
static HRESULT ProfileRegistry(bool add){
 ITfInputProcessorProfiles* p=nullptr;
 HRESULT hr=CoCreateInstance(CLSID_TF_InputProcessorProfiles,nullptr,
  CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&p));
 LogRegistration(L"Profile CoCreateInstance",hr);
 if(FAILED(hr))return hr;
 if(add){
  hr=p->Register(CLSID_Cangjie);
  LogRegistration(L"Profile Register",hr);
  if(SUCCEEDED(hr)){
   const wchar_t* name=L"倉頡五代";
   auto path=ModulePath();
   hr=p->AddLanguageProfile(CLSID_Cangjie,LANG_ZHTW,GUID_Profile,
    name,(ULONG)wcslen(name),path.c_str(),0,0);
   LogRegistration(L"Profile AddLanguageProfile",hr);
   if(SUCCEEDED(hr)){
    HRESULT enabled=p->EnableLanguageProfile(CLSID_Cangjie,LANG_ZHTW,GUID_Profile,TRUE);
    LogRegistration(L"Profile EnableLanguageProfile",enabled);
    if(FAILED(enabled))hr=enabled;
   }
  }
 }else{
  hr=p->Unregister(CLSID_Cangjie);
  LogRegistration(L"Profile Unregister",hr);
 }
 p->Release();return hr;
}
// Registration diagnostics: %TEMP%\CangjieTSF-register.log
static void LogRegistration(const wchar_t* stage,HRESULT hr){
 wchar_t temp[MAX_PATH]{};
 DWORD n=GetTempPathW(MAX_PATH,temp);
 if(!n||n>=MAX_PATH)return;
 std::wstring path=std::wstring(temp)+L"CangjieTSF-register.log";
 HANDLE h=CreateFileW(path.c_str(),FILE_APPEND_DATA,FILE_SHARE_READ,nullptr,
  OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(h==INVALID_HANDLE_VALUE)return;
 wchar_t line[256]{};
 int count=swprintf_s(line,L"%s: 0x%08lX\r\n",stage,(unsigned long)hr);
 if(count>0){
  // Log ASCII-safe HRESULT plus UTF-16 stage label as UTF-16LE.
  DWORD written=0;
  WriteFile(h,line,(DWORD)(count*sizeof(wchar_t)),&written,nullptr);
 }
 CloseHandle(h);
}
static HRESULT RegisterCategory(bool add){
 ITfCategoryMgr* c=nullptr;
 HRESULT hr=CoCreateInstance(CLSID_TF_CategoryMgr,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&c));
 if(FAILED(hr))return hr;
 hr=add ? c->RegisterCategory(CLSID_Cangjie,GUID_TFCAT_TIP_KEYBOARD,CLSID_Cangjie)
        : c->UnregisterCategory(CLSID_Cangjie,GUID_TFCAT_TIP_KEYBOARD,CLSID_Cangjie);
 if(SUCCEEDED(hr)){
  HRESULT tray=add ? c->RegisterCategory(CLSID_Cangjie,GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT,CLSID_Cangjie)
                   : c->UnregisterCategory(CLSID_Cangjie,GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT,CLSID_Cangjie);
  LogRegistration(L"Category SysTraySupport",tray);
  if(FAILED(tray))hr=tray;
  }
  if(SUCCEEDED(hr)){
   HRESULT immersive=add ? c->RegisterCategory(CLSID_Cangjie,GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT,CLSID_Cangjie)
                         : c->UnregisterCategory(CLSID_Cangjie,GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT,CLSID_Cangjie);
   LogRegistration(L"Category ImmersiveSupport",immersive);
   if(FAILED(immersive))hr=immersive;
  }
 c->Release();return hr;
}
extern "C" __declspec(dllexport) HRESULT __stdcall DllRegisterServer(){
 HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
 LogRegistration(L"CoInitializeEx",init);
 if(FAILED(init))return init;
 HRESULT hr=ComRegistry(true);
 LogRegistration(L"ComRegistry",hr);
 if(SUCCEEDED(hr)){
  hr=ProfileRegistry(true);
  LogRegistration(L"ProfileRegistry",hr);
 }
 if(SUCCEEDED(hr)){
  hr=RegisterCategory(true);
  LogRegistration(L"RegisterCategory",hr);
 }
 CoUninitialize();
 return hr;
}
extern "C" __declspec(dllexport) HRESULT __stdcall DllUnregisterServer(){
 HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
 LogRegistration(L"Unregister CoInitializeEx",init);
 if(FAILED(init))return init;
 HRESULT category=RegisterCategory(false);
 LogRegistration(L"UnregisterCategory",category);
 HRESULT profile=ProfileRegistry(false);
 LogRegistration(L"Unregister ProfileRegistry",profile);
 HRESULT com=ComRegistry(false);
 LogRegistration(L"Unregister ComRegistry",com);
 CoUninitialize();
 // Removal of a missing category/profile may fail harmlessly; preserve COM deletion errors.
 return com;
}
