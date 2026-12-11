#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef WINVER
#define WINVER 0x0601
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <algorithm>

// ---------- UTF-8 <-> UTF-16 ----------
inline std::string w8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
inline std::wstring u8w(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
inline std::string ansiToUtf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w8(w);
}

// ---------- paths ----------
inline std::wstring exeDir() {
    wchar_t buf[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    std::wstring p(buf);
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"." : p.substr(0, pos);
}
inline std::wstring joinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    wchar_t last = a.back();
    if (last == L'\\' || last == L'/') return a + b;
    return a + L"\\" + b;
}
inline bool fileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
inline bool dirExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
inline std::wstring fileNameOf(const std::wstring& p) {
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? p : p.substr(pos + 1);
}

// ---------- strings ----------
inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}
inline std::wstring trimW(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && s[a] <= L' ') a++;
    while (b > a && s[b - 1] <= L' ') b--;
    return s.substr(a, b - a);
}
inline std::string lowerAscii(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}
inline bool startsWith(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}
inline bool icontains(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return true;
    auto h = lowerAscii(hay), n = lowerAscii(needle);
    return h.find(n) != std::string::npos;
}
inline bool iequals(const std::string& a, const std::string& b) {
    return lowerAscii(a) == lowerAscii(b);
}
inline std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}
inline std::vector<std::string> splitStr(const std::string& s, char sep, bool keepEmpty = true) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) { if (keepEmpty || !cur.empty()) out.push_back(cur); cur.clear(); }
        else cur += c;
    }
    if (keepEmpty || !cur.empty()) out.push_back(cur);
    return out;
}
inline std::vector<std::string> splitLines(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i <= s.size()) {
        size_t j = s.find('\n', i);
        std::string line = (j == std::string::npos) ? s.substr(i) : s.substr(i, j - i);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(line);
        if (j == std::string::npos) break;
        i = j + 1;
    }
    return out;
}

// ---------- files ----------
inline bool readFileBytes(const std::wstring& path, std::string& out) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return false; }
    out.resize((size_t)sz);
    size_t got = sz ? fread(&out[0], 1, (size_t)sz, f) : 0;
    fclose(f);
    out.resize(got);
    return true;
}
inline bool writeFileBytes(const std::wstring& path, const std::string& data) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return false;
    size_t wr = data.empty() ? 0 : fwrite(data.data(), 1, data.size(), f);
    fclose(f);
    return wr == data.size();
}
inline bool writeFileBytesBom(const std::wstring& path, const std::string& utf8, bool bom = true, bool crlf = true) {
    std::string data;
    if (bom) data = "\xEF\xBB\xBF";
    if (crlf) {
        std::string t = replaceAll(utf8, "\r\n", "\n");
        data += replaceAll(t, "\n", "\r\n");
    } else data += utf8;
    return writeFileBytes(path, data);
}
// Reads UTF-16LE / UTF-16BE (with BOM) or UTF-8/ANSI text into UTF-8.
inline std::string readTextFile(const std::wstring& path) {
    std::string raw;
    if (!readFileBytes(path, raw)) return {};
    if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {
        std::wstring w(raw.size() / 2, L'\0');
        memcpy(&w[0], raw.data() + 2, w.size() * 2);
        return w8(w);
    }
    if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFE && (unsigned char)raw[1] == 0xFF) {
        std::wstring w(raw.size() / 2, L'\0');
        memcpy(&w[0], raw.data() + 2, w.size() * 2);
        for (auto& c : w) c = (wchar_t)((c << 8) | (c >> 8));
        return w8(w);
    }
    if (raw.size() >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF)
        return raw.substr(3);
    // Heuristic: UTF-16LE without BOM (AIDA64 writes BOM, but be safe)
    if (raw.size() >= 4 && raw[0] != 0 && raw[1] == 0) {
        std::wstring w(raw.size() / 2, L'\0');
        memcpy(&w[0], raw.data(), w.size() * 2);
        return w8(w);
    }
    std::string test = raw.substr(0, std::min<size_t>(raw.size(), 65536));
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, test.c_str(), (int)test.size(), nullptr, 0);
    if (n == 0) return ansiToUtf8(raw);
    return raw;
}

inline std::wstring tempFile(const wchar_t* prefix) {
    wchar_t dir[MAX_PATH * 2];
    GetTempPathW(MAX_PATH * 2, dir);
    wchar_t name[MAX_PATH];
    static volatile LONG seq = 0;
    long n = InterlockedIncrement(&seq);
    swprintf(name, MAX_PATH, L"%ls_%lu_%lu_%ld.tmp", prefix, GetCurrentProcessId(), GetTickCount(), n);
    return joinPath(dir, name);
}

// Set by the program: id of the window thread, used to pump messages while a command runs.
extern DWORD g_uiThreadId;
// > 0 while a long action runs, so a second action does not start on top of it.
extern volatile LONG g_busy;

// Runs a command line through CreateProcess, captures stdout (UTF-8), returns full output.
inline std::string runProcess(const std::wstring& cmdLine, bool showWindow, int* exitCode = nullptr, DWORD timeoutMs = 120000,
                              const wchar_t* workDir = nullptr) {
    std::wstring tmp = tempFile(L"pcbase_out");
    SECURITY_ATTRIBUTES sa{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    HANDLE hOut = CreateFileW(tmp.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    if (!showWindow) { si.dwFlags |= STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE; }
    si.hStdOutput = hOut;
    si.hStdError = hOut;
    // hidden run: stdin from NUL so a script with "pause" does not wait forever
    HANDLE hIn = showWindow ? GetStdHandle(STD_INPUT_HANDLE)
        : CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    si.hStdInput = hIn;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = cmdLine;
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE,
        showWindow ? CREATE_NEW_CONSOLE : CREATE_NO_WINDOW, nullptr,
        (workDir && *workDir) ? workDir : nullptr, &si, &pi);
    if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
    if (!showWindow && hIn != INVALID_HANDLE_VALUE && hIn != nullptr) CloseHandle(hIn);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        if (exitCode) *exitCode = -1;
        return {};
    }
    // Wait, but keep the window painting: messages are dispatched while the command runs.
    DWORD start = GetTickCount();
    DWORD wr = WAIT_TIMEOUT;
    bool quitPosted = false;
    for (;;) {
        DWORD used = GetTickCount() - start;
        if (used >= timeoutMs) { wr = WAIT_TIMEOUT; break; }
        DWORD left = timeoutMs - used;
        wr = MsgWaitForMultipleObjectsEx(1, &pi.hProcess, left < 100 ? left : 100, QS_ALLINPUT, 0);
        if (wr == WAIT_OBJECT_0) break;
        if (wr == WAIT_TIMEOUT) continue;
        if (GetCurrentThreadId() != g_uiThreadId) continue;
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { quitPosted = true; continue; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (quitPosted) PostQuitMessage(0);
    if (wr != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 2);
        WaitForSingleObject(pi.hProcess, 3000);
    }
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    if (exitCode) *exitCode = (int)code;
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    std::string raw;
    readFileBytes(tmp, raw);
    DeleteFileW(tmp.c_str());
    std::string test = raw.substr(0, std::min<size_t>(raw.size(), 65536));
    if (!test.empty() && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, test.c_str(), (int)test.size(), nullptr, 0) == 0)
        return ansiToUtf8(raw);
    return raw;
}

inline std::wstring quoteArg(const std::wstring& s) {
    std::wstring r = L"\"" + s + L"\"";
    return r;
}

inline std::wstring dirNameOf(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? std::wstring() : path.substr(0, p);
}

// ---------- app settings (pcbase.ini next to exe) ----------
struct Settings {
    std::wstring reportDir;
    std::wstring scriptPath;
    std::wstring adScript;
    int theme = 0;          // 0 light, 1 dark
    bool showConsole = false;
    bool autoCheck = true;  // hourly ping + uptime between 7:00 and 17:00
    RECT winRect{};
    bool hasRect = false;
    int cols[64]{};
    int colCount = 0;
    std::wstring tcPath;

    std::wstring iniPath() const { return joinPath(exeDir(), L"pcbase.ini"); }
    void load() {
        std::wstring p = iniPath();
        auto get = [&](const wchar_t* key, const wchar_t* def) -> std::wstring {
            wchar_t buf[1024];
            GetPrivateProfileStringW(L"main", key, def, buf, 1024, p.c_str());
            return buf;
        };
        reportDir = get(L"reportDir", L"");
        scriptPath = get(L"scriptPath", L"");
        adScript = get(L"adScript", L"");
        tcPath = get(L"tcPath", L"");
        theme = _wtoi(get(L"theme", L"0").c_str());
        showConsole = _wtoi(get(L"console", L"0").c_str()) != 0;
        autoCheck = _wtoi(get(L"auto", L"1").c_str()) != 0;
        hasRect = _wtoi(get(L"maximized", L"0").c_str()) != 0;
        winRect.left = _wtoi(get(L"x", L"0").c_str());
        winRect.top = _wtoi(get(L"y", L"0").c_str());
        winRect.right = _wtoi(get(L"w", L"0").c_str());
        winRect.bottom = _wtoi(get(L"h", L"0").c_str());
        if (winRect.right <= 0 || winRect.bottom <= 0) hasRect = false;
        std::wstring colsStr = get(L"cols", L"");
        auto parts = splitStr(w8(colsStr), ',', false);
        colCount = 0;
        for (auto& s : parts) {
            if (colCount >= 64) break;
            cols[colCount++] = atoi(s.c_str());
        }
    }
    void save() const {
        std::wstring p = iniPath();
        auto put = [&](const wchar_t* key, const std::wstring& val) {
            WritePrivateProfileStringW(L"main", key, val.c_str(), p.c_str());
        };
        put(L"reportDir", reportDir);
        put(L"scriptPath", scriptPath);
        put(L"adScript", adScript);
        put(L"tcPath", tcPath);
        put(L"theme", std::to_wstring(theme));
        put(L"console", std::to_wstring(showConsole ? 1 : 0));
        put(L"auto", std::to_wstring(autoCheck ? 1 : 0));
        put(L"maximized", std::to_wstring(hasRect ? 1 : 0));
        if (hasRect) {
            put(L"x", std::to_wstring(winRect.left));
            put(L"y", std::to_wstring(winRect.top));
            put(L"w", std::to_wstring(winRect.right));
            put(L"h", std::to_wstring(winRect.bottom));
        }
        std::wstring colsStr;
        for (int i = 0; i < colCount; i++) {
            if (i) colsStr += L",";
            colsStr += std::to_wstring(cols[i]);
        }
        put(L"cols", colsStr);
    }
};
