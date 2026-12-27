// What the menu asks of Windows: the texts drawn by GDI, its dialogs, a tool run in a job, a mod's picture. The same
// names answered by Linux are in linux.hpp. Included by menu.cpp.
#pragma once
#include <shobjidl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <wincodec.h>

namespace sys {
static const wchar_t kGame[] = L"dolnative.exe";
static const wchar_t kDefaultBackend[] = L"d3d12";

static std::wstring widen(const std::string& s, unsigned codepage) {
  std::wstring w(MultiByteToWideChar(codepage, 0, s.data(), int(s.size()), nullptr, 0), L'\0');
  MultiByteToWideChar(codepage, 0, s.data(), int(s.size()), w.data(), int(w.size()));
  return w;
}
static std::string narrow(const std::wstring& w) {
  std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr);
  return s;
}
static void set_env(const wchar_t* name, const wchar_t* value) { SetEnvironmentVariableW(name, value); } // null: none
static fs::path program() {
  wchar_t exe[MAX_PATH] = L"";
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  return exe;
}
static void console() { // for --list: a pipe or a file, the CRT already writes there; else the console it was started from
  const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  if ((!out || out == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS)) freopen("CONOUT$", "w", stdout);
}
static void start() { CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); }

// The Python that runs the tools: the launcher's own (DOLN_PYTHON, or the package's), else the py launcher of python.org's
// installer, else python on PATH (Microsoft Store builds have no py)
static const std::wstring& python(const fs::path& root) {
  static const std::wstring p = [&] {
    if (const wchar_t* e = _wgetenv(L"DOLN_PYTHON"); e && *e) return L"\"" + std::wstring(e) + L"\"";
    std::error_code none;
    if (const fs::path own = root / "python" / "python.exe"; fs::exists(own, none)) return L"\"" + own.wstring() + L"\"";
    wchar_t found[MAX_PATH];
    return std::wstring(SearchPathW(nullptr, L"py.exe", nullptr, MAX_PATH, found, nullptr) ? L"py -3" : L"python");
  }();
  return p;
}

// ---- dialogs ----
struct Filter { std::wstring name, patterns; }; // "*.gci;*.gcs"
enum Kind { FOLDER, ONE_FILE, FILES };
static std::vector<fs::path> choose(Kind kind, SDL_Window* window, const std::wstring& title, const std::vector<Filter>& filters) {
  std::vector<fs::path> out;
  IFileOpenDialog* dialog = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return out;
  FILEOPENDIALOGOPTIONS options = 0;
  dialog->GetOptions(&options);
  dialog->SetOptions(options | FOS_FORCEFILESYSTEM | (kind == FOLDER ? FOS_PICKFOLDERS : kind == FILES ? FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST : 0));
  if (!title.empty()) dialog->SetTitle(title.c_str());
  std::vector<COMDLG_FILTERSPEC> specs;
  for (const Filter& f : filters) specs.push_back({f.name.c_str(), f.patterns.c_str()});
  if (!specs.empty()) dialog->SetFileTypes(UINT(specs.size()), specs.data());
  const HWND owner = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
  IShellItemArray* items = nullptr;
  DWORD n = 0;
  if (SUCCEEDED(dialog->Show(owner)) && SUCCEEDED(dialog->GetResults(&items))) {
    items->GetCount(&n);
    for (DWORD i = 0; i < n; ++i) {
      IShellItem* item = nullptr;
      wchar_t* path = nullptr;
      if (FAILED(items->GetItemAt(i, &item))) continue;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) out.push_back(path), CoTaskMemFree(path);
      item->Release();
    }
    items->Release();
  }
  dialog->Release();
  return out;
}

// ---- text (any character of the titles, smoothed) ----
struct Picture { int w = 0, h = 0; std::vector<uint32_t> pixels; }; // ARGB; its size alone when nothing is drawn
struct Letters {
  HDC dc = CreateCompatibleDC(nullptr);
  std::map<std::wstring, HFONT> fonts;

  // white, the coverage as alpha. width > 0: the text's room in pixels (cut with "…" on one line, wrapped when wrap)
  Picture draw(const std::wstring& s, int px, bool bold, bool mono, int width, bool wrap) {
    const std::wstring face = mono ? L"Consolas" : L"Segoe UI";
    HFONT& font = fonts[face + L"|" + std::to_wstring(px) + (bold ? L"b" : L"")];
    if (!font)
      font = CreateFontW(-px, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                         CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face.c_str());
    SelectObject(dc, font);
    const UINT flags = DT_NOPREFIX | (wrap ? DT_WORDBREAK : DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT r{0, 0, width > 0 ? width : 1 << 20, 0};
    DrawTextW(dc, s.c_str(), -1, &r, flags | DT_CALCRECT);
    Picture out;
    out.w = width > 0 ? std::min<int>(r.right, width) : r.right, out.h = r.bottom;
    if (out.w <= 0 || out.h <= 0) return out;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = out.w, info.bmiHeader.biHeight = -out.h;
    info.bmiHeader.biPlanes = 1, info.bmiHeader.biBitCount = 32, info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap) return out;
    HGDIOBJ old = SelectObject(dc, bitmap);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    RECT area{0, 0, out.w, out.h};
    DrawTextW(dc, s.c_str(), -1, &area, flags);
    GdiFlush();
    const auto* p = static_cast<const uint32_t*>(bits);
    out.pixels.resize(size_t(out.w) * size_t(out.h));
    for (size_t i = 0; i < out.pixels.size(); ++i) { // white on black: the coverage becomes the alpha
      const uint32_t c = p[i], a = std::max({c & 0xFF, c >> 8 & 0xFF, c >> 16 & 0xFF});
      out.pixels[i] = a << 24 | 0xFFFFFF;
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    return out;
  }
};

// ---- a tool of dolnative run by Python in a job: its compilers and the game die with it ----
struct Process {
  HANDLE process = nullptr, job = nullptr, out = nullptr;

  // arguments: the tool, then its own. low: gives way to everything else
  bool start(const fs::path& root, const std::vector<std::wstring>& arguments, bool low) {
    std::wstring command = python(root) + L" -u";
    for (const std::wstring& a : arguments) command += L" \"" + a + L"\"";
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE write = nullptr;
    if (!CreatePipe(&out, &write, &inherit, 0)) return false;
    SetHandleInformation(out, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul, si.hStdOutput = si.hStdError = write;
    PROCESS_INFORMATION pi{};
    // a console without a window: python's children (cmake, clang, the game) share it instead of opening theirs
    const bool started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW | CREATE_SUSPENDED | (low ? BELOW_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS),
                                        nullptr, root.c_str(), &si, &pi);
    CloseHandle(write);
    CloseHandle(nul);
    if (!started) return CloseHandle(std::exchange(out, nullptr)), false;
    job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    process = pi.hProcess;
    return true;
  }
  size_t read(char* buffer, size_t size) { // what it wrote; 0: it will write nothing more
    DWORD n = 0;
    return ReadFile(out, buffer, DWORD(size), &n, nullptr) ? n : 0;
  }
  bool ended(unsigned ms) const { return WaitForSingleObject(process, ms) == WAIT_OBJECT_0; }
  uint32_t code() const {
    DWORD c = 0;
    GetExitCodeProcess(process, &c);
    return c;
  }
  void kill() { // with all it started
    if (job) TerminateJobObject(job, 1);
  }
  // a visible window of a process of the job: the game's
  bool window(bool) {
    struct Search { HANDLE job; bool found; } search{job, false};
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
      auto* s = reinterpret_cast<Search*>(p);
      DWORD pid = 0;
      if (!IsWindowVisible(w) || !GetWindowThreadProcessId(w, &pid)) return TRUE;
      if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        BOOL in = FALSE;
        s->found = IsProcessInJob(h, s->job, &in) && in;
        CloseHandle(h);
      }
      return !s->found;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
  }
  ~Process() {
    for (HANDLE h : {process, job, out})
      if (h) CloseHandle(h);
  }
};

// Asks a game whose shaders are being compiled to stop cleanly (runtime/natives_vi.c)
struct StopShaders {
  HANDLE event = CreateEventW(nullptr, TRUE, FALSE, L"Local\\dolnative-shaders-stop");
  explicit StopShaders(const fs::path&) {}
  void ask() { SetEvent(event); }
  void clear() { ResetEvent(event); }
};

// ---- pictures ----
static Picture read_picture(const fs::path& file) {
  Picture out;
  IWICImagingFactory* factory = nullptr;
  IWICBitmapDecoder* decoder = nullptr;
  IWICBitmapFrameDecode* frame = nullptr;
  IWICFormatConverter* pixels = nullptr;
  UINT w = 0, h = 0;
  if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
      SUCCEEDED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
      SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)) && w && h && w <= 4096 && h <= 4096 &&
      SUCCEEDED(factory->CreateFormatConverter(&pixels)) &&
      SUCCEEDED(pixels->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
    out.pixels.resize(size_t(w) * h);
    if (SUCCEEDED(pixels->CopyPixels(nullptr, w * 4, w * h * 4, reinterpret_cast<BYTE*>(out.pixels.data())))) out.w = int(w), out.h = int(h);
  }
  for (IUnknown* u : {static_cast<IUnknown*>(pixels), static_cast<IUnknown*>(frame), static_cast<IUnknown*>(decoder), static_cast<IUnknown*>(factory)})
    if (u) u->Release();
  return out;
}
static SDL_Surface* logo(const fs::path&) { // (logo.rc)
  HMODULE app = GetModuleHandleW(nullptr);
  HRSRC res = FindResourceW(app, MAKEINTRESOURCEW(101), RT_RCDATA);
  const void* data = res ? LockResource(LoadResource(app, res)) : nullptr;
  return data ? SDL_LoadPNG_IO(SDL_IOFromConstMem(data, SizeofResource(app, res)), true) : nullptr;
}

// the user folders Dolphin may have
static std::vector<fs::path> dolphin_roots() {
  std::vector<fs::path> roots;
  wchar_t path[MAX_PATH];
  DWORD size = sizeof path;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Dolphin Emulator", L"UserConfigPath", RRF_RT_REG_SZ, nullptr, path, &size) == ERROR_SUCCESS) roots.push_back(path);
  if (const wchar_t* d = _wgetenv(L"APPDATA")) roots.push_back(fs::path(d) / "Dolphin Emulator");
  if (PWSTR d = nullptr; SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &d))) roots.push_back(fs::path(d) / "Dolphin Emulator"), CoTaskMemFree(d);
  return roots;
}
} // namespace sys
