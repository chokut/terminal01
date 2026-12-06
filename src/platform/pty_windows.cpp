#include "pty_process.hpp"

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace term {

namespace {

std::string toNarrow(const std::wstring& wide) {
  if (wide.empty()) return std::string();
  int len = WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                                static_cast<int>(wide.size()), nullptr, 0,
                                nullptr, nullptr);
  std::string out(static_cast<size_t>(len), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                      out.data(), len, nullptr, nullptr);
  return out;
}

void logWin(const char* fmt, ...) {
  wchar_t exe[MAX_PATH]{};
  DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  std::wstring path(exe, n);
  size_t slash = path.find_last_of(L"\\/");
  if (slash != std::wstring::npos) path.resize(slash + 1);
  else path.clear();
  path += L"ssh_term_pty.log";
  FILE* f = std::fopen(toNarrow(path).c_str(), "a");
  if (!f) return;
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(f, fmt, ap);
  va_end(ap);
  std::fputc('\n', f);
  std::fclose(f);
}

std::wstring toWide(const std::string& utf8) {
  if (utf8.empty()) return std::wstring();
  int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
                                static_cast<int>(utf8.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                      out.data(), len);
  return out;
}

std::wstring quoteArg(const std::string& arg) {
  std::wstring wide = toWide(arg);
  bool needQuote = wide.find_first_of(L" \t\"") != std::wstring::npos;
  if (!needQuote) return wide;
  std::wstring out = L"\"";
  for (wchar_t c : wide) {
    if (c == L'"') out += L"\\\"";
    else out += c;
  }
  out += L"\"";
  return out;
}

class PtyWindows final : public IPtyProcess {
 public:
  ~PtyWindows() override { closeAll(); }

  bool spawn(const std::vector<std::string>& args, uint16_t cols,
             uint16_t rows) override {
    if (!args.empty()) {
      // Nothing to do; kept for symmetry with the Linux implementation.
    }
    cols_ = cols;
    rows_ = rows;
    logWin("spawn start %ux%u", cols, rows);

    // The pseudoconsole duplicates the read/write handles into conhost.
    if (!CreatePipe(&in_read_, &in_write_, nullptr, 0)) return false;
    if (!CreatePipe(&out_read_, &out_write_, nullptr, 0)) {
      closeAll();
      return false;
    }

    COORD size;
    size.X = static_cast<short>(cols);
    size.Y = static_cast<short>(rows);
    HRESULT hr = CreatePseudoConsole(size, in_read_, out_write_, 0, &hpc_);
    if (FAILED(hr)) {
      logWin("CreatePseudoConsole failed hr=0x%08lx", static_cast<unsigned long>(hr));
      closeAll();
      return false;
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    // Do NOT set STARTF_USESTDHANDLES: the pseudoconsole attribute supplies
    // the child's console std handles. Redirecting them to the pipe handles
    // bypasses conhost and breaks input forwarding.

    size_t attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    attr_list_ = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
        HeapAlloc(GetProcessHeap(), 0, attr_size));
    if (!attr_list_) {
      closeAll();
      return false;
    }
    if (!InitializeProcThreadAttributeList(attr_list_, 1, 0, &attr_size)) {
      logWin("InitializeProcThreadAttributeList failed err=%lu", GetLastError());
      closeAll();
      return false;
    }
    if (!UpdateProcThreadAttribute(attr_list_, 0,
                                   PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, hpc_,
                                   sizeof(HPCON), nullptr, nullptr)) {
      logWin("UpdateProcThreadAttribute failed err=%lu", GetLastError());
      closeAll();
      return false;
    }
    // Required: without lpAttributeList the STARTUPINFOEX is ignored and the
    // child gets its own console instead of the pseudoconsole.
    si.lpAttributeList = attr_list_;

    std::wstring cmdline;
    for (size_t i = 0; i < args.size(); ++i) {
      if (i) cmdline += L" ";
      cmdline += quoteArg(args[i]);
    }
    std::vector<wchar_t> mutable_cmd(cmdline.begin(), cmdline.end());
    mutable_cmd.push_back(L'\0');

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, mutable_cmd.data(), nullptr, nullptr,
                             FALSE, EXTENDED_STARTUPINFO_PRESENT, nullptr,
                             nullptr, &si.StartupInfo, &pi);
    if (!ok) {
      logWin("CreateProcessW failed err=%lu cmd=%s", GetLastError(),
             toNarrow(cmdline).c_str());
      closeAll();
      return false;
    }

    // The parent no longer needs the conhost-side handles.
    CloseHandle(in_read_);
    in_read_ = INVALID_HANDLE_VALUE;
    CloseHandle(out_write_);
    out_write_ = INVALID_HANDLE_VALUE;

    h_process_ = pi.hProcess;
    h_thread_ = pi.hThread;
    alive_ = true;

    reader_ = std::thread([this] { readerLoop(); });
    logWin("spawn ok pid=%lu", pi.dwProcessId);
    return true;
  }

  ptrdiff_t read(uint8_t* buffer, size_t max_bytes) override {
    if (max_bytes == 0) return -1;
    std::lock_guard<std::mutex> lock(mutex_);
    if (buffer_.empty()) return 0;
    size_t n = std::min(max_bytes, buffer_.size());
    std::copy(buffer_.begin(), buffer_.begin() + n, buffer);
    buffer_.erase(buffer_.begin(), buffer_.begin() + n);
    return static_cast<ptrdiff_t>(n);
  }

  ptrdiff_t write(const uint8_t* data, size_t bytes) override {
    if (in_write_ == INVALID_HANDLE_VALUE || bytes == 0) return -1;
    DWORD written = 0;
    if (!WriteFile(in_write_, data, static_cast<DWORD>(bytes), &written,
                   nullptr)) {
      logWin("write %zu failed err=%lu", bytes, GetLastError());
      return -1;
    }
    logWin("write %zu -> %lu", bytes, written);
    return static_cast<ptrdiff_t>(written);
  }

  void resize(uint16_t cols, uint16_t rows) override {
    cols_ = cols;
    rows_ = rows;
    if (!hpc_) return;
    COORD size;
    size.X = static_cast<short>(cols);
    size.Y = static_cast<short>(rows);
    ResizePseudoConsole(hpc_, size);
  }

  bool is_alive() const override {
    if (!alive_) return false;
    if (h_process_ == INVALID_HANDLE_VALUE) return false;
    if (WaitForSingleObject(h_process_, 0) == WAIT_OBJECT_0) {
      DWORD code = 0;
      GetExitCodeProcess(h_process_, &code);
      logWin("child exited code=%lu", code);
      alive_ = false;
      return false;
    }
    return true;
  }

 private:
  void readerLoop() {
    std::vector<uint8_t> chunk(4096);
    while (!stop_) {
      DWORD avail = 0;
      BOOL ok = PeekNamedPipe(out_read_, nullptr, 0, nullptr, &avail, nullptr);
      if (!ok) {
        if (!stop_) logWin("reader PeekNamedPipe failed err=%lu", GetLastError());
        break;
      }
      if (avail == 0) {
        Sleep(5);
        continue;
      }
      DWORD want = static_cast<DWORD>(std::min<size_t>(avail, chunk.size()));
      DWORD got = 0;
      ok = ReadFile(out_read_, chunk.data(), want, &got, nullptr);
      if (!ok || got == 0) {
        if (!stop_) logWin("reader ReadFile failed err=%lu", GetLastError());
        break;
      }
      std::lock_guard<std::mutex> lock(mutex_);
      buffer_.insert(buffer_.end(), chunk.begin(), chunk.begin() + got);
    }
  }

  void closeAll() {
    logWin("closeAll begin");
    // 1) Stop the polling reader first so it never blocks in ReadFile.
    stop_ = true;
    if (reader_.joinable()) reader_.join();
    logWin("closeAll reader joined");

    // 2) Close the parent-side pipe handles to signal EOF to conhost.
    if (in_write_ != INVALID_HANDLE_VALUE) {
      CloseHandle(in_write_);
      in_write_ = INVALID_HANDLE_VALUE;
    }
    if (out_read_ != INVALID_HANDLE_VALUE) {
      CloseHandle(out_read_);
      out_read_ = INVALID_HANDLE_VALUE;
    }

    // 3) Terminate the child before tearing down the pseudoconsole.
    if (alive_ && h_process_ != INVALID_HANDLE_VALUE) {
      TerminateProcess(h_process_, 0);
      WaitForSingleObject(h_process_, 1000);
      alive_ = false;
      logWin("closeAll child terminated");
    }
    if (h_thread_ != INVALID_HANDLE_VALUE) {
      CloseHandle(h_thread_);
      h_thread_ = INVALID_HANDLE_VALUE;
    }
    if (h_process_ != INVALID_HANDLE_VALUE) {
      CloseHandle(h_process_);
      h_process_ = INVALID_HANDLE_VALUE;
    }
    if (hpc_) {
      ClosePseudoConsole(hpc_);
      hpc_ = nullptr;
      logWin("closeAll pseudoconsole closed");
    }
    if (attr_list_) {
      DeleteProcThreadAttributeList(attr_list_);
      HeapFree(GetProcessHeap(), 0, attr_list_);
      attr_list_ = nullptr;
    }
    HANDLE handles[] = {in_read_, in_write_, out_read_, out_write_};
    for (HANDLE h : handles) {
      if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    in_read_ = in_write_ = out_read_ = out_write_ = INVALID_HANDLE_VALUE;
    buffer_.clear();
    logWin("closeAll end");
  }

  HANDLE in_read_ = INVALID_HANDLE_VALUE;
  HANDLE in_write_ = INVALID_HANDLE_VALUE;
  HANDLE out_read_ = INVALID_HANDLE_VALUE;
  HANDLE out_write_ = INVALID_HANDLE_VALUE;
  HANDLE h_process_ = INVALID_HANDLE_VALUE;
  HANDLE h_thread_ = INVALID_HANDLE_VALUE;
  HPCON hpc_ = nullptr;
  LPPROC_THREAD_ATTRIBUTE_LIST attr_list_ = nullptr;
  std::thread reader_;
  std::mutex mutex_;
  std::atomic<bool> stop_{false};
  std::vector<uint8_t> buffer_;
  mutable bool alive_ = false;
  uint16_t cols_ = 80;
  uint16_t rows_ = 24;
};

}  // namespace

IPtyProcess* createPtyProcess() { return new PtyWindows(); }

const char* defaultShell() {
  // Default to Windows PowerShell. POWERSHELL_EXE can override the path,
  // e.g. to point at PowerShell 7 (pwsh.exe).
  const char* override = std::getenv("POWERSHELL_EXE");
  if (override && *override) return override;
  const char* root = std::getenv("SystemRoot");
  if (root && *root) {
    static std::string path =
        std::string(root) +
        "\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
    return path.c_str();
  }
  return "powershell.exe";
}

}  // namespace term