#include <windows.h>
#include <msctf.h>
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

static HMODULE g_module = nullptr;
static LONG g_objects = 0, g_locks = 0;
static const CLSID CLSID_Cangjie = {0x9b9b08f5,0x8f51,0x4a6d,{0x9a,0x8b,0xb4,0xe9,0x61,0x77,0x02,0x91}};
static const GUID GUID_Profile = {0x24dd97cc,0x9e81,0x4eb7,{0x88,0x70,0xb6,0x53,0x92,0xe3,0x6c,0x12}};
static constexpr LANGID LANG_ZHTW = 0x0404;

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
static wchar_t Punctuation(WPARAM vk){
 switch(vk){
 case VK_OEM_COMMA:return (GetKeyState(VK_SHIFT)&0x8000)?L'「':L'，';
 case VK_OEM_PERIOD:return (GetKeyState(VK_SHIFT)&0x8000)?L'」':L'。';
 case VK_OEM_2:return L'、';
 case VK_OEM_1:return L'；';
 case VK_OEM_7:return (GetKeyState(VK_SHIFT)&0x8000)?L'：':L'「';
 case VK_OEM_4:return L'【';
 case VK_OEM_6:return L'】';
 default:return 0;
 }
}
static const wchar_t* ROOTS=L"日月金木水火土竹戈十大中一弓人心手口尸廿山女田難卜";
static std::wstring Roots(const std::wstring& code){
 std::wstring r;for(wchar_t c:code)if(c>=L'a'&&c<=L'y')r+=ROOTS[c-L'a'];return r;
}
static LRESULT CALLBACK CandidateWndProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l){
 if(msg==WM_NCCREATE){SetWindowLongPtrW(hwnd,GWLP_USERDATA,(LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);return TRUE;}
 if(msg==WM_PAINT){
  PAINTSTRUCT ps{};HDC dc=BeginPaint(hwnd,&ps);RECT rect{};GetClientRect(hwnd,&rect);
  HBRUSH brush=CreateSolidBrush(RGB(255,251,240));FillRect(dc,&rect,brush);DeleteObject(brush);
  HFONT font=CreateFontW(-20,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
   OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft JhengHei UI");
  auto old=(HFONT)SelectObject(dc,font);SetBkMode(dc,TRANSPARENT);
  auto text=(const std::wstring*)GetWindowLongPtrW(hwnd,GWLP_USERDATA);
  if(text)DrawTextW(dc,text->c_str(),-1,&rect,DT_LEFT|DT_TOP|DT_NOPREFIX);
  SelectObject(dc,old);DeleteObject(font);EndPaint(hwnd,&ps);return 0;
 }
 return DefWindowProcW(hwnd,msg,w,l);
}
static void RegisterCandidateWindow(){
 static std::once_flag once;std::call_once(once,[]{
  WNDCLASSW wc{};wc.lpfnWndProc=CandidateWndProc;wc.hInstance=g_module;
  wc.lpszClassName=L"CangjieTSFPopup";RegisterClassW(&wc);
 });
}
class TextService;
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

class TextService final : public ITfTextInputProcessor, public ITfKeyEventSink {
 LONG refs=1;
 ITfThreadMgr* mgr=nullptr;
 TfClientId client=TF_CLIENTID_NULL;
 std::wstring buffer;
 bool englishMode=false;
 bool shiftPressed=false;
 bool shiftChord=false;
 bool leftShiftHeld=false;
 size_t page=0;
 std::vector<Entry> candidates;
 HWND popup=nullptr;
 std::wstring popupText;
 void ShowPopup(){
  if(!popup)return;
  if(buffer.empty()){ShowWindow(popup,SW_HIDE);return;}
  popupText=L"組字："+buffer+L"  "+Roots(buffer)+L"\r\n";
  if(candidates.empty())popupText+=L"無候選字";
  for(size_t i=page*9;i<candidates.size()&&i<(page+1)*9;++i)
   popupText+=std::to_wstring(i-page*9+1)+L". "+candidates[i].word+L" "+Roots(candidates[i].code)+L"\r\n";
  POINT pos{};GUITHREADINFO gi{};gi.cbSize=sizeof(gi);
  if(GetGUIThreadInfo(0,&gi)&&gi.hwndCaret){pos.x=gi.rcCaret.left;pos.y=gi.rcCaret.bottom+4;ClientToScreen(gi.hwndCaret,&pos);}
  else GetCursorPos(&pos);
  SetWindowPos(popup,HWND_TOPMOST,pos.x,pos.y,350,265,SWP_NOACTIVATE|SWP_SHOWWINDOW);
  InvalidateRect(popup,nullptr,TRUE);
 }
 void Update() {
  candidates.clear();page=0;
  auto it=g_dict.find(buffer);
  if(it!=g_dict.end()) candidates=it->second;
  ShowPopup();
 }
 void Clear(){buffer.clear();candidates.clear();page=0;ShowPopup();}
 bool IsHandled(WPARAM vk) const {
  if(vk==VK_SHIFT || vk==VK_LSHIFT)return true;
  if(vk==VK_RSHIFT)return false;
  if(englishMode)return false;
  if((GetKeyState(VK_CONTROL)&0x8000)||(GetKeyState(VK_MENU)&0x8000))return false;
  if((vk==VK_OEM_7||vk==VK_OEM_COMMA||vk==VK_OEM_PERIOD) && (GetKeyState(VK_SHIFT)&0x8000))return true;
  if(GetKeyState(VK_SHIFT)&0x8000)return false;
  if(Punctuation(vk))return true;
  if(vk>='A'&&vk<='Y')return true;
  if(buffer.empty())return false;
  return vk==VK_SPACE||vk==VK_RETURN||vk==VK_ESCAPE||vk==VK_BACK||
   vk==VK_NEXT||vk==VK_PRIOR||(vk>='1'&&vk<='9');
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
  else if(id==IID_ITfKeyEventSink)
   *out=static_cast<ITfKeyEventSink*>(this);
  else return E_NOINTERFACE;
  AddRef();return S_OK;
 }
 STDMETHODIMP_(ULONG) AddRef() override{return InterlockedIncrement(&refs);}
 STDMETHODIMP_(ULONG) Release() override{auto n=InterlockedDecrement(&refs);if(!n)delete this;return n;}
 STDMETHODIMP Activate(ITfThreadMgr* tm,TfClientId id) override {
  if(!tm)return E_INVALIDARG;
  mgr=tm;mgr->AddRef();client=id;
  LoadDictionary();
  RegisterCandidateWindow();
  popup=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST,
   L"CangjieTSFPopup",L"",WS_POPUP|WS_BORDER,0,0,350,265,nullptr,nullptr,g_module,&popupText);
  ITfKeystrokeMgr* keys=nullptr;
  HRESULT hr=mgr->QueryInterface(IID_PPV_ARGS(&keys));
  if(SUCCEEDED(hr)){
   hr=keys->AdviseKeyEventSink(client,this,TRUE);
   keys->Release();
  }
  return hr;
 }
 STDMETHODIMP Deactivate() override {
  if(mgr){
   ITfKeystrokeMgr* keys=nullptr;
   if(SUCCEEDED(mgr->QueryInterface(IID_PPV_ARGS(&keys)))){
    keys->UnadviseKeyEventSink(client);
    keys->Release();
   }
   mgr->Release();mgr=nullptr;
  }
  Clear();if(popup){DestroyWindow(popup);popup=nullptr;}
  return S_OK;
 }
 STDMETHODIMP OnSetFocus(BOOL focus) override{if(!focus){Clear();leftShiftHeld=false;shiftChord=false;}return S_OK;}
 // Required sixth ITfKeyEventSink method (fixes C2259).
 STDMETHODIMP OnPreservedKey(ITfContext*,REFGUID,BOOL* eaten) override {
  if(!eaten)return E_POINTER;
  *eaten=FALSE;return S_OK;
 }
 STDMETHODIMP OnTestKeyDown(ITfContext*,WPARAM vk,LPARAM lp,BOOL* eaten) override {
  if(!eaten)return E_POINTER;
  bool left=(vk==VK_LSHIFT)||(vk==VK_SHIFT&&((lp>>16)&0xff)==0x2a);
  if(left){*eaten=TRUE;return S_OK;}
  if(leftShiftHeld)shiftChord=true;
  *eaten=IsHandled(vk)?TRUE:FALSE;return S_OK;
 }
 STDMETHODIMP OnTestKeyUp(ITfContext*,WPARAM vk,LPARAM lp,BOOL* eaten) override {
  if(!eaten)return E_POINTER;
  *eaten=((vk==VK_LSHIFT)||(vk==VK_SHIFT&&((lp>>16)&0xff)==0x2a))?TRUE:FALSE;
  return S_OK;
 }
 STDMETHODIMP OnKeyUp(ITfContext*,WPARAM vk,LPARAM lp,BOOL* eaten) override {
  if(!eaten)return E_POINTER;
  bool left=(vk==VK_LSHIFT)||(vk==VK_SHIFT&&((lp>>16)&0xff)==0x2a);
  *eaten=left?TRUE:FALSE;
  if(left){
   if(leftShiftHeld&&!shiftChord){englishMode=!englishMode;Clear();LogCommit(L"EnglishMode",englishMode?S_OK:S_FALSE);}
   leftShiftHeld=false;shiftChord=false;
  }
  return S_OK;
 }
 STDMETHODIMP OnKeyDown(ITfContext* ctx,WPARAM vk,LPARAM lp,BOOL* eaten) override {
  if(!eaten)return E_POINTER;
  bool left=(vk==VK_LSHIFT)||(vk==VK_SHIFT&&((lp>>16)&0xff)==0x2a);
  if(left){leftShiftHeld=true;shiftChord=false;*eaten=TRUE;return S_OK;}
  if(leftShiftHeld)shiftChord=true;
  *eaten=IsHandled(vk)?TRUE:FALSE;
  if(!*eaten)return S_OK;
  if(wchar_t mark=Punctuation(vk)){
   std::wstring result;
   if(!buffer.empty()&&!candidates.empty()){
    size_t idx=page*9;
    if(idx>=candidates.size())idx=0;
    result=candidates[idx].word;
   }
   result+=mark;
   Commit(ctx,result);
   Clear();return S_OK;
  }
  if(vk>='A'&&vk<='Y'){
   if(buffer.size()<5)buffer+=wchar_t(L'a'+vk-'A');
   Update();return S_OK;
  }
  if(vk==VK_ESCAPE){Clear();return S_OK;}
  if(vk==VK_BACK){if(!buffer.empty())buffer.pop_back();Update();return S_OK;}
  if(vk==VK_NEXT){if((page+1)*9<candidates.size())++page;ShowPopup();return S_OK;}
  if(vk==VK_PRIOR){if(page)--page;ShowPopup();return S_OK;}
  size_t index=page*9;
  if(vk>='1'&&vk<='9')index+=vk-'1';
  if(index<candidates.size())Commit(ctx,candidates[index].word);
  Clear();return S_OK;
 }
};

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
  auto o=new TextService();
  HRESULT hr=o->QueryInterface(id,out);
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
 if(clsid!=CLSID_Cangjie)return CLASS_E_CLASSNOTAVAILABLE;
 auto f=new Factory();
 auto hr=f->QueryInterface(iid,out);
 f->Release();return hr;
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
   const wchar_t* name=L"自訂倉頡五代";
   auto path=ModulePath();
   hr=p->AddLanguageProfile(CLSID_Cangjie,LANG_ZHTW,GUID_Profile,
    name,(ULONG)wcslen(name),path.c_str(),0,0);
   LogRegistration(L"Profile AddLanguageProfile",hr);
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
