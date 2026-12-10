// pcbase.cpp - база компьютеров из репортов AIDA64, графический интерфейс (Win32, C++17)
// Сборка: см. .github/workflows/build.yml
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include "sqlite3.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <sys/stat.h>
#include <cwchar>
#include <ctime>
#include <cstdio>
#include <algorithm>
#include <atomic>
#include <functional>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <memory>
#include <mutex>
#include <regex>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <vector>
#include <cmath> // Добавлена для использования hypot

using namespace std;
namespace fs = std::filesystem;
typedef wstring S;

enum { F_DEPT, F_FIO, F_POS, F_LOC, F_PHONE, F_INV, F_SERIAL, F_NOTE,              // вводятся вручную
       F_NAME, F_IP, F_UPTIME, F_CPU, F_SOCKET, F_MB, F_RAMTYPE, F_RAMSIZE, F_RAMFREQ, F_RAMSLOTS,
       F_DISKIF, F_DISKMODEL, F_DISKTYPE, F_DISKSIZE, F_DISKCNT, F_GPU, F_VRAM,
       F_MONMODEL, F_MONDIAG, F_MONSN, F_OS, F_OSBIT, F_OSBUILD,                           // из репорта / ping
       F_PING, F_DATE, F_FILE, NF };

static const wchar_t* LBL[NF] = {
    L"Подразделение, код", L"Ф.И.О.", L"Должность", L"Местоположение",
    L"Телефон", L"Инв. №", L"Серийный №", L"Примечание",
    L"Имя ПК", L"IP-адрес", L"Время работы ПК", L"Процессор", L"Сокет",
    L"Материнская плата", L"ОЗУ: тип", L"ОЗУ: объём", L"ОЗУ: частота", L"ОЗУ: занято слотов",
    L"Диски: подключение", L"Диски: модель", L"Тип диска", L"Диски: объём", L"Диски: кол-во",
    L"Видеокарта: модель", L"Видеокарта: память",
    L"Монитор: модель", L"Монитор: диагональ", L"Монитор: сер. №", L"ОС", L"Разрядность ОС", L"Версия и сборка ОС",
    L"Последний ping", L"Дата репорта", L"Файл репорта"
};

static const int COLW[NF] = {
    170, 150, 120, 140,
    110, 90, 100, 220,
    110, 125, 145, 200, 95,
    220, 70, 80, 90, 90,
    150, 280, 95, 150, 85,
    200, 100,
    150, 90, 120, 220, 105, 190,
    150, 120, 220
};

static const char* COLN[NF] = {
    "dept", "fio", "pos", "loc",
    "phone", "inv", "serial", "note",
    "name", "ip", "uptime", "cpu", "socket",
    "mb", "ramtype", "ramsize", "ramfreq", "ramslots",
    "diskif", "diskmodel", "disktype", "disksize", "diskcnt",
    "gpu", "vram",
    "monmodel", "mondiag", "monsn", "os", "osbit", "osbuild",
    "ping", "date", "file"
};

typedef vector<S> Pc;

struct Config {
    S reports = L"report", script = L"report.cmd", adScript = L"ad_lookup.ps1";
    int winX = 0, winY = 0, winW = 0, winH = 0;
    bool winMax = false;
} cfg;

static const wchar_t* INI = L"pcbase.ini";
static const wchar_t* DBFILE = L"pcbase.sqlite3";
static const wchar_t* SOCKDBFILE = L"sockets.sqlite3";
static const wchar_t* SOCKSEED = L"sockets_seed.csv";
static const wchar_t* MONDBFILE = L"monitors.sqlite3";      // справочник моделей мониторов
static const wchar_t* MONSEED = L"monitors_seed.csv";        // свои модели: код;название;диагональ;год
static const wchar_t* USERDBFILE = L"users.sqlite3";         // данные о пользователях (отдельная база)
static const wchar_t* SOCKURLS = L"sockets_urls.txt";
static const wchar_t* SOCKLOGFILE = L"sockets_update.log";
static const wchar_t* DRVDBFILE = L"hddssd.sqlite3";        // база моделей HDD/SSD
static const wchar_t* DRVLOGFILE = L"hddssd_update.log";
static const wchar_t* OLD_TSV = L"pcbase.tsv";
sqlite3* gdb = nullptr;
sqlite3* gsdb = nullptr;
sqlite3* gmdb = nullptr;
vector<Pc> db;

struct CpuSocketEntry {
    const wchar_t* model;
    const wchar_t* socket;
    int year;
};
vector<pair<S, S>> gSocketList;   // ключ процессора -> сокет, длинные ключи первыми

enum { ID_TIMER_PERIODIC_PING = 901 };
const UINT WM_PING_PROGRESS = WM_APP + 1, WM_PING_DONE = WM_APP + 2,
           WM_REPORT_PROGRESS = WM_APP + 3, WM_REPORT_DONE = WM_APP + 4, WM_STATUS = WM_APP + 6,
           WM_UPTIME_PROGRESS = WM_APP + 7, WM_UPTIME_DONE = WM_APP + 8, WM_SOCKETS_DONE = WM_APP + 9, WM_DRVDB_DONE = WM_APP + 10,
           WM_AD_DONE = WM_APP + 11;

// ---------- утилиты ----------
S lower(S s) { if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size()); return s; }
S upper(S s) { if (!s.empty()) CharUpperBuffW(&s[0], (DWORD)s.size()); return s; }
S trim(const S& s) {
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == S::npos) return L"";
    return s.substr(a, s.find_last_not_of(L" \t\r\n") - a + 1);
}
S clean(S s) { for (auto& c : s) if (c == L'\t' || c == L'\r' || c == L'\n') c = L' '; return trim(s); }
S cleanNote(S s) {
    S r;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == L'\r') continue;
        if (s[i] == L'\n') r += L" / ";
        else if (s[i] == L'\t') r += L' ';
        else r += s[i];
    }
    return trim(r);
}
S escapePsSingleQuote(const S& s) {
    S r;
    for (wchar_t c : s) {
        if (wcschr(L"'‘’‚‛", c) && c) r += c;
        r += c;
    }
    return r;
}
S encodePowerShellBase64(const S& ps) {
    static const wchar_t* tbl = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto* bytes = reinterpret_cast<const unsigned char*>(ps.data());
    size_t len = ps.size() * sizeof(wchar_t);
    S out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        unsigned int v = (unsigned int)bytes[i] << 16;
        if (i + 1 < len) v |= (unsigned int)bytes[i + 1] << 8;
        if (i + 2 < len) v |= (unsigned int)bytes[i + 2];
        out += tbl[(v >> 18) & 0x3F];
        out += tbl[(v >> 12) & 0x3F];
        out += (i + 1 < len) ? tbl[(v >> 6) & 0x3F] : L'=';
        out += (i + 2 < len) ? tbl[v & 0x3F] : L'=';
    }
    return out;
}
string readFile(const fs::path& p) {
    ifstream f(p, ios::binary);
    if (!f) return "";
    return string((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
}
string toUtf8(const S& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), 0, 0, 0, 0);
    if (n <= 0) return "";
    string b(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &b[0], n, 0, 0);
    return b;
}
S decode(string b) {
    if (b.size() >= 2 && (unsigned char)b[0] == 0xFF && (unsigned char)b[1] == 0xFE)
        return S((const wchar_t*)(b.data() + 2), (b.size() - 2) / 2);
    if (b.size() >= 3 && (unsigned char)b[0] == 0xEF && (unsigned char)b[1] == 0xBB && (unsigned char)b[2] == 0xBF)
        b.erase(0, 3);
    if (b.empty()) return L"";
    UINT cp = CP_UTF8;
    int n = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, b.data(), (int)b.size(), 0, 0);
    if (n == 0) { cp = 1251; n = MultiByteToWideChar(cp, 0, b.data(), (int)b.size(), 0, 0); }
    if (n <= 0) return L"";
    S w(n, 0);
    MultiByteToWideChar(cp, 0, b.data(), (int)b.size(), &w[0], n);
    return w;
}
S nowStr() {
    time_t t = time(0);
    tm* tmv = localtime(&t);
    wchar_t b[32];
    wcsftime(b, 32, L"%Y-%m-%d %H:%M", tmv);
    return b;
}
S nowFullStr() {
    time_t t = time(0);
    tm* tmv = localtime(&t);
    wchar_t b[32];
    wcsftime(b, 32, L"%Y-%m-%d %H:%M:%S", tmv);
    return b;
}
void appendLog(const wchar_t* file, const S& line) {
    error_code ec;
    fs::path p = fs::absolute(file, ec);
    ofstream f(p, ios::binary | ios::app);
    if (!f) return;
    f << toUtf8(L"[" + nowFullStr() + L"] " + line + L"\r\n");
}
S normKey(const S& s) {
    S r;
    for (wchar_t c : lower(s))
        if (!wcschr(L" \t.,;:-_/\\()[]\"'#\u2116", c)) r += c;
    return r;
}
S normCpuKey(const S& raw) {
    S s = lower(raw);
    size_t at = s.find(L'@');
    if (at != S::npos) s = s.substr(0, at);
    size_t cm = s.find(L',');
    if (cm != S::npos) s = s.substr(0, cm);
    for (const wchar_t* pref : {L"dualcore ", L"quadcore ", L"hexacore ", L"octacore ", L"decacore ", L"dodecacore "}) {
        S p(pref);
        if (s.rfind(p, 0) == 0) s = s.substr(p.size());
    }
    size_t i = 0;
    while (i < s.size() && iswdigit(s[i])) i++;
    if (i > 0 && i < s.size() && towlower(s[i]) == L'c') {
        size_t j = i + 1;
        if (j < s.size() && s[j] == L'+') {
            j++;
            while (j < s.size() && iswdigit(s[j])) j++;
            if (j < s.size() && towlower(s[j]) == L'c') {
                j++;
                while (j < s.size() && iswspace(s[j])) j++;
                s = s.substr(j);
            }
        }
    }
    S r;
    for (size_t k = 0; k < s.size(); k++) {
        if (s.compare(k, 3, L"(r)") == 0) { k += 2; continue; }
        if (s.compare(k, 4, L"(tm)") == 0) { k += 3; continue; }
        wchar_t c = s[k];
        if (iswalnum(c)) r += c;
    }
    return r;
}

// ---------- поиск и запуск Total Commander ----------
S findTotalCommanderExe() {
    error_code ec;
    wchar_t envBuf[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"COMMANDER_EXE", envBuf, MAX_PATH) > 0 && fs::exists(envBuf, ec))
        return envBuf;

    const wchar_t* regKeys[] = {
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\TOTALCMD64.EXE",
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\TOTALCMD.EXE",
        L"SOFTWARE\\Ghisler\\Total Commander",
        L"SOFTWARE\\WOW6432Node\\Ghisler\\Total Commander"
    };
    const HKEY roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
    for (HKEY root : roots) {
        for (const wchar_t* sub : regKeys) {
            HKEY hk = nullptr;
            if (RegOpenKeyExW(root, sub, 0, KEY_READ, &hk) == ERROR_SUCCESS) {
                wchar_t val[MAX_PATH]{};
                DWORD sz = sizeof(val), tp = 0;
                if (RegQueryValueExW(hk, nullptr, nullptr, &tp, (LPBYTE)val, &sz) == ERROR_SUCCESS && (tp == REG_SZ || tp == REG_EXPAND_SZ)) {
                    S p = trim(val);
                    if (p.size() >= 2 && p.front() == L'"' && p.back() == L'"') p = p.substr(1, p.size() - 2);
                    if (!p.empty() && fs::exists(p, ec)) { RegCloseKey(hk); return p; }
                }
                sz = sizeof(val);
                if (RegQueryValueExW(hk, L"InstallDir", nullptr, &tp, (LPBYTE)val, &sz) == ERROR_SUCCESS && (tp == REG_SZ || tp == REG_EXPAND_SZ)) {
                    fs::path dir(trim(val));
                    for (const wchar_t* exe : { L"TOTALCMD64.EXE", L"TOTALCMD.EXE" }) {
                        fs::path cand = dir / exe;
                        if (fs::exists(cand, ec)) { RegCloseKey(hk); return cand.wstring(); }
                    }
                }
                RegCloseKey(hk);
            }
        }
    }

    const wchar_t* commonPaths[] = {
        L"C:\\totalcmd\\TOTALCMD64.EXE",
        L"C:\\totalcmd\\TOTALCMD.EXE",
        L"C:\\Program Files\\totalcmd\\TOTALCMD64.EXE",
        L"C:\\Program Files\\totalcmd\\TOTALCMD.EXE",
        L"C:\\Program Files (x86)\\totalcmd\\TOTALCMD.EXE",
        L"D:\\totalcmd\\TOTALCMD64.EXE",
        L"D:\\totalcmd\\TOTALCMD.EXE"
    };
    for (const wchar_t* p : commonPaths) {
        if (fs::exists(p, ec)) return p;
    }

    for (const wchar_t* exe : { L"TOTALCMD64.EXE", L"TOTALCMD.EXE" }) {
        wchar_t found[MAX_PATH]{};
        if (SearchPathW(nullptr, exe, nullptr, MAX_PATH, found, nullptr) > 0)
            return found;
    }
    return L"";
}

void openReportInTotalCommander(HWND hw, const S& reportFileName) {
    error_code ec;
    fs::path baseDir = fs::absolute(fs::path(cfg.reports), ec);
    fs::path target = reportFileName.empty() ? baseDir : fs::absolute(fs::path(cfg.reports) / reportFileName, ec);
    if (!fs::exists(target, ec)) {
        if (fs::exists(baseDir, ec)) {
            target = baseDir;
        } else {
            MessageBoxW(hw, (L"Файл или папка репорта не найдены:\n" + target.wstring()).c_str(), L"pcbase", MB_ICONWARNING);
            return;
        }
    }

    S tcExe = findTotalCommanderExe();
    if (!tcExe.empty()) {
        S params = L"/O /T /R=\"" + target.wstring() + L"\"";
        HINSTANCE hRes = ShellExecuteW(hw, L"open", tcExe.c_str(), params.c_str(), nullptr, SW_SHOWNORMAL);
        if ((INT_PTR)hRes > 32) return;
    }

    if (fs::is_regular_file(target, ec)) {
        S params = L"/select,\"" + target.wstring() + L"\"";
        ShellExecuteW(hw, L"open", L"explorer.exe", params.c_str(), nullptr, SW_SHOWNORMAL);
    } else {
        ShellExecuteW(hw, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

// ---------- настройки ----------
void loadCfg() {
    wistringstream ss(decode(readFile(INI))); S l;
    while (getline(ss, l)) {
        l = trim(l);
        size_t e = l.find(L'=');
        if (e == S::npos) continue;
        S k = lower(trim(l.substr(0, e))), v = trim(l.substr(e + 1));
        if (k == L"reports") cfg.reports = v;
        else if (k == L"script") cfg.script = v;
        else if (k == L"adscript") cfg.adScript = v;
        else if (k == L"winx") cfg.winX = _wtoi(v.c_str());
        else if (k == L"winy") cfg.winY = _wtoi(v.c_str());
        else if (k == L"winw") cfg.winW = _wtoi(v.c_str());
        else if (k == L"winh") cfg.winH = _wtoi(v.c_str());
        else if (k == L"winmax") cfg.winMax = (v == L"1");
    }
}
void saveCfg() {
    S t = L"reports=" + cfg.reports + L"\nscript=" + cfg.script + L"\nadscript=" + cfg.adScript + L"\n";
    t += L"winx=" + to_wstring(cfg.winX) + L"\nwiny=" + to_wstring(cfg.winY) + L"\n";
    t += L"winw=" + to_wstring(cfg.winW) + L"\nwinh=" + to_wstring(cfg.winH) + L"\n";
    t += L"winmax=" + S(cfg.winMax ? L"1" : L"0") + L"\n";
    ofstream f(INI, ios::binary);
    f << toUtf8(t);
}

// ---------- офлайн-база сокетов и процессоров (2000 - 2026) ----------
static const CpuSocketEntry kBuiltinCpuSockets[] = {
    {L"Pentium III 1000", L"Socket 370", 2000}, {L"Pentium III 1133", L"Socket 370", 2001},
    {L"Celeron 800", L"Socket 370", 2001}, {L"Celeron 1200", L"Socket 370", 2001},
    {L"Pentium 4 1400", L"Socket 423", 2000}, {L"Pentium 4 1500", L"Socket 423", 2000},
    {L"Pentium 4 1800", L"Socket 478", 2001}, {L"Pentium 4 2400", L"Socket 478", 2002},
    {L"Pentium 4 2800", L"Socket 478", 2003}, {L"Pentium 4 3000", L"Socket 478", 2003},
    {L"Pentium 4 3200", L"Socket 478", 2003}, {L"Pentium 4 3400", L"Socket 478", 2004},
    {L"Celeron 2000", L"Socket 478", 2002}, {L"Celeron D 325", L"Socket 478", 2004},
    {L"Celeron D 330", L"Socket 478", 2004}, {L"Celeron D 335", L"Socket 478", 2004},
    {L"Athlon XP 1800+", L"Socket A", 2001}, {L"Athlon XP 2200+", L"Socket A", 2002},
    {L"Athlon XP 2600+", L"Socket A", 2002}, {L"Athlon XP 2800+", L"Socket A", 2002},
    {L"Athlon XP 3000+", L"Socket A", 2003}, {L"Athlon XP 3200+", L"Socket A", 2003},
    {L"Sempron 2400+", L"Socket A", 2004}, {L"Sempron 2800+", L"Socket A", 2004},
    {L"Athlon 64 3000+", L"Socket 754", 2004}, {L"Athlon 64 3200+", L"Socket 754", 2003},
    {L"Sempron 3100+", L"Socket 754", 2004}, {L"Sempron 3400+", L"Socket 754", 2006},
    {L"Athlon 64 3500+", L"Socket 939", 2004}, {L"Athlon 64 3800+", L"Socket 939", 2004},
    {L"Athlon 64 X2 3800+", L"Socket 939", 2005}, {L"Athlon 64 X2 4200+", L"Socket 939", 2005},
    {L"Athlon 64 X2 4400+", L"Socket 939", 2005}, {L"Athlon 64 X2 4600+", L"Socket 939", 2005},
    {L"Athlon 64 X2 4800+", L"Socket 939", 2005},
    {L"Pentium 4 530", L"LGA775", 2004}, {L"Pentium 4 540", L"LGA775", 2004},
    {L"Pentium 4 630", L"LGA775", 2005}, {L"Pentium D 820", L"LGA775", 2005},
    {L"Pentium D 925", L"LGA775", 2006}, {L"Pentium D 945", L"LGA775", 2006},
    {L"Celeron D 336", L"LGA775", 2005}, {L"Celeron D 347", L"LGA775", 2006},
    {L"Celeron E3300", L"LGA775", 2009}, {L"Celeron E3400", L"LGA775", 2010},
    {L"Pentium E2140", L"LGA775", 2007}, {L"Pentium E2160", L"LGA775", 2007},
    {L"Pentium E2180", L"LGA775", 2007}, {L"Pentium E2200", L"LGA775", 2007},
    {L"Pentium E2220", L"LGA775", 2008}, {L"Pentium E5200", L"LGA775", 2008},
    {L"Pentium E5300", L"LGA775", 2008}, {L"Pentium E5400", L"LGA775", 2009},
    {L"Pentium E5500", L"LGA775", 2010}, {L"Pentium E5700", L"LGA775", 2010},
    {L"Pentium E5800", L"LGA775", 2010}, {L"Pentium E6300", L"LGA775", 2009},
    {L"Pentium E6500", L"LGA775", 2009}, {L"Pentium E6600", L"LGA775", 2010},
    {L"Pentium E6700", L"LGA775", 2010}, {L"Pentium E6800", L"LGA775", 2011},
    {L"Core 2 Duo E4300", L"LGA775", 2007}, {L"Core 2 Duo E4500", L"LGA775", 2007},
    {L"Core 2 Duo E4600", L"LGA775", 2007}, {L"Core 2 Duo E4700", L"LGA775", 2008},
    {L"Core 2 Duo E6300", L"LGA775", 2006}, {L"Core 2 Duo E6400", L"LGA775", 2006},
    {L"Core 2 Duo E6550", L"LGA775", 2007}, {L"Core 2 Duo E6600", L"LGA775", 2006},
    {L"Core 2 Duo E6750", L"LGA775", 2007}, {L"Core 2 Duo E6850", L"LGA775", 2007},
    {L"Core 2 Duo E7200", L"LGA775", 2008}, {L"Core 2 Duo E7300", L"LGA775", 2008},
    {L"Core 2 Duo E7400", L"LGA775", 2008}, {L"Core 2 Duo E7500", L"LGA775", 2009},
    {L"Core 2 Duo E7600", L"LGA775", 2009}, {L"Core 2 Duo E8200", L"LGA775", 2008},
    {L"Core 2 Duo E8300", L"LGA775", 2008}, {L"Core 2 Duo E8400", L"LGA775", 2008},
    {L"Core 2 Duo E8500", L"LGA775", 2008}, {L"Core 2 Duo E8600", L"LGA775", 2008},
    {L"Core 2 Quad Q6600", L"LGA775", 2007}, {L"Core 2 Quad Q6700", L"LGA775", 2007},
    {L"Core 2 Quad Q8200", L"LGA775", 2008}, {L"Core 2 Quad Q8300", L"LGA775", 2009},
    {L"Core 2 Quad Q8400", L"LGA775", 2009}, {L"Core 2 Quad Q9300", L"LGA775", 2008},
    {L"Core 2 Quad Q9400", L"LGA775", 2008}, {L"Core 2 Quad Q9550", L"LGA775", 2008},
    {L"Core 2 Quad Q9650", L"LGA775", 2008},
    {L"Athlon 64 X2 5000+", L"AM2", 2006}, {L"Athlon 64 X2 5200+", L"AM2", 2007},
    {L"Athlon 64 X2 5600+", L"AM2", 2007}, {L"Athlon 64 X2 6000+", L"AM2", 2007},
    {L"Athlon X2 7550", L"AM2+", 2008}, {L"Athlon X2 7750", L"AM2+", 2008},
    {L"Phenom X4 9550", L"AM2+", 2008}, {L"Phenom X4 9850", L"AM2+", 2008},
    {L"Phenom II X2 550", L"AM3", 2009}, {L"Phenom II X4 955", L"AM3", 2009},
    {L"Phenom II X4 965", L"AM3", 2009}, {L"Phenom II X6 1055T", L"AM3", 2010},
    {L"Phenom II X6 1090T", L"AM3", 2010}, {L"Athlon II X2 250", L"AM3", 2009},
    {L"Athlon II X3 440", L"AM3", 2010}, {L"Athlon II X4 640", L"AM3", 2010},
    {L"Core i3-530", L"LGA1156", 2010}, {L"Core i3-540", L"LGA1156", 2010},
    {L"Core i5-650", L"LGA1156", 2010}, {L"Core i5-750", L"LGA1156", 2009},
    {L"Core i5-760", L"LGA1156", 2010}, {L"Core i7-860", L"LGA1156", 2009},
    {L"Core i7-870", L"LGA1156", 2009}, {L"Core i7-920", L"LGA1366", 2008},
    {L"Core i7-950", L"LGA1366", 2009}, {L"Core i7-960", L"LGA1366", 2009},
    {L"Celeron G440", L"LGA1155", 2011}, {L"Celeron G530", L"LGA1155", 2011},
    {L"Celeron G540", L"LGA1155", 2011}, {L"Celeron G550", L"LGA1155", 2012},
    {L"Celeron G1610", L"LGA1155", 2013}, {L"Celeron G1620", L"LGA1155", 2013},
    {L"Pentium G620", L"LGA1155", 2011}, {L"Pentium G630", L"LGA1155", 2011},
    {L"Pentium G640", L"LGA1155", 2012}, {L"Pentium G645", L"LGA1155", 2012},
    {L"Pentium G840", L"LGA1155", 2011}, {L"Pentium G850", L"LGA1155", 2011},
    {L"Pentium G860", L"LGA1155", 2011}, {L"Pentium G870", L"LGA1155", 2012},
    {L"Pentium G2010", L"LGA1155", 2013}, {L"Pentium G2020", L"LGA1155", 2013},
    {L"Pentium G2030", L"LGA1155", 2013}, {L"Pentium G2120", L"LGA1155", 2012},
    {L"Pentium G2130", L"LGA1155", 2013}, {L"Pentium G2140", L"LGA1155", 2013},
    {L"Core i3-2100", L"LGA1155", 2011}, {L"Core i3-2120", L"LGA1155", 2011},
    {L"Core i3-2130", L"LGA1155", 2011}, {L"Core i3-3210", L"LGA1155", 2012},
    {L"Core i3-3220", L"LGA1155", 2012}, {L"Core i3-3240", L"LGA1155", 2012},
    {L"Core i3-3250", L"LGA1155", 2013},
    {L"Core i5-2300", L"LGA1155", 2011}, {L"Core i5-2320", L"LGA1155", 2011},
    {L"Core i5-2400", L"LGA1155", 2011}, {L"Core i5-2500", L"LGA1155", 2011},
    {L"Core i5-2500K", L"LGA1155", 2011}, {L"Core i5-3330", L"LGA1155", 2012},
    {L"Core i5-3340", L"LGA1155", 2013}, {L"Core i5-3450", L"LGA1155", 2012},
    {L"Core i5-3470", L"LGA1155", 2012}, {L"Core i5-3550", L"LGA1155", 2012},
    {L"Core i5-3570", L"LGA1155", 2012}, {L"Core i5-3570K", L"LGA1155", 2012},
    {L"Core i7-2600", L"LGA1155", 2011}, {L"Core i7-2600K", L"LGA1155", 2011},
    {L"Core i7-2700K", L"LGA1155", 2011}, {L"Core i7-3770", L"LGA1155", 2012},
    {L"Core i7-3770K", L"LGA1155", 2012},
    {L"FX-4100", L"AM3+", 2011}, {L"FX-4300", L"AM3+", 2012}, {L"FX-6100", L"AM3+", 2011},
    {L"FX-6300", L"AM3+", 2012}, {L"FX-8150", L"AM3+", 2011}, {L"FX-8320", L"AM3+", 2012},
    {L"FX-8350", L"AM3+", 2012}, {L"FX-8370", L"AM3+", 2014}, {L"FX-9590", L"AM3+", 2013},
    {L"A4-3400", L"FM1", 2011}, {L"A6-3650", L"FM1", 2011}, {L"A8-3870K", L"FM1", 2011},
    {L"A6-5400K", L"FM2", 2012}, {L"A8-5600K", L"FM2", 2012}, {L"A10-5800K", L"FM2", 2012},
    {L"A8-6600K", L"FM2", 2013}, {L"A10-6800K", L"FM2", 2013}, {L"A8-7600", L"FM2+", 2014},
    {L"A10-7850K", L"FM2+", 2014}, {L"A10-7870K", L"FM2+", 2015},
    {L"Celeron G1820", L"LGA1150", 2014}, {L"Celeron G1840", L"LGA1150", 2014},
    {L"Celeron G1850", L"LGA1150", 2014},
    {L"Pentium G3220", L"LGA1150", 2013}, {L"Pentium G3240", L"LGA1150", 2014},
    {L"Pentium G3250", L"LGA1150", 2014}, {L"Pentium G3258", L"LGA1150", 2014},
    {L"Pentium G3260", L"LGA1150", 2015}, {L"Pentium G3420", L"LGA1150", 2013},
    {L"Pentium G3430", L"LGA1150", 2014}, {L"Pentium G3450", L"LGA1150", 2014},
    {L"Core i3-4130", L"LGA1150", 2013}, {L"Core i3-4150", L"LGA1150", 2014},
    {L"Core i3-4160", L"LGA1150", 2014}, {L"Core i3-4170", L"LGA1150", 2015},
    {L"Core i3-4330", L"LGA1150", 2013}, {L"Core i3-4360", L"LGA1150", 2014},
    {L"Core i3-4370", L"LGA1150", 2014},
    {L"Core i5-4430", L"LGA1150", 2013}, {L"Core i5-4440", L"LGA1150", 2013},
    {L"Core i5-4460", L"LGA1150", 2014}, {L"Core i5-4570", L"LGA1150", 2013},
    {L"Core i5-4590", L"LGA1150", 2014}, {L"Core i5-4670", L"LGA1150", 2013},
    {L"Core i5-4670K", L"LGA1150", 2013}, {L"Core i5-4690", L"LGA1150", 2014},
    {L"Core i5-4690K", L"LGA1150", 2014},
    {L"Core i7-4770", L"LGA1150", 2013}, {L"Core i7-4770K", L"LGA1150", 2013},
    {L"Core i7-4790", L"LGA1150", 2014}, {L"Core i7-4790K", L"LGA1150", 2014},
    {L"Celeron G3900", L"LGA1151", 2016}, {L"Celeron G3930", L"LGA1151", 2017},
    {L"Celeron G4900", L"LGA1151", 2018}, {L"Celeron G4930", L"LGA1151", 2019},
    {L"Pentium G4400", L"LGA1151", 2015}, {L"Pentium G4560", L"LGA1151", 2017},
    {L"Pentium G4600", L"LGA1151", 2017}, {L"Pentium G5400", L"LGA1151", 2018},
    {L"Pentium G5420", L"LGA1151", 2019}, {L"Pentium G5600", L"LGA1151", 2018},
    {L"Core i3-6100", L"LGA1151", 2015}, {L"Core i3-6300", L"LGA1151", 2015},
    {L"Core i3-7100", L"LGA1151", 2017}, {L"Core i3-7300", L"LGA1151", 2017},
    {L"Core i3-7350K", L"LGA1151", 2017}, {L"Core i3-8100", L"LGA1151", 2017},
    {L"Core i3-8300", L"LGA1151", 2018}, {L"Core i3-8350K", L"LGA1151", 2017},
    {L"Core i3-9100", L"LGA1151", 2019}, {L"Core i3-9100F", L"LGA1151", 2019},
    {L"Core i3-9300", L"LGA1151", 2019}, {L"Core i3-9350KF", L"LGA1151", 2019},
    {L"Core i5-6400", L"LGA1151", 2015}, {L"Core i5-6500", L"LGA1151", 2015},
    {L"Core i5-6600", L"LGA1151", 2015}, {L"Core i5-6600K", L"LGA1151", 2015},
    {L"Core i5-7400", L"LGA1151", 2017}, {L"Core i5-7500", L"LGA1151", 2017},
    {L"Core i5-7600", L"LGA1151", 2017}, {L"Core i5-7600K", L"LGA1151", 2017},
    {L"Core i5-8400", L"LGA1151", 2017}, {L"Core i5-8500", L"LGA1151", 2018},
    {L"Core i5-8600", L"LGA1151", 2018}, {L"Core i5-8600K", L"LGA1151", 2017},
    {L"Core i5-9400", L"LGA1151", 2019}, {L"Core i5-9400F", L"LGA1151", 2019},
    {L"Core i5-9500", L"LGA1151", 2019}, {L"Core i5-9600", L"LGA1151", 2019},
    {L"Core i5-9600K", L"LGA1151", 2018}, {L"Core i5-9600KF", L"LGA1151", 2019},
    {L"Core i7-6700", L"LGA1151", 2015}, {L"Core i7-6700K", L"LGA1151", 2015},
    {L"Core i7-7700", L"LGA1151", 2017}, {L"Core i7-7700K", L"LGA1151", 2017},
    {L"Core i7-8700", L"LGA1151", 2017}, {L"Core i7-8700K", L"LGA1151", 2017},
    {L"Core i7-9700", L"LGA1151", 2019}, {L"Core i7-9700F", L"LGA1151", 2019},
    {L"Core i7-9700K", L"LGA1151", 2018}, {L"Core i7-9700KF", L"LGA1151", 2019},
    {L"Core i9-9900K", L"LGA1151", 2018}, {L"Core i9-9900KF", L"LGA1151", 2019},
    {L"Athlon 200GE", L"AM4", 2018}, {L"Athlon 3000G", L"AM4", 2019},
    {L"Ryzen 3 1200", L"AM4", 2017}, {L"Ryzen 3 1300X", L"AM4", 2017},
    {L"Ryzen 3 2200G", L"AM4", 2018}, {L"Ryzen 3 3100", L"AM4", 2020},
    {L"Ryzen 3 3200G", L"AM4", 2019}, {L"Ryzen 3 4100", L"AM4", 2022},
    {L"Ryzen 5 1400", L"AM4", 2017}, {L"Ryzen 5 1500X", L"AM4", 2017},
    {L"Ryzen 5 1600", L"AM4", 2017}, {L"Ryzen 5 1600X", L"AM4", 2017},
    {L"Ryzen 5 2400G", L"AM4", 2018}, {L"Ryzen 5 2600", L"AM4", 2018},
    {L"Ryzen 5 2600X", L"AM4", 2018}, {L"Ryzen 5 3400G", L"AM4", 2019},
    {L"Ryzen 5 3500", L"AM4", 2019}, {L"Ryzen 5 3500X", L"AM4", 2019},
    {L"Ryzen 5 3600", L"AM4", 2019}, {L"Ryzen 5 3600X", L"AM4", 2019},
    {L"Ryzen 5 4500", L"AM4", 2022}, {L"Ryzen 5 4600G", L"AM4", 2022},
    {L"Ryzen 5 5500", L"AM4", 2022}, {L"Ryzen 5 5600", L"AM4", 2022},
    {L"Ryzen 5 5600G", L"AM4", 2021}, {L"Ryzen 5 5600X", L"AM4", 2020},
    {L"Ryzen 5 5600X3D", L"AM4", 2023}, {L"Ryzen 5 5700X3D", L"AM4", 2024},
    {L"Ryzen 7 1700", L"AM4", 2017}, {L"Ryzen 7 1700X", L"AM4", 2017},
    {L"Ryzen 7 1800X", L"AM4", 2017}, {L"Ryzen 7 2700", L"AM4", 2018},
    {L"Ryzen 7 2700X", L"AM4", 2018}, {L"Ryzen 7 3700X", L"AM4", 2019},
    {L"Ryzen 7 3800X", L"AM4", 2019}, {L"Ryzen 7 5700G", L"AM4", 2021},
    {L"Ryzen 7 5700X", L"AM4", 2022}, {L"Ryzen 7 5800X", L"AM4", 2020},
    {L"Ryzen 7 5800X3D", L"AM4", 2022},
    {L"Ryzen 9 3900X", L"AM4", 2019}, {L"Ryzen 9 3950X", L"AM4", 2019},
    {L"Ryzen 9 5900X", L"AM4", 2020}, {L"Ryzen 9 5950X", L"AM4", 2020},
    {L"Celeron G5900", L"LGA1200", 2020}, {L"Celeron G5905", L"LGA1200", 2020},
    {L"Celeron G5920", L"LGA1200", 2020}, {L"Celeron G5925", L"LGA1200", 2020},
    {L"Pentium Gold G6400", L"LGA1200", 2020}, {L"Pentium Gold G6405", L"LGA1200", 2021},
    {L"Pentium Gold G6600", L"LGA1200", 2020},
    {L"Core i3-10100", L"LGA1200", 2020}, {L"Core i3-10100F", L"LGA1200", 2020},
    {L"Core i3-10105", L"LGA1200", 2021}, {L"Core i3-10105F", L"LGA1200", 2021},
    {L"Core i3-10300", L"LGA1200", 2020}, {L"Core i3-10320", L"LGA1200", 2020},
    {L"Core i5-10400", L"LGA1200", 2020}, {L"Core i5-10400F", L"LGA1200", 2020},
    {L"Core i5-10500", L"LGA1200", 2020}, {L"Core i5-10600", L"LGA1200", 2020},
    {L"Core i5-10600K", L"LGA1200", 2020}, {L"Core i5-10600KF", L"LGA1200", 2020},
    {L"Core i7-10700", L"LGA1200", 2020}, {L"Core i7-10700F", L"LGA1200", 2020},
    {L"Core i7-10700K", L"LGA1200", 2020}, {L"Core i7-10700KF", L"LGA1200", 2020},
    {L"Core i9-10850K", L"LGA1200", 2020}, {L"Core i9-10900", L"LGA1200", 2020},
    {L"Core i9-10900K", L"LGA1200", 2020}, {L"Core i9-10900KF", L"LGA1200", 2020},
    {L"Core i5-11400", L"LGA1200", 2021}, {L"Core i5-11400F", L"LGA1200", 2021},
    {L"Core i5-11500", L"LGA1200", 2021}, {L"Core i5-11600", L"LGA1200", 2021},
    {L"Core i5-11600K", L"LGA1200", 2021}, {L"Core i5-11600KF", L"LGA1200", 2021},
    {L"Core i7-11700", L"LGA1200", 2021}, {L"Core i7-11700F", L"LGA1200", 2021},
    {L"Core i7-11700K", L"LGA1200", 2021}, {L"Core i7-11700KF", L"LGA1200", 2021},
    {L"Core i9-11900", L"LGA1200", 2021}, {L"Core i9-11900K", L"LGA1200", 2021},
    {L"Core i9-11900KF", L"LGA1200", 2021},
    {L"Celeron G6900", L"LGA1700", 2022}, {L"Pentium Gold G7400", L"LGA1700", 2022},
    {L"Processor 300", L"LGA1700", 2024},
    {L"Core i3-12100", L"LGA1700", 2022}, {L"Core i3-12100F", L"LGA1700", 2022},
    {L"Core i3-13100", L"LGA1700", 2023}, {L"Core i3-13100F", L"LGA1700", 2023},
    {L"Core i3-14100", L"LGA1700", 2024}, {L"Core i3-14100F", L"LGA1700", 2024},
    {L"Core i5-12400", L"LGA1700", 2022}, {L"Core i5-12400F", L"LGA1700", 2022},
    {L"Core i5-12500", L"LGA1700", 2022}, {L"Core i5-12600", L"LGA1700", 2022},
    {L"Core i5-12600K", L"LGA1700", 2021}, {L"Core i5-12600KF", L"LGA1700", 2021},
    {L"Core i5-13400", L"LGA1700", 2023}, {L"Core i5-13400F", L"LGA1700", 2023},
    {L"Core i5-13500", L"LGA1700", 2023}, {L"Core i5-13600K", L"LGA1700", 2022},
    {L"Core i5-13600KF", L"LGA1700", 2022}, {L"Core i5-14400", L"LGA1700", 2024},
    {L"Core i5-14400F", L"LGA1700", 2024}, {L"Core i5-14500", L"LGA1700", 2024},
    {L"Core i5-14600K", L"LGA1700", 2023}, {L"Core i5-14600KF", L"LGA1700", 2023},
    {L"Core i7-12700", L"LGA1700", 2022}, {L"Core i7-12700F", L"LGA1700", 2022},
    {L"Core i7-12700K", L"LGA1700", 2021}, {L"Core i7-12700KF", L"LGA1700", 2021},
    {L"Core i7-13700", L"LGA1700", 2023}, {L"Core i7-13700F", L"LGA1700", 2023},
    {L"Core i7-13700K", L"LGA1700", 2022}, {L"Core i7-13700KF", L"LGA1700", 2022},
    {L"Core i7-14700", L"LGA1700", 2024}, {L"Core i7-14700F", L"LGA1700", 2024},
    {L"Core i7-14700K", L"LGA1700", 2023}, {L"Core i7-14700KF", L"LGA1700", 2023},
    {L"Core i9-12900", L"LGA1700", 2022}, {L"Core i9-12900K", L"LGA1700", 2021},
    {L"Core i9-12900KF", L"LGA1700", 2021}, {L"Core i9-13900", L"LGA1700", 2023},
    {L"Core i9-13900K", L"LGA1700", 2022}, {L"Core i9-13900KF", L"LGA1700", 2022},
    {L"Core i9-14900", L"LGA1700", 2024}, {L"Core i9-14900K", L"LGA1700", 2023},
    {L"Core i9-14900KF", L"LGA1700", 2023},
    {L"Ryzen 5 7500F", L"AM5", 2023}, {L"Ryzen 5 7600", L"AM5", 2023},
    {L"Ryzen 5 7600X", L"AM5", 2022}, {L"Ryzen 5 8400F", L"AM5", 2024},
    {L"Ryzen 5 8500G", L"AM5", 2024}, {L"Ryzen 5 8600G", L"AM5", 2024},
    {L"Ryzen 5 9600X", L"AM5", 2024}, {L"Ryzen 7 7700", L"AM5", 2023},
    {L"Ryzen 7 7700X", L"AM5", 2022}, {L"Ryzen 7 7800X3D", L"AM5", 2023},
    {L"Ryzen 7 8700F", L"AM5", 2024}, {L"Ryzen 7 8700G", L"AM5", 2024},
    {L"Ryzen 7 9700X", L"AM5", 2024}, {L"Ryzen 7 9800X3D", L"AM5", 2024},
    {L"Ryzen 9 7900", L"AM5", 2023}, {L"Ryzen 9 7900X", L"AM5", 2022},
    {L"Ryzen 9 7900X3D", L"AM5", 2023}, {L"Ryzen 9 7950X", L"AM5", 2022},
    {L"Ryzen 9 7950X3D", L"AM5", 2023}, {L"Ryzen 9 9900X", L"AM5", 2024},
    {L"Ryzen 9 9950X", L"AM5", 2024},
    {L"Core Ultra 5 245K", L"LGA1851", 2024}, {L"Core Ultra 5 245KF", L"LGA1851", 2024},
    {L"Core Ultra 7 265K", L"LGA1851", 2024}, {L"Core Ultra 7 265KF", L"LGA1851", 2024},
    {L"Core Ultra 9 285K", L"LGA1851", 2024},
    {L"Core i3-1115G4", L"BGA", 2020}, {L"Core i5-1135G7", L"BGA", 2020},
    {L"Core i7-1165G7", L"BGA", 2020}, {L"Core i5-1235U", L"BGA", 2022},
    {L"Core i5-1240P", L"BGA", 2022}, {L"Core i7-1255U", L"BGA", 2022},
    {L"Core i7-12700H", L"BGA", 2022}, {L"Core i7-13620H", L"BGA", 2023},
    {L"Core i7-13700H", L"BGA", 2023}, {L"Ryzen 5 5500U", L"BGA", 2021},
    {L"Ryzen 5 5600H", L"BGA", 2021}, {L"Ryzen 7 5800H", L"BGA", 2021},
    {L"Ryzen 5 7520U", L"BGA", 2023}, {L"Ryzen 7 7730U", L"BGA", 2023},
};

bool sockDbExec(const char* sql) {
    char* err = nullptr;
    int rc = sqlite3_exec(gsdb, sql, 0, 0, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}

void reloadSocketCache() {
    gSocketList.clear();
    if (!gsdb) return;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(gsdb, "SELECT cpu_norm, socket FROM cpu_sockets ORDER BY length(cpu_norm) DESC", -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            const wchar_t* k = (const wchar_t*)sqlite3_column_text16(st, 0);
            const wchar_t* v = (const wchar_t*)sqlite3_column_text16(st, 1);
            if (k && v && *k && *v) gSocketList.emplace_back(k, v);
        }
        sqlite3_finalize(st);
    }
}

void importSocketSeedIfPresent() {
    error_code ec;
    if (!gsdb || !fs::exists(SOCKSEED, ec)) return;
    wistringstream ss(decode(readFile(SOCKSEED)));
    S line;
    sockDbExec("BEGIN IMMEDIATE");
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(gsdb, "INSERT OR REPLACE INTO cpu_sockets(cpu_norm, cpu_model, socket, year, source) VALUES(?1,?2,?3,?4,'seed')", -1, &st, nullptr) == SQLITE_OK) {
        while (getline(ss, line)) {
            line = trim(line);
            if (line.empty() || line[0] == L'#') continue;
            wchar_t delim = line.find(L';') != S::npos ? L';' : (line.find(L'\t') != S::npos ? L'\t' : L',');
            vector<S> cols;
            size_t a = 0;
            while (true) {
                size_t b = line.find(delim, a);
                cols.push_back(trim(line.substr(a, b == S::npos ? S::npos : b - a)));
                if (b == S::npos) break;
                a = b + 1;
            }
            if (cols.size() < 2) continue;
            S model = cols[0], sock = cols[1];
            int yr = cols.size() >= 3 ? _wtoi(cols[2].c_str()) : 2000;
            if (yr < 2000) yr = 2000;
            S kn = normCpuKey(model);
            if (kn.empty() || sock.empty()) continue;
            if (lower(model) == L"processor" || lower(model) == L"cpu") continue;
            sqlite3_bind_text16(st, 1, kn.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text16(st, 2, model.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text16(st, 3, sock.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st, 4, yr);
            sqlite3_step(st);
            sqlite3_reset(st);
        }
        sqlite3_finalize(st);
    }
    sockDbExec("COMMIT");
}

bool openSocketDb() {
    if (sqlite3_open16(SOCKDBFILE, &gsdb) != SQLITE_OK) return false;
    sqlite3_busy_timeout(gsdb, 3000);
    if (!sockDbExec("CREATE TABLE IF NOT EXISTS cpu_sockets ("
                    "cpu_norm TEXT PRIMARY KEY, "
                    "cpu_model TEXT NOT NULL DEFAULT '', "
                    "socket TEXT NOT NULL DEFAULT '', "
                    "year INTEGER NOT NULL DEFAULT 2000, "
                    "source TEXT NOT NULL DEFAULT 'builtin')")) return false;

    int cnt = 0;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(gsdb, "SELECT COUNT(*) FROM cpu_sockets", -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) cnt = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }

    if (cnt == 0) {
        sockDbExec("BEGIN IMMEDIATE");
        bool ok = true;
        sqlite3_stmt* ins = nullptr;
        if (sqlite3_prepare_v2(gsdb, "INSERT OR REPLACE INTO cpu_sockets(cpu_norm, cpu_model, socket, year, source) VALUES(?1,?2,?3,?4,'builtin')", -1, &ins, nullptr) == SQLITE_OK) {
            for (const auto& e : kBuiltinCpuSockets) {
                S kn = normCpuKey(e.model);
                if (kn.empty()) continue;
                sqlite3_bind_text16(ins, 1, kn.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text16(ins, 2, e.model, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text16(ins, 3, e.socket, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(ins, 4, e.year);
                if (sqlite3_step(ins) != SQLITE_DONE) { ok = false; break; }
                sqlite3_reset(ins);
            }
            sqlite3_finalize(ins);
        } else ok = false;
        sockDbExec(ok ? "COMMIT" : "ROLLBACK");
    }

    importSocketSeedIfPresent();
    reloadSocketCache();
    return true;
}

S lookupSocketInDb(const S& cpuRaw) {
    S key = normCpuKey(cpuRaw);
    if (key.empty()) return L"";
    for (const auto& kv : gSocketList) {
        if (!kv.first.empty() && key.find(kv.first) != S::npos) return kv.second;
    }
    return L"";
}

// ---------- скрытый запуск консольной утилиты и захват вывода ----------
bool validHost(const S& h) {
    if (h.empty()) return false;
    for (wchar_t c : h) if (!(iswalnum(c) || c == L'.' || c == L'-' || c == L'_')) return false;
    return true;
}

struct RunRes { int code = -1; bool timeout = false, started = false; };
RunRes runScript(const S& cmdline, const S& dir, DWORD timeoutMs, bool console, const function<void(const string&)>& onOut) {
    RunRes r;
    HANDLE rd = 0, wr = 0, nul = 0;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    DWORD flags = CREATE_SUSPENDED;
    BOOL inherit = FALSE;
    if (!console) {
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        CreatePipe(&rd, &wr, &sa, 0);
        SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
        nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, 0);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdInput = nul; si.hStdOutput = wr; si.hStdError = wr;
        flags |= CREATE_NO_WINDOW;
        inherit = TRUE;
    } else {
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_SHOWNORMAL;
        flags |= CREATE_NEW_CONSOLE;
    }
    PROCESS_INFORMATION pi{};
    vector<wchar_t> c(cmdline.begin(), cmdline.end());
    c.push_back(0);
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jl{};
    jl.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jl, sizeof jl);
    BOOL ok = CreateProcessW(nullptr, c.data(), nullptr, nullptr, inherit, flags, nullptr,
                             dir.empty() ? nullptr : dir.c_str(), &si, &pi);
    if (wr) CloseHandle(wr);
    if (ok) {
        r.started = true;
        AssignProcessToJobObject(job, pi.hProcess);
        ResumeThread(pi.hThread);
        auto drain = [&]() {
            if (!rd) return;
            DWORD av = 0;
            char buf[2048];
            while (PeekNamedPipe(rd, 0, 0, 0, &av, 0) && av > 0) {
                DWORD n = 0;
                if (!ReadFile(rd, buf, min<DWORD>(av, sizeof buf), &n, 0) || !n) break;
                if (onOut) onOut(string(buf, n));
            }
        };
        DWORD t0 = GetTickCount();
        for (;;) {
            drain();
            if (WaitForSingleObject(pi.hProcess, 100) == WAIT_OBJECT_0) break;
            if (GetTickCount() - t0 > timeoutMs) { r.timeout = true; TerminateJobObject(job, 1); break; }
        }
        drain();
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        r.code = (int)code;
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    CloseHandle(job);
    if (rd) CloseHandle(rd);
    if (nul) CloseHandle(nul);
    return r;
}
bool runHiddenCapture(const S& cmdline, DWORD timeoutMs, UINT outCp, S& outText) {
    string raw;
    RunRes r = runScript(cmdline, L"", timeoutMs, false, [&](const string& b) { raw += b; });
    outText.clear();
    if (!raw.empty()) {
        int n = MultiByteToWideChar(outCp, 0, raw.data(), (int)raw.size(), 0, 0);
        if (n > 0) {
            outText.resize(n);
            MultiByteToWideChar(outCp, 0, raw.data(), (int)raw.size(), &outText[0], n);
        }
    }
    return r.started && !r.timeout && r.code == 0;
}

bool runPs(const S& script, DWORD timeoutMs, S& out) {
    S ps = L"$ProgressPreference='SilentlyContinue'; [Console]::OutputEncoding=[System.Text.Encoding]::UTF8; " + script;
    return runHiddenCapture(L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " +
                            encodePowerShellBase64(ps), timeoutMs, CP_UTF8, out);
}
static const S PS_TLS = L"try { [Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12 -bor [Net.SecurityProtocolType]::Tls13; } catch { try { [Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12; } catch {} } ";

// ---------- обновление sockets.sqlite3 через интернет + текстовый лог ----------
struct SocketWebUpdateResult {
    int fetchedUrls = 0;
    int totalUrls = 0;
    int upserted = 0;
    S logPath;
    S summary;
};

static S sanitizeUrlLine(const S& raw) {
    S s = trim(raw);
    size_t bad = s.find(L"](");
    if (bad != S::npos) s = s.substr(0, bad);
    while (!s.empty() && (s.back() == L')' || s.back() == L']' || s.back() == L'>')) s.pop_back();
    return trim(s);
}

static vector<S> getSocketSourceUrls(bool& hasCustomFile, size_t& customCount) {
    vector<S> urls;
    hasCustomFile = false;
    customCount = 0;
    error_code ec;
    if (fs::exists(SOCKURLS, ec)) {
        hasCustomFile = true;
        wistringstream ss(decode(readFile(SOCKURLS)));
        S line;
        while (getline(ss, line)) {
            line = sanitizeUrlLine(line);
            if (line.empty() || line[0] == L'#' || line[0] == L';') continue;
            if (lower(line).rfind(L"http://", 0) == 0 || lower(line).rfind(L"https://", 0) == 0) {
                urls.push_back(line);
                customCount++;
            }
        }
    }
    if (!urls.empty()) return urls;

    urls.push_back(L"https://en.wikipedia.org/wiki/List_of_Intel_Core_processors");
    urls.push_back(L"https://en.wikipedia.org/wiki/List_of_AMD_Ryzen_processors");
    urls.push_back(L"https://www.techpowerup.com/cpu-specs/");
    return urls;
}

static S normalizeSocketLabel(const S& raw) {
    S s = trim(raw);
    while (!s.empty() && (s.front() == L'[' || s.front() == L'(' || s.front() == L'"' || s.front() == L'\'')) s.erase(0, 1);
    while (!s.empty() && (s.back() == L']' || s.back() == L')' || s.back() == L'"' || s.back() == L'\'' || s.back() == L',' || s.back() == L';')) s.pop_back();
    s = trim(s);
    S lo = lower(s);
    if (lo.empty()) return L"";
    if (lo.rfind(L"lga", 0) == 0) {
        S rest = trim(s.substr(3));
        while (!rest.empty() && (rest.front() == L' ' || rest.front() == L'-')) rest.erase(0, 1);
        if (!rest.empty()) return L"LGA" + upper(rest);
    }
    if (lo.rfind(L"socket ", 0) == 0) {
        S rest = trim(s.substr(7));
        if (lower(rest).rfind(L"am", 0) == 0 || lower(rest).rfind(L"fm", 0) == 0 || lower(rest).rfind(L"lga", 0) == 0 || lower(rest).rfind(L"bga", 0) == 0)
            return upper(rest);
        return L"Socket " + rest;
    }
    if (lo.rfind(L"am", 0) == 0 || lo.rfind(L"fm", 0) == 0 || lo.rfind(L"bga", 0) == 0 || lo.rfind(L"sp", 0) == 0 || lo.rfind(L"tr", 0) == 0)
        return upper(s);
    return s;
}

static bool looksLikeSocket(const S& s) {
    S lo = lower(s);
    if (lo.size() < 2 || lo.size() > 28) return false;
    if (lo.find(L"lga") != S::npos || lo.find(L"socket") != S::npos || lo.find(L"bga") != S::npos) return true;
    if (lo.rfind(L"am", 0) == 0 && lo.size() <= 7) return true;
    if (lo.rfind(L"fm", 0) == 0 && lo.size() <= 7) return true;
    if (lo.rfind(L"sp", 0) == 0 && lo.size() <= 7) return true;
    if (lo.rfind(L"tr", 0) == 0 && lo.size() <= 7) return true;
    return false;
}

static bool looksLikeCpuModel(const S& s) {
    if (s.size() < 3 || s.size() > 90) return false;
    S lo = lower(s);
    bool hasDigit = any_of(s.begin(), s.end(), [](wchar_t c) { return iswdigit(c) != 0; });
    if (!hasDigit) return false;
    const wchar_t* kw[] = {
        L"ryzen", L"core", L"pentium", L"celeron", L"athlon", L"xeon", L"epyc",
        L"threadripper", L"phenom", L"sempron", L"fx-", L"processor", L"ultra"
    };
    for (auto k : kw) if (lo.find(k) != S::npos) return true;
    return false;
}

static size_t parseSocketRecordsFromText(const S& raw, vector<tuple<S, S, S, int>>& outRecords) {
    size_t added = 0;
    wistringstream ss(raw);
    S line;
    while (getline(ss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        line = trim(line);
        if (line.empty() || line[0] == L'#' || lower(line).rfind(L"err:", 0) == 0 || lower(line).rfind(L"meta:", 0) == 0) continue;

        wchar_t delim = L'\0';
        for (wchar_t d : {L'\t', L'|', L';', L','}) {
            if (line.find(d) != S::npos) { delim = d; break; }
        }
        if (delim == L'\0') continue;

        vector<S> cols;
        size_t a = 0;
        while (true) {
            size_t b = line.find(delim, a);
            S cell = trim(line.substr(a, b == S::npos ? S::npos : b - a));
            if (cell.size() >= 2 && cell.front() == L'"' && cell.back() == L'"')
                cell = trim(cell.substr(1, cell.size() - 2));
            cols.push_back(cell);
            if (b == S::npos) break;
            a = b + 1;
        }
        if (cols.size() < 2) continue;

        S model, sock;
        int yr = 2025;
        for (size_t i = 0; i < cols.size(); i++) {
            if (model.empty() && looksLikeCpuModel(cols[i])) model = cols[i];
            else if (sock.empty() && looksLikeSocket(cols[i])) sock = normalizeSocketLabel(cols[i]);
            else if (cols[i].size() == 4 && all_of(cols[i].begin(), cols[i].end(), [](wchar_t c) { return iswdigit(c) != 0; })) {
                int y = _wtoi(cols[i].c_str());
                if (y >= 2000 && y <= 2030) yr = y;
            }
        }
        if (model.empty() && cols.size() >= 2) {
            if (looksLikeSocket(cols[1])) { model = cols[0]; sock = normalizeSocketLabel(cols[1]); }
            else if (looksLikeSocket(cols[0])) { sock = normalizeSocketLabel(cols[0]); model = cols[1]; }
        }
        if (!model.empty() && !sock.empty() && looksLikeCpuModel(model)) {
            S kn = normCpuKey(model);
            if (!kn.empty()) {
                outRecords.emplace_back(kn, clean(model), sock, yr);
                added++;
            }
        }
    }
    return added;
}

SocketWebUpdateResult updateSocketsFromWeb(HWND hw) {
    SocketWebUpdateResult res;
    error_code ec;
    res.logPath = fs::absolute(SOCKLOGFILE, ec).wstring();

    appendLog(SOCKLOGFILE, L"=== Начало обновления базы сокетов sockets.sqlite3 ===");
    appendLog(SOCKLOGFILE, L"Рабочая папка: " + fs::current_path(ec).wstring());
    appendLog(SOCKLOGFILE, L"Файл БД сокетов: " + fs::absolute(SOCKDBFILE, ec).wstring());
    appendLog(SOCKLOGFILE, L"Файл seed: " + fs::absolute(SOCKSEED, ec).wstring() +
                    (fs::exists(SOCKSEED, ec) ? L" (найден)" : L" (не найден)"));

    bool hasUrlsFile = false;
    size_t customUrlsCount = 0;
    vector<S> urls = getSocketSourceUrls(hasUrlsFile, customUrlsCount);
    res.totalUrls = (int)urls.size();

    if (hasUrlsFile && customUrlsCount > 0)
        appendLog(SOCKLOGFILE, L"Источник URL: " + fs::absolute(SOCKURLS, ec).wstring() + L" (" + to_wstring(customUrlsCount) + L" URL)");
    else if (hasUrlsFile)
        appendLog(SOCKLOGFILE, L"Файл sockets_urls.txt пуст или без http/https URL — использованы резервные URL по умолчанию (" + to_wstring(urls.size()) + L")");
    else
        appendLog(SOCKLOGFILE, L"Файл sockets_urls.txt не найден — использованы URL по умолчанию (" + to_wstring(urls.size()) + L")");

    vector<tuple<S, S, S, int>> collected;

    for (size_t i = 0; i < urls.size(); i++) {
        if (hw) {
            PostMessageW(hw, WM_STATUS, 0, (LPARAM)new S(L"Обновление сокетов: загрузка " + to_wstring(i + 1) + L" / " + to_wstring(urls.size()) + L"..."));
            PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)i, (LPARAM)urls.size());
        }
        appendLog(SOCKLOGFILE, L"[" + to_wstring(i + 1) + L"/" + to_wstring(urls.size()) + L"] Запрос URL: " + urls[i]);

        S ps = PS_TLS +
               L"$u='" + escapePsSingleQuote(urls[i]) + L"'; "
               L"try { "
               L"  $hdr=@{ 'User-Agent'='Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36'; 'Accept'='text/html,application/xhtml+xml,application/xml;q=0.9,text/plain;q=0.8,*/*;q=0.7' }; "
               L"  $resp = Invoke-WebRequest -Uri $u -UseBasicParsing -TimeoutSec 25 -Headers $hdr; "
               L"  $body = [string]$resp.Content; "
               L"  $stCode = if ($resp.StatusCode) { $resp.StatusCode } else { 200 }; "
               L"  Write-Output ('META:status=' + $stCode + ';len=' + $body.Length); "
               L"  if ($body -match '<tr\\b') { "
               L"    $rows = [regex]::Matches($body, '(?is)<tr[^>]*>(.*?)</tr>'); "
               L"    foreach ($r in $rows) { "
               L"      $cells = [regex]::Matches($r.Groups[1].Value, '(?is)<t[dh][^>]*>(.*?)</t[dh]>'); "
               L"      if ($cells.Count -ge 2) { "
               L"        $vals = foreach ($c in $cells) { "
               L"          $txt = [regex]::Replace($c.Groups[1].Value, '(?is)<[^>]+>', ' '); "
               L"          $txt = [System.Net.WebUtility]::HtmlDecode($txt) -replace '\\s+', ' '; "
               L"          $txt.Trim() "
               L"        }; "
               L"        ($vals -join \"`t\") "
               L"      } "
               L"    } "
               L"  } else { "
               L"    $body "
               L"  } "
               L"} catch { "
               L"  $detail = $_.Exception.Message; "
               L"  if ($_.Exception.InnerException) { $detail += ' | Inner: ' + $_.Exception.InnerException.Message } "
               L"  Write-Output ('ERR:' + $detail); exit 1 "
               L"}";
        S out;
        bool ok = runPs(ps, 35000, out);

        S metaInfo = L"нет метаданных";
        S errDetail;
        wistringstream lss(out);
        S ln;
        while (getline(lss, ln)) {
            if (!ln.empty() && ln.back() == L'\r') ln.pop_back();
            if (ln.rfind(L"META:", 0) == 0) metaInfo = ln.substr(5);
            else if (ln.rfind(L"ERR:", 0) == 0) errDetail = trim(ln.substr(4));
        }
        if (errDetail.empty() && !ok) {
            errDetail = trim(out).empty() ? L"PowerShell вернул ошибку без текста (возможен таймаут или блокировка запуска)" : clean(out);
        }

        size_t parsedFromUrl = parseSocketRecordsFromText(out, collected);
        if (!errDetail.empty()) {
            appendLog(SOCKLOGFILE, L"[" + to_wstring(i + 1) + L"/" + to_wstring(urls.size()) + L"] ОШИБКА: " + errDetail +
                            L" (распознано записей: " + to_wstring(parsedFromUrl) + L")");
        } else {
            res.fetchedUrls++;
            appendLog(SOCKLOGFILE, L"[" + to_wstring(i + 1) + L"/" + to_wstring(urls.size()) + L"] ОК (" + metaInfo +
                            L"), распознано пар процессор/сокет: " + to_wstring(parsedFromUrl));
        }
    }

    if (hw) PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)urls.size(), (LPARAM)urls.size());
    appendLog(SOCKLOGFILE, L"Всего распознано записей со всех источников: " + to_wstring(collected.size()));

    if (!collected.empty() && gsdb) {
        sockDbExec("BEGIN IMMEDIATE");
        sqlite3_stmt* st = nullptr;
        bool ok = false;
        S dbErr;
        if (sqlite3_prepare_v2(gsdb,
            "INSERT INTO cpu_sockets(cpu_norm, cpu_model, socket, year, source) VALUES(?1,?2,?3,?4,'web') "
            "ON CONFLICT(cpu_norm) DO UPDATE SET "
            "cpu_model = CASE WHEN excluded.cpu_model != '' THEN excluded.cpu_model ELSE cpu_sockets.cpu_model END, "
            "socket = excluded.socket, "
            "year = CASE WHEN excluded.year > cpu_sockets.year THEN excluded.year ELSE cpu_sockets.year END, "
            "source = 'web'", -1, &st, nullptr) == SQLITE_OK) {
            ok = true;
            for (const auto& rec : collected) {
                sqlite3_bind_text16(st, 1, get<0>(rec).c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text16(st, 2, get<1>(rec).c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text16(st, 3, get<2>(rec).c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(st, 4, get<3>(rec));
                if (sqlite3_step(st) != SQLITE_DONE) {
                    ok = false;
                    const wchar_t* em = (const wchar_t*)sqlite3_errmsg16(gsdb);
                    if (em) dbErr = em;
                    break;
                }
                sqlite3_reset(st);
            }
            sqlite3_finalize(st);
        } else {
            const wchar_t* em = (const wchar_t*)sqlite3_errmsg16(gsdb);
            if (em) dbErr = em;
        }
        sockDbExec(ok ? "COMMIT" : "ROLLBACK");
        if (ok) {
            res.upserted = (int)collected.size();
            appendLog(SOCKLOGFILE, L"Запись в sockets.sqlite3 выполнена успешно: " + to_wstring(res.upserted) + L" записей");
        } else {
            appendLog(SOCKLOGFILE, L"ОШИБКА записи в sockets.sqlite3: " + (dbErr.empty() ? L"неизвестная ошибка SQLite" : dbErr));
        }
    }

    if (res.upserted > 0) {
        res.summary = L"База сокетов обновлена: обработано " + to_wstring(res.upserted) +
                      L" (источников: " + to_wstring(res.fetchedUrls) + L"/" + to_wstring(res.totalUrls) + L"). Лог: " + SOCKLOGFILE;
    } else if (res.fetchedUrls > 0) {
        res.summary = L"Источники ответили (" + to_wstring(res.fetchedUrls) + L"/" + to_wstring(res.totalUrls) +
                      L"), новых пар процессор/сокет не найдено. Лог: " + SOCKLOGFILE;
    } else {
        res.summary = L"Ошибка обновления сокетов из сети. Подробности в лог-файле: " + S(SOCKLOGFILE);
    }
    appendLog(SOCKLOGFILE, L"Итог: " + clean(res.summary));
    appendLog(SOCKLOGFILE, L"=== Завершение обновления базы сокетов ===");
    return res;
}

// ---------- офлайн-справочник моделей мониторов (monitors.sqlite3) ----------
struct MonitorEntry {
    const wchar_t* codes;
    const wchar_t* name;
    const wchar_t* diag;
    int year;
};
static const int MON_DATA_VERSION = 1;
static const MonitorEntry kBuiltinMonitors[] = {
    {L"E1920NR|SM1920NR", L"Samsung E1920NR", L"19", 2010},
    {L"E1920|SM1920", L"Samsung E1920", L"19", 2010},
    {L"B1940", L"Samsung B1940", L"19", 2009},
    {L"B1930", L"Samsung B1930", L"19", 2009},
    {L"B2240", L"Samsung B2240", L"21.5", 2010},
    {L"B2340", L"Samsung B2340", L"23", 2010},
    {L"P2270", L"Samsung P2270", L"21.5", 2011},
    {L"P2370", L"Samsung P2370", L"23", 2011},
    {L"2043NW", L"Samsung 2043NW", L"20", 2009},
    {L"2243NW", L"Samsung 2243NW", L"22", 2009},
    {L"2243BW", L"Samsung 2243BW", L"22", 2009},
    {L"2494HM", L"Samsung 2494HM", L"24", 2010},
    {L"S19A100N", L"Samsung S19A100N", L"18.5", 2011},
    {L"S19A300N", L"Samsung S19A300N", L"18.5", 2011},
    {L"S19B300N", L"Samsung S19B300N", L"18.5", 2012},
    {L"S19C200N", L"Samsung S19C200N", L"18.5", 2012},
    {L"S19C150F", L"Samsung S19C150F", L"18.5", 2012},
    {L"S19D300NY", L"Samsung S19D300NY", L"18.5", 2014},
    {L"S19F350", L"Samsung S19F350", L"18.5", 2016},
    {L"S20A300B", L"Samsung S20A300B", L"20", 2011},
    {L"S22A100N", L"Samsung S22A100N", L"21.5", 2011},
    {L"S22A300B", L"Samsung S22A300B", L"21.5", 2011},
    {L"S22A350H", L"Samsung S22A350H", L"21.5", 2011},
    {L"S22A450BW", L"Samsung S22A450BW", L"22", 2011},
    {L"S22B300B", L"Samsung S22B300B", L"21.5", 2012},
    {L"S22B350H", L"Samsung S22B350H", L"21.5", 2012},
    {L"S22C200B", L"Samsung S22C200B", L"21.5", 2012},
    {L"S22C300H", L"Samsung S22C300H", L"21.5", 2012},
    {L"S22D300NY", L"Samsung S22D300NY", L"21.5", 2014},
    {L"S22D300H", L"Samsung S22D300H", L"21.5", 2014},
    {L"S22E200B", L"Samsung S22E200B", L"21.5", 2014},
    {L"S22E310HY", L"Samsung S22E310HY", L"21.5", 2015},
    {L"S22E450M", L"Samsung S22E450M", L"21.5", 2015},
    {L"S22F350FH", L"Samsung S22F350FH", L"21.5", 2016},
    {L"S22F352FHI", L"Samsung S22F352FHI", L"21.5", 2016},
    {L"S23A350H", L"Samsung S23A350H", L"23", 2011},
    {L"S23C350H", L"Samsung S23C350H", L"23", 2012},
    {L"S24A350H", L"Samsung S24A350H", L"23.6", 2011},
    {L"S24B350H", L"Samsung S24B350H", L"23.6", 2012},
    {L"S24C450BW", L"Samsung S24C450BW", L"24", 2012},
    {L"S24C350H", L"Samsung S24C350H", L"23.6", 2012},
    {L"S24D300H", L"Samsung S24D300H", L"23.6", 2014},
    {L"S24D391HL", L"Samsung S24D391HL", L"23.6", 2014},
    {L"S24E200BL", L"Samsung S24E200BL", L"23.6", 2014},
    {L"S24E310HL", L"Samsung S24E310HL", L"23.6", 2015},
    {L"S24E450M", L"Samsung S24E450M", L"24", 2015},
    {L"S24F350FH", L"Samsung S24F350FH", L"23.5", 2016},
    {L"S24F356FHI", L"Samsung S24F356FHI", L"23.5", 2016},
    {L"S24H850QF", L"Samsung S24H850QF", L"23.8", 2017},
    {L"S27A350H", L"Samsung S27A350H", L"27", 2011},
    {L"S27D390H", L"Samsung S27D390H", L"27", 2014},
    {L"S27E330H", L"Samsung S27E330H", L"27", 2015},
    {L"S27F350FH", L"Samsung S27F350FH", L"27", 2016},
    {L"S27H850QF", L"Samsung S27H850QF", L"27", 2017},
    {L"S27R350FH", L"Samsung S27R350FH", L"27", 2019},
    {L"U28E590D", L"Samsung U28E590D", L"28", 2015},
    {L"U28D590D", L"Samsung U28D590D", L"28", 2014},
    {L"U32J590UQ", L"Samsung U32J590UQ", L"31.5", 2018},
    {L"S32D850T", L"Samsung S32D850T", L"32", 2014},
    {L"C24F390FH", L"Samsung C24F390FH", L"23.5", 2016},
    {L"C24F396FHI", L"Samsung C24F396FHI", L"23.5", 2016},
    {L"C27F390FH", L"Samsung C27F390FH", L"27", 2016},
    {L"C27F396FHI", L"Samsung C27F396FHI", L"27", 2016},
    {L"C27H800FC", L"Samsung C27H800FC", L"27", 2016},
    {L"C32F391FW", L"Samsung C32F391FW", L"31.5", 2016},
    {L"LS19F350", L"Samsung LS19F350", L"18.5", 2016},
    {L"LS22F350FHI", L"Samsung LS22F350FHI", L"21.5", 2016},
    {L"LS24F350FHI", L"Samsung LS24F350FHI", L"23.5", 2016},
    {L"LS27F350FHI", L"Samsung LS27F350FHI", L"27", 2016},
    {L"LS22R350FHI", L"Samsung LS22R350FHI", L"21.5", 2019},
    {L"LS24R350FHI", L"Samsung LS24R350FHI", L"23.8", 2019},
    {L"LS27R350FHI", L"Samsung LS27R350FHI", L"27", 2019},
    {L"LS24C360EAI", L"Samsung LS24C360EAI", L"23.5", 2019},
    {L"LS24C366EAI", L"Samsung LS24C366EAI", L"23.5", 2019},
    {L"LS27C366EAI", L"Samsung LS27C366EAI", L"27", 2019},
    {L"LS24D300GA", L"Samsung LS24D300GA", L"23.8", 2021},
    {L"LS24AG320NI", L"Samsung LS24AG320NI", L"23.8", 2020},
    {L"LS27AG320NI", L"Samsung LS27AG320NI", L"27", 2020},
    {L"LS27AM500NI", L"Samsung LS27AM500NI", L"27", 2021},
    {L"LF24T350FH", L"Samsung LF24T350FH", L"23.8", 2020},
    {L"LF27T350FH", L"Samsung LF27T350FH", L"27", 2020},
    {L"LS24A336NH", L"Samsung LS24A336NH", L"23.8", 2022},
    {L"E1910H", L"Dell E1910H", L"18.5", 2009},
    {L"E1911", L"Dell E1911", L"18.5", 2011},
    {L"E1912H", L"Dell E1912H", L"18.5", 2011},
    {L"E1913", L"Dell E1913", L"19", 2013},
    {L"E1914H", L"Dell E1914H", L"18.5", 2014},
    {L"E1916H", L"Dell E1916H", L"18.5", 2016},
    {L"E1920H", L"Dell E1920H", L"18.5", 2019},
    {L"E2010H", L"Dell E2010H", L"20", 2009},
    {L"E2011H", L"Dell E2011H", L"20", 2011},
    {L"E2012H", L"Dell E2012H", L"20", 2011},
    {L"E2014H", L"Dell E2014H", L"19.5", 2013},
    {L"E2016H", L"Dell E2016H", L"19.5", 2016},
    {L"E2020H", L"Dell E2020H", L"19.5", 2019},
    {L"E2210", L"Dell E2210", L"22", 2009},
    {L"E2211H", L"Dell E2211H", L"21.5", 2010},
    {L"E2213H", L"Dell E2213H", L"21.5", 2012},
    {L"E2214H", L"Dell E2214H", L"21.5", 2013},
    {L"E2216H", L"Dell E2216H", L"21.5", 2016},
    {L"E2216HV", L"Dell E2216HV", L"21.5", 2016},
    {L"E2218HN", L"Dell E2218HN", L"21.5", 2018},
    {L"E2219HN", L"Dell E2219HN", L"21.5", 2019},
    {L"E2220H", L"Dell E2220H", L"21.5", 2020},
    {L"E2222H", L"Dell E2222H", L"21.5", 2021},
    {L"E2225H", L"Dell E2225H", L"21.5", 2024},
    {L"E2310H", L"Dell E2310H", L"23", 2009},
    {L"E2311H", L"Dell E2311H", L"23", 2010},
    {L"E2313H", L"Dell E2313H", L"23", 2012},
    {L"E2314H", L"Dell E2314H", L"23", 2013},
    {L"E2316H", L"Dell E2316H", L"23", 2016},
    {L"E2318H", L"Dell E2318H", L"23", 2018},
    {L"E2318HN", L"Dell E2318HN", L"23", 2018},
    {L"E2414H", L"Dell E2414H", L"23.8", 2014},
    {L"E2416H", L"Dell E2416H", L"23.8", 2016},
    {L"E2417H", L"Dell E2417H", L"23.8", 2017},
    {L"E2420H", L"Dell E2420H", L"23.8", 2020},
    {L"E2421HN", L"Dell E2421HN", L"23.8", 2021},
    {L"E2423H", L"Dell E2423H", L"23.8", 2023},
    {L"E2425H", L"Dell E2425H", L"23.8", 2024},
    {L"E2720H", L"Dell E2720H", L"27", 2020},
    {L"E2722H", L"Dell E2722H", L"27", 2021},
    {L"E2723H", L"Dell E2723H", L"27", 2023},
    {L"E2725H", L"Dell E2725H", L"27", 2024},
    {L"P1913", L"Dell P1913", L"19", 2012},
    {L"P1914S", L"Dell P1914S", L"19", 2014},
    {L"P2012H", L"Dell P2012H", L"20", 2011},
    {L"P2210", L"Dell P2210", L"22", 2009},
    {L"P2211H", L"Dell P2211H", L"21.5", 2010},
    {L"P2212H", L"Dell P2212H", L"21.5", 2011},
    {L"P2213", L"Dell P2213", L"22", 2012},
    {L"P2214H", L"Dell P2214H", L"21.5", 2013},
    {L"P2217H", L"Dell P2217H", L"21.5", 2017},
    {L"P2219H", L"Dell P2219H", L"21.5", 2018},
    {L"P2222H", L"Dell P2222H", L"21.5", 2021},
    {L"P2310H", L"Dell P2310H", L"23", 2009},
    {L"P2311H", L"Dell P2311H", L"23", 2010},
    {L"P2312H", L"Dell P2312H", L"23", 2011},
    {L"P2314H", L"Dell P2314H", L"23", 2013},
    {L"P2317H", L"Dell P2317H", L"23", 2017},
    {L"P2319H", L"Dell P2319H", L"23", 2018},
    {L"P2412H", L"Dell P2412H", L"24", 2011},
    {L"P2414H", L"Dell P2414H", L"23.8", 2013},
    {L"P2416D", L"Dell P2416D", L"23.8", 2015},
    {L"P2417H", L"Dell P2417H", L"23.8", 2017},
    {L"P2418D", L"Dell P2418D", L"23.8", 2018},
    {L"P2418HT", L"Dell P2418HT", L"23.8", 2018},
    {L"P2419H", L"Dell P2419H", L"23.8", 2018},
    {L"P2419HC", L"Dell P2419HC", L"23.8", 2019},
    {L"P2421", L"Dell P2421", L"24.1", 2020},
    {L"P2421D", L"Dell P2421D", L"23.8", 2020},
    {L"P2422H", L"Dell P2422H", L"23.8", 2021},
    {L"P2423", L"Dell P2423", L"24.1", 2022},
    {L"P2423D", L"Dell P2423D", L"23.8", 2022},
    {L"P2425H", L"Dell P2425H", L"24", 2024},
    {L"P2715Q", L"Dell P2715Q", L"27", 2015},
    {L"P2717H", L"Dell P2717H", L"27", 2017},
    {L"P2719H", L"Dell P2719H", L"27", 2018},
    {L"P2720D", L"Dell P2720D", L"27", 2020},
    {L"P2720DC", L"Dell P2720DC", L"27", 2020},
    {L"P2721Q", L"Dell P2721Q", L"27", 2020},
    {L"P2722H", L"Dell P2722H", L"27", 2021},
    {L"P2723D", L"Dell P2723D", L"27", 2022},
    {L"P2725H", L"Dell P2725H", L"27", 2024},
    {L"P2815Q", L"Dell P2815Q", L"28", 2015},
    {L"P3221D", L"Dell P3221D", L"31.5", 2020},
    {L"S2209W", L"Dell S2209W", L"22", 2009},
    {L"S2216H", L"Dell S2216H", L"21.5", 2015},
    {L"S2218H", L"Dell S2218H", L"21.5", 2018},
    {L"S2240L", L"Dell S2240L", L"21.5", 2012},
    {L"S2240M", L"Dell S2240M", L"21.5", 2012},
    {L"S2316H", L"Dell S2316H", L"23", 2015},
    {L"S2319H", L"Dell S2319H", L"23", 2018},
    {L"S2340L", L"Dell S2340L", L"23", 2012},
    {L"S2415H", L"Dell S2415H", L"23.8", 2015},
    {L"S2417DG", L"Dell S2417DG", L"23.8", 2016},
    {L"S2419H", L"Dell S2419H", L"23.8", 2019},
    {L"S2421H", L"Dell S2421H", L"23.8", 2020},
    {L"S2421HN", L"Dell S2421HN", L"23.8", 2020},
    {L"S2421HS", L"Dell S2421HS", L"23.8", 2020},
    {L"S2425H", L"Dell S2425H", L"24", 2024},
    {L"S2715H", L"Dell S2715H", L"27", 2015},
    {L"S2719DM", L"Dell S2719DM", L"27", 2019},
    {L"S2721H", L"Dell S2721H", L"27", 2020},
    {L"S2721HN", L"Dell S2721HN", L"27", 2020},
    {L"S2721D", L"Dell S2721D", L"27", 2020},
    {L"S2722DC", L"Dell S2722DC", L"27", 2021},
    {L"S2722QC", L"Dell S2722QC", L"27", 2021},
    {L"S2725H", L"Dell S2725H", L"27", 2024},
    {L"SE2216H", L"Dell SE2216H", L"21.5", 2016},
    {L"SE2219H", L"Dell SE2219H", L"21.5", 2019},
    {L"SE2222H", L"Dell SE2222H", L"21.5", 2021},
    {L"SE2417HG", L"Dell SE2417HG", L"23.6", 2017},
    {L"SE2419H", L"Dell SE2419H", L"23.8", 2019},
    {L"SE2419HR", L"Dell SE2419HR", L"23.8", 2019},
    {L"SE2422H", L"Dell SE2422H", L"23.8", 2021},
    {L"SE2719H", L"Dell SE2719H", L"27", 2019},
    {L"SE2722H", L"Dell SE2722H", L"27", 2021},
    {L"ST2220L", L"Dell ST2220L", L"21.5", 2011},
    {L"ST2320L", L"Dell ST2320L", L"23", 2011},
    {L"SP2309W", L"Dell SP2309W", L"23", 2009},
    {L"SP2208WFP", L"Dell SP2208WFP", L"22", 2009},
    {L"U2410", L"Dell U2410", L"24", 2009},
    {L"U2412M", L"Dell U2412M", L"24", 2011},
    {L"U2413", L"Dell U2413", L"24", 2012},
    {L"U2414H", L"Dell U2414H", L"23.8", 2014},
    {L"U2415", L"Dell U2415", L"24", 2014},
    {L"U2417H", L"Dell U2417H", L"23.8", 2016},
    {L"U2419H", L"Dell U2419H", L"23.8", 2018},
    {L"U2419HC", L"Dell U2419HC", L"23.8", 2018},
    {L"U2422H", L"Dell U2422H", L"23.8", 2021},
    {L"U2518D", L"Dell U2518D", L"25", 2017},
    {L"U2520D", L"Dell U2520D", L"25", 2019},
    {L"U2711", L"Dell U2711", L"27", 2010},
    {L"U2713H", L"Dell U2713H", L"27", 2012},
    {L"U2715H", L"Dell U2715H", L"27", 2014},
    {L"U2717D", L"Dell U2717D", L"27", 2016},
    {L"U2718Q", L"Dell U2718Q", L"27", 2017},
    {L"U2719D", L"Dell U2719D", L"27", 2018},
    {L"U2720Q", L"Dell U2720Q", L"27", 2020},
    {L"U2722D", L"Dell U2722D", L"27", 2021},
    {L"U2723QE", L"Dell U2723QE", L"27", 2022},
    {L"U3011", L"Dell U3011", L"30", 2009},
    {L"U3014", L"Dell U3014", L"30", 2013},
    {L"U3415W", L"Dell U3415W", L"34", 2015},
    {L"U3417W", L"Dell U3417W", L"34", 2016},
    {L"U3419W", L"Dell U3419W", L"34", 2019},
    {L"U3818DW", L"Dell U3818DW", L"37.5", 2017},
    {L"U4320Q", L"Dell U4320Q", L"42.5", 2020},
    {L"U4919DW", L"Dell U4919DW", L"49", 2018},
    {L"UP2414Q", L"Dell UP2414Q", L"23.8", 2014},
    {L"UP2516D", L"Dell UP2516D", L"25", 2015},
    {L"UP2716D", L"Dell UP2716D", L"27", 2016},
    {L"UP3216Q", L"Dell UP3216Q", L"31.5", 2016},
    {L"C2422HE", L"Dell C2422HE", L"23.8", 2021},
    {L"C2722DE", L"Dell C2722DE", L"27", 2021},
    {L"G2422HS", L"Dell G2422HS", L"23.8", 2022},
    {L"G2722HS", L"Dell G2722HS", L"27", 2022},
    {L"G3223Q", L"Dell G3223Q", L"32", 2022},
    {L"AW2518H", L"Dell AW2518H", L"24.5", 2017},
    {L"AW2521H", L"Dell AW2521H", L"24.5", 2020},
    {L"AW2720HF", L"Dell AW2720HF", L"27", 2019},
    {L"AW3418DW", L"Dell AW3418DW", L"34", 2017},
    {L"AW3423DW", L"Dell AW3423DW", L"34", 2022},
    {L"E1941S", L"LG E1941S", L"18.5", 2010},
    {L"E2042C", L"LG E2042C", L"20", 2010},
    {L"E2211S", L"LG E2211S", L"21.5", 2010},
    {L"E2242C", L"LG E2242C", L"21.5", 2010},
    {L"IPS225V", L"LG IPS225V", L"21.5", 2011},
    {L"IPS226V", L"LG IPS226V", L"21.5", 2011},
    {L"IPS231P", L"LG IPS231P", L"23", 2010},
    {L"IPS235P", L"LG IPS235P", L"23", 2010},
    {L"IPS236V", L"LG IPS236V", L"23", 2011},
    {L"IPS237L", L"LG IPS237L", L"23", 2012},
    {L"IPS277L", L"LG IPS277L", L"27", 2012},
    {L"19EN33S", L"LG 19EN33S", L"19", 2013},
    {L"20EN33S", L"LG 20EN33S", L"19.5", 2013},
    {L"20M35A", L"LG 20M35A", L"19.5", 2013},
    {L"20M37A", L"LG 20M37A", L"19.5", 2014},
    {L"20MP38A", L"LG 20MP38A", L"19.5", 2014},
    {L"20MK400H", L"LG 20MK400H", L"19.5", 2017},
    {L"22EA53V", L"LG 22EA53V", L"21.5", 2012},
    {L"22EA63V", L"LG 22EA63V", L"21.5", 2013},
    {L"22EN33S", L"LG 22EN33S", L"21.5", 2013},
    {L"22M35A", L"LG 22M35A", L"21.5", 2013},
    {L"22M38A", L"LG 22M38A", L"21.5", 2014},
    {L"22M47VQ", L"LG 22M47VQ", L"21.5", 2015},
    {L"22MP48D", L"LG 22MP48D", L"21.5", 2016},
    {L"22MP58VQ", L"LG 22MP58VQ", L"21.5", 2017},
    {L"22MK400H", L"LG 22MK400H", L"21.5", 2018},
    {L"22MP410", L"LG 22MP410", L"21.5", 2019},
    {L"22BN550Y", L"LG 22BN550Y", L"21.5", 2020},
    {L"23EA63V", L"LG 23EA63V", L"23", 2013},
    {L"23MP55HQ", L"LG 23MP55HQ", L"23", 2014},
    {L"24EA53VQ", L"LG 24EA53VQ", L"23.8", 2013},
    {L"24M35H", L"LG 24M35H", L"23.6", 2013},
    {L"24M38H", L"LG 24M38H", L"23.6", 2014},
    {L"24MP48HQ", L"LG 24MP48HQ", L"23.8", 2015},
    {L"24MP58VQ", L"LG 24MP58VQ", L"23.8", 2017},
    {L"24MP59G", L"LG 24MP59G", L"23.8", 2018},
    {L"24MK430H", L"LG 24MK430H", L"23.8", 2018},
    {L"24MK600M", L"LG 24MK600M", L"23.8", 2018},
    {L"24MP400", L"LG 24MP400", L"23.8", 2019},
    {L"24MP88HV", L"LG 24MP88HV", L"23.8", 2015},
    {L"24GL600F", L"LG 24GL600F", L"23.6", 2019},
    {L"24GN600", L"LG 24GN600", L"23.8", 2020},
    {L"24GN650", L"LG 24GN650", L"23.8", 2020},
    {L"24QP500", L"LG 24QP500", L"23.8", 2021},
    {L"25UM58", L"LG 25UM58", L"25", 2016},
    {L"27EA33V", L"LG 27EA33V", L"27", 2012},
    {L"27EA63V", L"LG 27EA63V", L"27", 2013},
    {L"27MP35HQ", L"LG 27MP35HQ", L"27", 2013},
    {L"27MP48HQ", L"LG 27MP48HQ", L"27", 2015},
    {L"27MP58VQ", L"LG 27MP58VQ", L"27", 2017},
    {L"27MP59G", L"LG 27MP59G", L"27", 2018},
    {L"27MK430H", L"LG 27MK430H", L"27", 2018},
    {L"27MK600M", L"LG 27MK600M", L"27", 2018},
    {L"27MP400", L"LG 27MP400", L"27", 2019},
    {L"27UD58", L"LG 27UD58", L"27", 2016},
    {L"27UD59", L"LG 27UD59", L"27", 2016},
    {L"27UK650", L"LG 27UK650", L"27", 2018},
    {L"27UL500", L"LG 27UL500", L"27", 2019},
    {L"27UL850", L"LG 27UL850", L"27", 2019},
    {L"27GL650F", L"LG 27GL650F", L"27", 2019},
    {L"27GL850", L"LG 27GL850", L"27", 2019},
    {L"27GN650", L"LG 27GN650", L"27", 2020},
    {L"27GN800", L"LG 27GN800", L"27", 2020},
    {L"27GP850", L"LG 27GP850", L"27", 2021},
    {L"27QN600", L"LG 27QN600", L"27", 2021},
    {L"29UM57", L"LG 29UM57", L"29", 2015},
    {L"29UM68", L"LG 29UM68", L"29", 2015},
    {L"29WK600", L"LG 29WK600", L"29", 2018},
    {L"32UD59", L"LG 32UD59", L"31.5", 2016},
    {L"32UN500", L"LG 32UN500", L"31.5", 2020},
    {L"32GK850", L"LG 32GK850", L"31.5", 2017},
    {L"34UM58", L"LG 34UM58", L"34", 2014},
    {L"34UM69G", L"LG 34UM69G", L"34", 2015},
    {L"34UM88", L"LG 34UM88", L"34", 2014},
    {L"34WK650", L"LG 34WK650", L"34", 2018},
    {L"34WN650", L"LG 34WN650", L"34", 2019},
    {L"34GN850", L"LG 34GN850", L"34", 2020},
    {L"V173", L"Acer V173", L"17", 2009},
    {L"V176L", L"Acer V176L", L"17", 2010},
    {L"V193", L"Acer V193", L"19", 2009},
    {L"V193HQV", L"Acer V193HQV", L"18.5", 2010},
    {L"V196HQL", L"Acer V196HQL", L"18.5", 2012},
    {L"V196L", L"Acer V196L", L"18.5", 2012},
    {L"V203H", L"Acer V203H", L"20", 2009},
    {L"V206HQL", L"Acer V206HQL", L"19.5", 2012},
    {L"V226HQL", L"Acer V226HQL", L"21.5", 2012},
    {L"V226WL", L"Acer V226WL", L"22", 2011},
    {L"V226HQV", L"Acer V226HQV", L"21.5", 2012},
    {L"V227Q", L"Acer V227Q", L"21.5", 2016},
    {L"V236H", L"Acer V236H", L"23", 2011},
    {L"V236HL", L"Acer V236HL", L"23", 2011},
    {L"V246HL", L"Acer V246HL", L"23.6", 2012},
    {L"V247Y", L"Acer V247Y", L"23.8", 2017},
    {L"V277", L"Acer V277", L"27", 2017},
    {L"S220HQL", L"Acer S220HQL", L"21.5", 2012},
    {L"S230HL", L"Acer S230HL", L"23", 2010},
    {L"S235HL", L"Acer S235HL", L"23", 2011},
    {L"S240HL", L"Acer S240HL", L"24", 2011},
    {L"S241HL", L"Acer S241HL", L"24", 2011},
    {L"S231HL", L"Acer S231HL", L"23", 2010},
    {L"H226HQL", L"Acer H226HQL", L"21.5", 2012},
    {L"H236HL", L"Acer H236HL", L"23", 2011},
    {L"G226HQL", L"Acer G226HQL", L"21.5", 2012},
    {L"G236HL", L"Acer G236HL", L"23", 2011},
    {L"G246HL", L"Acer G246HL", L"23.6", 2012},
    {L"G206HQL", L"Acer G206HQL", L"19.5", 2012},
    {L"KA220HQ", L"Acer KA220HQ", L"21.5", 2017},
    {L"KA240H", L"Acer KA240H", L"23.6", 2017},
    {L"KA241Y", L"Acer KA241Y", L"23.8", 2019},
    {L"KA242Y", L"Acer KA242Y", L"23.8", 2019},
    {L"KA272", L"Acer KA272", L"27", 2019},
    {L"K222HQL", L"Acer K222HQL", L"21.5", 2016},
    {L"K242HL", L"Acer K242HL", L"23.6", 2016},
    {L"SB220Q", L"Acer SB220Q", L"21.5", 2018},
    {L"SB241Y", L"Acer SB241Y", L"23.8", 2019},
    {L"SB271", L"Acer SB271", L"27", 2019},
    {L"EK220Q", L"Acer EK220Q", L"21.5", 2019},
    {L"EK240Y", L"Acer EK240Y", L"23.8", 2019},
    {L"EK241Y", L"Acer EK241Y", L"23.8", 2019},
    {L"EK271", L"Acer EK271", L"27", 2019},
    {L"R240HY", L"Acer R240HY", L"23.8", 2016},
    {L"R271", L"Acer R271", L"27", 2016},
    {L"RT240Y", L"Acer RT240Y", L"23.8", 2019},
    {L"CB241H", L"Acer CB241H", L"23.8", 2018},
    {L"CB271H", L"Acer CB271H", L"27", 2018},
    {L"VG240Y", L"Acer VG240Y", L"23.8", 2019},
    {L"VG270", L"Acer VG270", L"27", 2019},
    {L"XF240Q", L"Acer XF240Q", L"23.6", 2018},
    {L"XV272U", L"Acer XV272U", L"27", 2019},
    {L"KG241Q", L"Acer KG241Q", L"23.6", 2019},
    {L"KG271", L"Acer KG271", L"27", 2019},
    {L"ED242QR", L"Acer ED242QR", L"23.6", 2017},
    {L"ET221Q", L"Acer ET221Q", L"21.5", 2017},
    {L"B226WL", L"Acer B226WL", L"22", 2009},
    {L"B246HL", L"Acer B246HL", L"24", 2011},
    {L"X193HQ", L"Acer X193HQ", L"18.5", 2009},
    {L"X203H", L"Acer X203H", L"20", 2009},
    {L"P244W", L"Acer P244W", L"24", 2009},
    {L"VS197", L"ASUS VS197", L"18.5", 2011},
    {L"VS207", L"ASUS VS207", L"19.5", 2012},
    {L"VS228", L"ASUS VS228", L"21.5", 2012},
    {L"VS229", L"ASUS VS229", L"21.5", 2016},
    {L"VS238", L"ASUS VS238", L"23", 2012},
    {L"VS239", L"ASUS VS239", L"23", 2012},
    {L"VS247", L"ASUS VS247", L"23.6", 2013},
    {L"VS248", L"ASUS VS248", L"24", 2012},
    {L"VS278", L"ASUS VS278", L"27", 2013},
    {L"VW193", L"ASUS VW193", L"19", 2009},
    {L"VW198", L"ASUS VW198", L"19", 2010},
    {L"VW199", L"ASUS VW199", L"19", 2010},
    {L"VW220", L"ASUS VW220", L"22", 2009},
    {L"VW224", L"ASUS VW224", L"22", 2009},
    {L"VW246", L"ASUS VW246", L"24", 2010},
    {L"VW247", L"ASUS VW247", L"23.6", 2011},
    {L"VX228H", L"ASUS VX228H", L"21.5", 2013},
    {L"VX229H", L"ASUS VX229H", L"21.5", 2017},
    {L"VX238H", L"ASUS VX238H", L"23", 2013},
    {L"VX239H", L"ASUS VX239H", L"23", 2013},
    {L"VX24AH", L"ASUS VX24AH", L"24", 2013},
    {L"VX248H", L"ASUS VX248H", L"24", 2013},
    {L"VX278H", L"ASUS VX278H", L"27", 2013},
    {L"VX279H", L"ASUS VX279H", L"27", 2017},
    {L"VP228", L"ASUS VP228", L"21.5", 2016},
    {L"VP229", L"ASUS VP229", L"21.5", 2017},
    {L"VP238", L"ASUS VP238", L"23", 2016},
    {L"VP239", L"ASUS VP239", L"23", 2016},
    {L"VP247", L"ASUS VP247", L"23.6", 2016},
    {L"VP248", L"ASUS VP248", L"24", 2016},
    {L"VP249", L"ASUS VP249", L"23.8", 2018},
    {L"VP278", L"ASUS VP278", L"27", 2016},
    {L"VP279", L"ASUS VP279", L"27", 2017},
    {L"VA229", L"ASUS VA229", L"21.5", 2018},
    {L"VA24", L"ASUS VA24", L"23.8", 2018},
    {L"VA24DQ", L"ASUS VA24DQ", L"23.8", 2018},
    {L"VA27", L"ASUS VA27", L"27", 2018},
    {L"VA27DQ", L"ASUS VA27DQ", L"27", 2018},
    {L"VG245H", L"ASUS VG245H", L"24", 2016},
    {L"VG248QE", L"ASUS VG248QE", L"24", 2012},
    {L"VG249Q", L"ASUS VG249Q", L"23.8", 2018},
    {L"VG258QM", L"ASUS VG258QM", L"24.5", 2019},
    {L"VG259Q", L"ASUS VG259Q", L"24.5", 2019},
    {L"VG27AQ", L"ASUS VG27AQ", L"27", 2019},
    {L"VG278Q", L"ASUS VG278Q", L"27", 2016},
    {L"VG279Q", L"ASUS VG279Q", L"27", 2018},
    {L"VG328H1B", L"ASUS VG328H1B", L"31.5", 2018},
    {L"VZ229HE", L"ASUS VZ229HE", L"21.5", 2016},
    {L"VZ239HE", L"ASUS VZ239HE", L"23", 2016},
    {L"VZ249HE", L"ASUS VZ249HE", L"23.8", 2018},
    {L"VZ279HE", L"ASUS VZ279HE", L"27", 2018},
    {L"PA238Q", L"ASUS PA238Q", L"23", 2011},
    {L"PA248Q", L"ASUS PA248Q", L"24.1", 2011},
    {L"PA24A", L"ASUS PA24A", L"24", 2013},
    {L"PB238Q", L"ASUS PB238Q", L"23", 2012},
    {L"PB278Q", L"ASUS PB278Q", L"27", 2012},
    {L"PB287Q", L"ASUS PB287Q", L"28", 2013},
    {L"PA279Q", L"ASUS PA279Q", L"27", 2013},
    {L"PA329Q", L"ASUS PA329Q", L"32", 2016},
    {L"PA247CV", L"ASUS PA247CV", L"23.8", 2020},
    {L"PA278CV", L"ASUS PA278CV", L"27", 2019},
    {L"PA279CV", L"ASUS PA279CV", L"27", 2019},
    {L"ML228H", L"ASUS ML228H", L"21.5", 2013},
    {L"ML238H", L"ASUS ML238H", L"23", 2013},
    {L"MX259H", L"ASUS MX259H", L"25", 2015},
    {L"MX279H", L"ASUS MX279H", L"27", 2015},
    {L"MG279Q", L"ASUS MG279Q", L"27", 2015},
    {L"MG28UQ", L"ASUS MG28UQ", L"28", 2015},
    {L"BE229QLB", L"ASUS BE229QLB", L"21.5", 2017},
    {L"BE239QLB", L"ASUS BE239QLB", L"23", 2017},
    {L"BE24DQLB", L"ASUS BE24DQLB", L"23.8", 2017},
    {L"BE27AQLB", L"ASUS BE27AQLB", L"27", 2017},
    {L"G2220HD", L"BenQ G2220HD", L"21.5", 2010},
    {L"G2222HDL", L"BenQ G2222HDL", L"21.5", 2011},
    {L"G2420HD", L"BenQ G2420HD", L"24", 2010},
    {L"GL2023A", L"BenQ GL2023A", L"19.5", 2012},
    {L"GL2250", L"BenQ GL2250", L"21.5", 2012},
    {L"GL2450", L"BenQ GL2450", L"24", 2012},
    {L"GL2450HM", L"BenQ GL2450HM", L"24", 2012},
    {L"GL2460", L"BenQ GL2460", L"24", 2013},
    {L"GL2480", L"BenQ GL2480", L"24", 2015},
    {L"GL2760H", L"BenQ GL2760H", L"27", 2013},
    {L"GW2255", L"BenQ GW2255", L"21.5", 2014},
    {L"GW2265", L"BenQ GW2265", L"21.5", 2015},
    {L"GW2270", L"BenQ GW2270", L"21.5", 2016},
    {L"GW2280", L"BenQ GW2280", L"21.5", 2017},
    {L"GW2283", L"BenQ GW2283", L"21.5", 2018},
    {L"GW2406Z", L"BenQ GW2406Z", L"23.8", 2018},
    {L"GW2480", L"BenQ GW2480", L"23.8", 2019},
    {L"GW2480L", L"BenQ GW2480L", L"23.8", 2019},
    {L"GW2780", L"BenQ GW2780", L"27", 2019},
    {L"GW2780T", L"BenQ GW2780T", L"27", 2019},
    {L"BL2420PT", L"BenQ BL2420PT", L"23.8", 2016},
    {L"BL2480", L"BenQ BL2480", L"23.8", 2018},
    {L"BL2780", L"BenQ BL2780", L"27", 2018},
    {L"EW2440L", L"BenQ EW2440L", L"24", 2014},
    {L"EW2775ZH", L"BenQ EW2775ZH", L"27", 2015},
    {L"EW277HDR", L"BenQ EW277HDR", L"27", 2018},
    {L"EX2510", L"BenQ EX2510", L"24.5", 2018},
    {L"EX2780Q", L"BenQ EX2780Q", L"27", 2019},
    {L"PD2500Q", L"BenQ PD2500Q", L"25", 2017},
    {L"PD2700Q", L"BenQ PD2700Q", L"27", 2017},
    {L"SW271", L"BenQ SW271", L"27", 2017},
    {L"SW2700PT", L"BenQ SW2700PT", L"27", 2014},
    {L"XL2411", L"BenQ XL2411", L"24", 2012},
    {L"XL2411Z", L"BenQ XL2411Z", L"24", 2014},
    {L"XL2420T", L"BenQ XL2420T", L"24", 2012},
    {L"XL2540", L"BenQ XL2540", L"24.5", 2015},
    {L"XL2746S", L"BenQ XL2746S", L"27", 2017},
    {L"RL2455HM", L"BenQ RL2455HM", L"24", 2012},
    {L"E2200HD", L"BenQ E2200HD", L"21.5", 2009},
    {L"E2220HD", L"BenQ E2220HD", L"21.5", 2010},
    {L"E2420HD", L"BenQ E2420HD", L"24", 2010},
    {L"T2200HD", L"BenQ T2200HD", L"21.5", 2010},
    {L"V2220H", L"BenQ V2220H", L"21.5", 2010},
    {L"V2420", L"BenQ V2420", L"24", 2011},
    {L"V2720", L"BenQ V2720", L"27", 2012},
    {L"VW2255H", L"BenQ VW2255H", L"21.5", 2011},
    {L"VZ2350HM", L"BenQ VZ2350HM", L"23", 2013},
    {L"E970SWN", L"AOC E970SWN", L"18.5", 2011},
    {L"E2070SWN", L"AOC E2070SWN", L"19.5", 2012},
    {L"E2270SWN", L"AOC E2270SWN", L"21.5", 2012},
    {L"E2250SWDA", L"AOC E2250SWDA", L"21.5", 2011},
    {L"E2260SWDA", L"AOC E2260SWDA", L"21.5", 2012},
    {L"E2460SD", L"AOC E2460SD", L"24", 2011},
    {L"E2470SWHE", L"AOC E2470SWHE", L"23.6", 2012},
    {L"I2269VW", L"AOC I2269VW", L"21.5", 2013},
    {L"I2369V", L"AOC I2369V", L"23", 2013},
    {L"I2270PWHU", L"AOC I2270PWHU", L"21.5", 2013},
    {L"I2476VWM", L"AOC I2476VWM", L"23.8", 2014},
    {L"I2490VXH", L"AOC I2490VXH", L"23.8", 2016},
    {L"I2481FXH", L"AOC I2481FXH", L"23.8", 2017},
    {L"I2781FH", L"AOC I2781FH", L"27", 2017},
    {L"20E1H", L"AOC 20E1H", L"19.5", 2019},
    {L"20E1Q", L"AOC 20E1Q", L"19.5", 2019},
    {L"22B1H", L"AOC 22B1H", L"21.5", 2017},
    {L"22B1HS", L"AOC 22B1HS", L"21.5", 2017},
    {L"22B2H", L"AOC 22B2H", L"21.5", 2018},
    {L"22B2HN", L"AOC 22B2HN", L"21.5", 2019},
    {L"22E1Q", L"AOC 22E1Q", L"21.5", 2019},
    {L"22V2Q", L"AOC 22V2Q", L"21.5", 2020},
    {L"24B1H", L"AOC 24B1H", L"23.6", 2017},
    {L"24B1XH", L"AOC 24B1XH", L"23.8", 2018},
    {L"24B2XH", L"AOC 24B2XH", L"23.8", 2019},
    {L"24B2XD", L"AOC 24B2XD", L"23.8", 2019},
    {L"24E1Q", L"AOC 24E1Q", L"23.8", 2019},
    {L"24G1", L"AOC 24G1", L"23.8", 2018},
    {L"24G2", L"AOC 24G2", L"23.8", 2019},
    {L"24G2U", L"AOC 24G2U", L"23.8", 2019},
    {L"24P1", L"AOC 24P1", L"23.8", 2018},
    {L"24P2Q", L"AOC 24P2Q", L"23.8", 2020},
    {L"24V2Q", L"AOC 24V2Q", L"23.8", 2020},
    {L"27B1H", L"AOC 27B1H", L"27", 2017},
    {L"27B2H", L"AOC 27B2H", L"27", 2019},
    {L"27E1H", L"AOC 27E1H", L"27", 2019},
    {L"27G2", L"AOC 27G2", L"27", 2019},
    {L"27G2U", L"AOC 27G2U", L"27", 2019},
    {L"27P1", L"AOC 27P1", L"27", 2018},
    {L"27V2Q", L"AOC 27V2Q", L"27", 2020},
    {L"Q27G2U", L"AOC Q27G2U", L"27", 2019},
    {L"Q27P1", L"AOC Q27P1", L"27", 2018},
    {L"Q32G3", L"AOC Q32G3", L"31.5", 2021},
    {L"U27B2", L"AOC U27B2", L"27", 2020},
    {L"U28P2", L"AOC U28P2", L"28", 2020},
    {L"AG241QX", L"AOC AG241QX", L"23.8", 2016},
    {L"AG271QX", L"AOC AG271QX", L"27", 2016},
    {L"C24G1", L"AOC C24G1", L"23.6", 2018},
    {L"C27G1", L"AOC C27G1", L"27", 2018},
    {L"C27G2", L"AOC C27G2", L"27", 2019},
    {L"CQ27G2", L"AOC CQ27G2", L"27", 2019},
    {L"193V5L", L"Philips 193V5L", L"18.5", 2012},
    {L"196V3L", L"Philips 196V3L", L"18.5", 2012},
    {L"197E3L", L"Philips 197E3L", L"18.5", 2012},
    {L"203V5L", L"Philips 203V5L", L"19.5", 2012},
    {L"206V6QSB6", L"Philips 206V6QSB6", L"19.5", 2015},
    {L"223V5L", L"Philips 223V5L", L"21.5", 2012},
    {L"223V5LHSB", L"Philips 223V5LHSB", L"21.5", 2012},
    {L"223V7QHSB", L"Philips 223V7QHSB", L"21.5", 2015},
    {L"221V8", L"Philips 221V8", L"21.5", 2017},
    {L"221V8L", L"Philips 221V8L", L"21.5", 2017},
    {L"222V8", L"Philips 222V8", L"21.5", 2017},
    {L"226V4L", L"Philips 226V4L", L"21.5", 2013},
    {L"227E6QSD", L"Philips 227E6QSD", L"21.5", 2015},
    {L"227E7QDSB", L"Philips 227E7QDSB", L"21.5", 2016},
    {L"241B7Q", L"Philips 241B7Q", L"23.8", 2016},
    {L"241E1D", L"Philips 241E1D", L"23.8", 2016},
    {L"241V8", L"Philips 241V8", L"23.8", 2017},
    {L"241V8L", L"Philips 241V8L", L"23.8", 2017},
    {L"242V8A", L"Philips 242V8A", L"23.8", 2018},
    {L"243V5Q", L"Philips 243V5Q", L"23.6", 2013},
    {L"243V7QDAB", L"Philips 243V7QDAB", L"23.8", 2015},
    {L"243V7QJAB", L"Philips 243V7QJAB", L"23.8", 2016},
    {L"246E7", L"Philips 246E7", L"23.8", 2016},
    {L"246E9", L"Philips 246E9", L"23.8", 2018},
    {L"247E6", L"Philips 247E6", L"23.6", 2015},
    {L"273V5L", L"Philips 273V5L", L"27", 2013},
    {L"273V7QDAB", L"Philips 273V7QDAB", L"27", 2015},
    {L"275V8LA", L"Philips 275V8LA", L"27", 2018},
    {L"276E7", L"Philips 276E7", L"27", 2016},
    {L"276E8", L"Philips 276E8", L"27", 2018},
    {L"278E1A", L"Philips 278E1A", L"27", 2019},
    {L"271V8", L"Philips 271V8", L"27", 2017},
    {L"272V8A", L"Philips 272V8A", L"27", 2018},
    {L"272B7", L"Philips 272B7", L"27", 2016},
    {L"241B1", L"Philips 241B1", L"23.8", 2018},
    {L"242B1", L"Philips 242B1", L"23.8", 2019},
    {L"243B1", L"Philips 243B1", L"23.8", 2019},
    {L"272B1", L"Philips 272B1", L"27", 2018},
    {L"242E1GSJ", L"Philips 242E1GSJ", L"23.6", 2018},
    {L"272E1GAJ", L"Philips 272E1GAJ", L"27", 2018},
    {L"LE1851W", L"HP LE1851W", L"18.5", 2009},
    {L"LA2205WG", L"HP LA2205WG", L"22", 2009},
    {L"V194", L"HP V194", L"18.5", 2013},
    {L"V196", L"HP V196", L"18.5", 2012},
    {L"V214A", L"HP V214A", L"20.7", 2015},
    {L"V221", L"HP V221", L"21.5", 2018},
    {L"V22", L"HP V22", L"21.5", 2020},
    {L"V24I", L"HP V24I", L"23.8", 2020},
    {L"V27I", L"HP V27I", L"27", 2020},
    {L"V241IB", L"HP V241IB", L"23.8", 2021},
    {L"E201", L"HP E201", L"20", 2014},
    {L"E221", L"HP E221", L"21.5", 2013},
    {L"E223", L"HP E223", L"21.5", 2016},
    {L"E231", L"HP E231", L"23", 2012},
    {L"E233", L"HP E233", L"23", 2012},
    {L"E241I", L"HP E241I", L"24", 2013},
    {L"E243", L"HP E243", L"23.8", 2016},
    {L"E243I", L"HP E243I", L"23.8", 2016},
    {L"E271I", L"HP E271I", L"27", 2013},
    {L"E273", L"HP E273", L"27", 2016},
    {L"E24", L"HP E24", L"23.8", 2019},
    {L"E24 G4", L"HP E24 G4", L"23.8", 2020},
    {L"E27 G4", L"HP E27 G4", L"27", 2020},
    {L"P201", L"HP P201", L"20", 2010},
    {L"P202", L"HP P202", L"20", 2011},
    {L"P221", L"HP P221", L"21.5", 2012},
    {L"P222VA", L"HP P222VA", L"21.5", 2016},
    {L"P224", L"HP P224", L"21.5", 2017},
    {L"P232", L"HP P232", L"23", 2017},
    {L"P22 G4", L"HP P22 G4", L"21.5", 2020},
    {L"P24 G4", L"HP P24 G4", L"23.8", 2020},
    {L"P27 G4", L"HP P27 G4", L"27", 2020},
    {L"M22F", L"HP M22F", L"21.5", 2019},
    {L"M24F", L"HP M24F", L"23.8", 2019},
    {L"M27F", L"HP M27F", L"27", 2019},
    {L"22F", L"HP 22F", L"21.5", 2018},
    {L"24F", L"HP 24F", L"23.8", 2018},
    {L"27F", L"HP 27F", L"27", 2018},
    {L"24MH", L"HP 24MH", L"23.8", 2018},
    {L"27Q", L"HP 27Q", L"27", 2018},
    {L"T2054P", L"Lenovo T2054P", L"19.5", 2012},
    {L"T2224D", L"Lenovo T2224D", L"21.5", 2014},
    {L"T2254P", L"Lenovo T2254P", L"22", 2012},
    {L"T2324", L"Lenovo T2324", L"23", 2013},
    {L"T2424P", L"Lenovo T2424P", L"24", 2014},
    {L"T2424PA", L"Lenovo T2424PA", L"24", 2014},
    {L"T22I-10", L"Lenovo T22I-10", L"21.5", 2017},
    {L"T24I-10", L"Lenovo T24I-10", L"23.8", 2017},
    {L"T24I-20", L"Lenovo T24I-20", L"23.8", 2019},
    {L"T27I-10", L"Lenovo T27I-10", L"27", 2017},
    {L"E2054", L"Lenovo E2054", L"19.5", 2012},
    {L"E22-20", L"Lenovo E22-20", L"21.5", 2019},
    {L"E24-10", L"Lenovo E24-10", L"23.8", 2018},
    {L"E24-20", L"Lenovo E24-20", L"23.8", 2019},
    {L"E24-28", L"Lenovo E24-28", L"23.8", 2020},
    {L"L22E-20", L"Lenovo L22E-20", L"21.5", 2019},
    {L"L24E-20", L"Lenovo L24E-20", L"23.8", 2019},
    {L"L24I-30", L"Lenovo L24I-30", L"23.8", 2020},
    {L"L27I-30", L"Lenovo L27I-30", L"27", 2020},
    {L"D19-10", L"Lenovo D19-10", L"18.5", 2018},
    {L"D22-10", L"Lenovo D22-10", L"21.5", 2018},
    {L"P24Q-10", L"Lenovo P24Q-10", L"23.8", 2018},
    {L"P27H-10", L"Lenovo P27H-10", L"27", 2018},
    {L"P27U-20", L"Lenovo P27U-20", L"27", 2019},
    {L"S24E-20", L"Lenovo S24E-20", L"23.8", 2019},
    {L"T32P-20", L"Lenovo T32P-20", L"31.5", 2019},
    {L"VA1912", L"ViewSonic VA1912", L"19", 2010},
    {L"VA1938", L"ViewSonic VA1938", L"19", 2010},
    {L"VA2046", L"ViewSonic VA2046", L"20", 2011},
    {L"VA2246M-LED", L"ViewSonic VA2246M-LED", L"21.5", 2011},
    {L"VA2259-SMH", L"ViewSonic VA2259-SMH", L"21.5", 2016},
    {L"VA2265", L"ViewSonic VA2265", L"21.5", 2013},
    {L"VA2349", L"ViewSonic VA2349", L"23", 2012},
    {L"VA2407H", L"ViewSonic VA2407H", L"23.6", 2013},
    {L"VA2418-SH", L"ViewSonic VA2418-SH", L"23.8", 2018},
    {L"VA2447-MH", L"ViewSonic VA2447-MH", L"23.8", 2018},
    {L"VA2452-SH", L"ViewSonic VA2452-SH", L"23.8", 2019},
    {L"VA2456-MHD", L"ViewSonic VA2456-MHD", L"23.8", 2019},
    {L"VA2459-SMH", L"ViewSonic VA2459-SMH", L"23.8", 2019},
    {L"VA2719-2K-SMHD", L"ViewSonic VA2719-2K-SMHD", L"27", 2019},
    {L"VA2719-SH", L"ViewSonic VA2719-SH", L"27", 2019},
    {L"VA2759-SMH", L"ViewSonic VA2759-SMH", L"27", 2018},
    {L"VX2252MH", L"ViewSonic VX2252MH", L"21.5", 2012},
    {L"VX2276-SMHD", L"ViewSonic VX2276-SMHD", L"21.5", 2014},
    {L"VX2457-MHD", L"ViewSonic VX2457-MHD", L"23.6", 2016},
    {L"VX2458-MHD", L"ViewSonic VX2458-MHD", L"23.6", 2017},
    {L"VX2476-SMHD", L"ViewSonic VX2476-SMHD", L"23.8", 2017},
    {L"VX2485-MHU", L"ViewSonic VX2485-MHU", L"23.8", 2018},
    {L"VX2718-PC-MHD", L"ViewSonic VX2718-PC-MHD", L"27", 2017},
    {L"VX2758-2KP-MHD", L"ViewSonic VX2758-2KP-MHD", L"27", 2018},
    {L"VP2468", L"ViewSonic VP2468", L"23.8", 2016},
    {L"VP2768", L"ViewSonic VP2768", L"27", 2016},
    {L"VG2438SM", L"ViewSonic VG2438SM", L"23.6", 2017},
    {L"VG2448", L"ViewSonic VG2448", L"24", 2017},
    {L"VG2455", L"ViewSonic VG2455", L"23.8", 2018},
    {L"VG2748", L"ViewSonic VG2748", L"27", 2017},
    {L"XG2402", L"ViewSonic XG2402", L"24", 2018},
    {L"XG2405", L"ViewSonic XG2405", L"24", 2019},
    {L"XG2431", L"ViewSonic XG2431", L"24", 2020},
    {L"XG2705", L"ViewSonic XG2705", L"27", 2019},
    {L"G241", L"MSI G241", L"23.8", 2018},
    {L"G24C", L"MSI G24C", L"23.6", 2018},
    {L"G27C", L"MSI G27C", L"27", 2018},
    {L"G271", L"MSI G271", L"27", 2019},
    {L"G2412", L"MSI G2412", L"23.8", 2020},
    {L"MAG241C", L"MSI MAG241C", L"23.6", 2018},
    {L"MAG271C", L"MSI MAG271C", L"27", 2018},
    {L"MAG274QRF", L"MSI MAG274QRF", L"27", 2019},
    {L"MP221", L"MSI MP221", L"21.5", 2019},
    {L"MP241", L"MSI MP241", L"23.8", 2019},
    {L"MP271", L"MSI MP271", L"27", 2019},
    {L"MP242", L"MSI MP242", L"23.8", 2020},
    {L"PRO MP221", L"MSI PRO MP221", L"21.5", 2019},
    {L"G24F", L"Gigabyte G24F", L"23.8", 2020},
    {L"G27F", L"Gigabyte G27F", L"27", 2019},
    {L"G27Q", L"Gigabyte G27Q", L"27", 2020},
    {L"M27Q", L"Gigabyte M27Q", L"27", 2020},
    {L"M32Q", L"Gigabyte M32Q", L"31.5", 2021},
    {L"E1980SD", L"iiyama E1980SD", L"19", 2009},
    {L"E2280HS", L"iiyama E2280HS", L"21.5", 2011},
    {L"X2283HSD", L"iiyama X2283HSD", L"21.5", 2012},
    {L"XU2292HS", L"iiyama XU2292HS", L"21.5", 2014},
    {L"XU2390HS", L"iiyama XU2390HS", L"23", 2013},
    {L"XUB2492HSU", L"iiyama XUB2492HSU", L"23.8", 2017},
    {L"XUB2792HSU", L"iiyama XUB2792HSU", L"27", 2018},
    {L"XUB2797HSU", L"iiyama XUB2797HSU", L"27", 2019},
    {L"B2483HS", L"iiyama B2483HS", L"24", 2014},
    {L"B2791HSU", L"iiyama B2791HSU", L"27", 2015},
    {L"B2481HS", L"iiyama B2481HS", L"24", 2015},
    {L"T2234MC", L"iiyama T2234MC", L"21.5", 2012},
    {L"GB2488HSU", L"iiyama GB2488HSU", L"24", 2017},
    {L"GB2730QSU", L"iiyama GB2730QSU", L"27", 2016},
    {L"GB2530HSU", L"iiyama GB2530HSU", L"24.5", 2017},
    {L"EV2316W", L"Eizo EV2316W", L"23", 2011},
    {L"EV2336W", L"Eizo EV2336W", L"23", 2012},
    {L"EV2455", L"Eizo EV2455", L"24.1", 2016},
    {L"EV2456", L"Eizo EV2456", L"24.1", 2017},
    {L"EV2760", L"Eizo EV2760", L"27", 2016},
    {L"S2243W", L"Eizo S2243W", L"22", 2009},
    {L"S2231W", L"Eizo S2231W", L"22", 2009},
    {L"S2433W", L"Eizo S2433W", L"24", 2009},
    {L"S2411W", L"Eizo S2411W", L"24", 2009},
    {L"B22W-7", L"Fujitsu B22W-7", L"22", 2012},
    {L"B22-8 TS PRO", L"Fujitsu B22-8 TS PRO", L"21.5", 2016},
    {L"B24-8 TS PRO", L"Fujitsu B24-8 TS PRO", L"23.8", 2016},
    {L"E22-8 TS PRO", L"Fujitsu E22-8 TS PRO", L"21.5", 2016},
    {L"E24-8 TS PRO", L"Fujitsu E24-8 TS PRO", L"23.8", 2016},
    {L"P24W-6", L"Fujitsu P24W-6", L"24", 2009},
    {L"EA223WM", L"NEC EA223WM", L"22", 2010},
    {L"EA224WMI", L"NEC EA224WMI", L"22", 2012},
    {L"EA234WMI", L"NEC EA234WMI", L"23", 2012},
    {L"EA244WMI", L"NEC EA244WMI", L"24", 2012},
    {L"EA275WMI", L"NEC EA275WMI", L"27", 2013},
    {L"E243WMI", L"NEC E243WMI", L"24", 2013},
    {L"A1316", L"Apple A1316", L"27", 2009},
    {L"A1407", L"Apple A1407", L"27", 2011},
    {L"A2525", L"Apple A2525", L"27", 2022},
    {L"A2090", L"Apple A2090", L"32", 2019},
    {L"MateView", L"Huawei MateView", L"28.2", 2021},
    {L"MateView GT", L"Huawei MateView GT", L"34", 2021},
    {L"AD80HW", L"Huawei AD80HW", L"23.8", 2020},
};
struct MonInfo { S name, diag; };
map<S, MonInfo> gMonMap;
vector<pair<S, MonInfo>> gMonList;                 // по убыванию длины ключа

bool monDbExec(const char* sql) {
    char* err = nullptr;
    int rc = sqlite3_exec(gmdb, sql, 0, 0, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}
void reloadMonitorCache() {
    gMonMap.clear();
    gMonList.clear();
    if (!gmdb) return;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(gmdb, "SELECT code_norm, name, diag FROM monitor_models ORDER BY length(code_norm) DESC", -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            const wchar_t* k = (const wchar_t*)sqlite3_column_text16(st, 0);
            const wchar_t* n = (const wchar_t*)sqlite3_column_text16(st, 1);
            const wchar_t* d = (const wchar_t*)sqlite3_column_text16(st, 2);
            if (k && n && *k && *n) {
                MonInfo mi{n, d ? d : L""};
                gMonMap[k] = mi;
                gMonList.emplace_back(k, mi);
            }
        }
        sqlite3_finalize(st);
    }
}
void importMonitorSeedIfPresent() {
    error_code ec;
    if (!gmdb || !fs::exists(MONSEED, ec)) return;
    wistringstream ss(decode(readFile(MONSEED)));
    S line;
    monDbExec("BEGIN IMMEDIATE");
    monDbExec("DELETE FROM monitor_models WHERE source='seed'");
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(gmdb, "INSERT OR REPLACE INTO monitor_models(code_norm, code, name, diag, year, source) VALUES(?1,?2,?3,?4,?5,'seed')", -1, &st, nullptr) == SQLITE_OK) {
        while (getline(ss, line)) {
            line = trim(line);
            if (line.empty() || line[0] == L'#') continue;
            wchar_t delim = line.find(L';') != S::npos ? L';' : (line.find(L'\t') != S::npos ? L'\t' : L',');
            vector<S> cols;
            size_t a = 0;
            while (true) {
                size_t b = line.find(delim, a);
                cols.push_back(trim(line.substr(a, b == S::npos ? S::npos : b - a)));
                if (b == S::npos) break;
                a = b + 1;
            }
            if (cols.size() < 2) continue;
            S l0 = lower(cols[0]);
            if (l0 == L"code" || l0 == L"model" || l0 == L"модель" || l0 == L"код") continue;
            S diag = cols.size() >= 3 ? cols[2] : L"";
            int yr = cols.size() >= 4 ? _wtoi(cols[3].c_str()) : 2009;
            wistringstream cs(cols[0]);
            S code;
            while (getline(cs, code, L'|')) {
                S kn = normKey(code);
                if (kn.empty() || cols[1].empty()) continue;
                sqlite3_bind_text16(st, 1, kn.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text16(st, 2, trim(code).c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text16(st, 3, cols[1].c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text16(st, 4, diag.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(st, 5, yr);
                sqlite3_step(st);
                sqlite3_reset(st);
            }
        }
        sqlite3_finalize(st);
    }
    monDbExec("COMMIT");
}
bool openMonitorDb() {
    if (sqlite3_open16(MONDBFILE, &gmdb) != SQLITE_OK) return false;
    sqlite3_busy_timeout(gmdb, 3000);
    if (!monDbExec("CREATE TABLE IF NOT EXISTS monitor_models ("
                   "code_norm TEXT PRIMARY KEY, "
                   "code TEXT NOT NULL DEFAULT '', "
                   "name TEXT NOT NULL DEFAULT '', "
                   "diag TEXT NOT NULL DEFAULT '', "
                   "year INTEGER NOT NULL DEFAULT 2009, "
                   "source TEXT NOT NULL DEFAULT 'builtin')")) return false;
    int ver = 0;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(gmdb, "PRAGMA user_version", -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) ver = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    if (ver < MON_DATA_VERSION) {
        monDbExec("BEGIN IMMEDIATE");
        bool ok = monDbExec("DELETE FROM monitor_models WHERE source='builtin'");
        sqlite3_stmt* ins = nullptr;
        if (ok && sqlite3_prepare_v2(gmdb, "INSERT OR IGNORE INTO monitor_models(code_norm, code, name, diag, year, source) VALUES(?1,?2,?3,?4,?5,'builtin')", -1, &ins, nullptr) == SQLITE_OK) {
            for (const auto& e : kBuiltinMonitors) {
                wistringstream cs(e.codes);
                S code;
                while (getline(cs, code, L'|')) {
                    S kn = normKey(code);
                    if (kn.empty()) continue;
                    sqlite3_bind_text16(ins, 1, kn.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text16(ins, 2, code.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text16(ins, 3, e.name, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text16(ins, 4, e.diag, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int(ins, 5, e.year);
                    if (sqlite3_step(ins) != SQLITE_DONE) ok = false;
                    sqlite3_reset(ins);
                }
            }
            sqlite3_finalize(ins);
        } else ok = false;
        if (ok) monDbExec(("PRAGMA user_version=" + to_string(MON_DATA_VERSION)).c_str());
        monDbExec(ok ? "COMMIT" : "ROLLBACK");
    }
    importMonitorSeedIfPresent();
    reloadMonitorCache();
    return true;
}
bool lookupMonitor(const S& raw, MonInfo& out) {
    S key = normKey(raw);
    if (key.empty()) return false;
    auto it = gMonMap.find(key);
    if (it != gMonMap.end()) { out = it->second; return true; }
    for (const auto& kv : gMonList)
        if (kv.first.size() >= 5 && key.find(kv.first) != S::npos) { out = kv.second; return true; }
    return false;
}

// ---------- база данных ПК (SQLite) ----------
bool dbExec(const char* sql) {
    char* err = nullptr;
    int rc = sqlite3_exec(gdb, sql, 0, 0, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}
static bool isUserField(int f) { return f == F_DEPT || f == F_FIO || f == F_POS || f == F_LOC || f == F_PHONE; }
static const int USERF[5] = {F_DEPT, F_FIO, F_POS, F_LOC, F_PHONE};

bool openDb() {
    error_code ec;
    if (!fs::exists(DBFILE, ec) && fs::exists(L"pcbase.db", ec))
        fs::rename(L"pcbase.db", DBFILE, ec);
    if (sqlite3_open16(DBFILE, &gdb) != SQLITE_OK) return false;
    sqlite3_busy_timeout(gdb, 3000);
    {
        string u8 = toUtf8(fs::absolute(fs::path(USERDBFILE)).wstring());
        sqlite3_stmt* at = nullptr;
        if (sqlite3_prepare_v2(gdb, "ATTACH DATABASE ?1 AS u", -1, &at, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(at, 1, u8.c_str(), -1, SQLITE_TRANSIENT);
        int rc = sqlite3_step(at);
        sqlite3_finalize(at);
        if (rc != SQLITE_DONE) return false;
    }
    string sql = "CREATE TABLE IF NOT EXISTS pc (";
    bool firstCol = true;
    for (int i = 0; i < NF; i++) {
        if (isUserField(i)) continue;
        if (!firstCol) sql += ", ";
        firstCol = false;
        sql += COLN[i];
        sql += " TEXT NOT NULL DEFAULT ''";
        if (i == F_NAME) sql += " PRIMARY KEY COLLATE NOCASE";
    }
    sql += ")";
    if (!dbExec(sql.c_str())) return false;
    if (!dbExec("CREATE TABLE IF NOT EXISTS u.pc_user (pc_name TEXT PRIMARY KEY COLLATE NOCASE, "
                "dept TEXT NOT NULL DEFAULT '', fio TEXT NOT NULL DEFAULT '', pos TEXT NOT NULL DEFAULT '', "
                "loc TEXT NOT NULL DEFAULT '', phone TEXT NOT NULL DEFAULT '')")) return false;

    set<string> have;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(gdb, "PRAGMA table_info(pc)", -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) { const unsigned char* n = sqlite3_column_text(st, 1); if (n) have.insert((const char*)n); }
        sqlite3_finalize(st);
    }
    for (int i = 0; i < NF; i++)
        if (!isUserField(i) && !have.count(COLN[i])) dbExec((string("ALTER TABLE pc ADD COLUMN ") + COLN[i] + " TEXT NOT NULL DEFAULT ''").c_str());

    bool oldUserCols = false;
    for (int f : USERF) if (have.count(COLN[f])) oldUserCols = true;
    if (oldUserCols) {
        string ins = "INSERT OR IGNORE INTO u.pc_user (pc_name", sel = " SELECT name";
        for (int f : USERF) {
            ins += string(", ") + COLN[f];
            sel += have.count(COLN[f]) ? string(", ") + COLN[f] : string(", ''");
        }
        ins += ")";
        sel += " FROM pc";
        if (dbExec("BEGIN IMMEDIATE")) {
            bool ok = dbExec((ins + sel).c_str());
            dbExec(ok ? "COMMIT" : "ROLLBACK");
            if (ok)
                for (int f : USERF)
                    if (have.count(COLN[f])) dbExec((string("ALTER TABLE pc DROP COLUMN ") + COLN[f]).c_str());
        }
    }
    return true;
}
void loadDb() {
    db.clear();
    if (!gdb) return;
    string sql = "SELECT ";
    for (int i = 0; i < NF; i++) {
        sql += isUserField(i) ? string("u.pc_user.") + COLN[i] : string("pc.") + COLN[i];
        sql += (i + 1 < NF) ? ", " : " ";
    }
    sql += "FROM pc LEFT JOIN u.pc_user ON u.pc_user.pc_name = pc.name ORDER BY pc.name COLLATE NOCASE";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(gdb, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return;
    while (sqlite3_step(st) == SQLITE_ROW) {
        Pc p(NF);
        for (int i = 0; i < NF; i++) {
            const wchar_t* t = (const wchar_t*)sqlite3_column_text16(st, i);
            if (t) p[i] = t;
        }
        db.push_back(p);
    }
    sqlite3_finalize(st);
}
bool saveDb() {
    if (!gdb) return false;
    bool began = dbExec("BEGIN IMMEDIATE");
    bool ok = began && dbExec("DELETE FROM pc") && dbExec("DELETE FROM u.pc_user");
    string sqlPc = "INSERT OR REPLACE INTO pc (", phPc;
    bool firstCol = true;
    for (int i = 0; i < NF; i++) {
        if (isUserField(i)) continue;
        if (!firstCol) { sqlPc += ", "; phPc += ","; }
        firstCol = false;
        sqlPc += COLN[i];
        phPc += "?";
    }
    sqlPc += ") VALUES (" + phPc + ")";
    sqlite3_stmt* stPc = nullptr;
    sqlite3_stmt* stUser = nullptr;
    if (ok && sqlite3_prepare_v2(gdb, sqlPc.c_str(), -1, &stPc, nullptr) != SQLITE_OK) ok = false;
    if (ok && sqlite3_prepare_v2(gdb, "INSERT OR REPLACE INTO u.pc_user (pc_name, dept, fio, pos, loc, phone) VALUES (?,?,?,?,?,?)",
                                 -1, &stUser, nullptr) != SQLITE_OK) ok = false;
    for (size_t r = 0; ok && r < db.size(); r++) {
        int k = 1;
        for (int i = 0; i < NF; i++)
            if (!isUserField(i)) sqlite3_bind_text16(stPc, k++, db[r][i].c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stPc) != SQLITE_DONE) ok = false;
        sqlite3_reset(stPc);
        sqlite3_bind_text16(stUser, 1, db[r][F_NAME].c_str(), -1, SQLITE_TRANSIENT);
        for (int u = 0; u < 5; u++) sqlite3_bind_text16(stUser, u + 2, db[r][USERF[u]].c_str(), -1, SQLITE_TRANSIENT);
        if (ok && sqlite3_step(stUser) != SQLITE_DONE) ok = false;
        sqlite3_reset(stUser);
    }
    if (stPc) sqlite3_finalize(stPc);
    if (stUser) sqlite3_finalize(stUser);
    if (ok) ok = dbExec("COMMIT");
    if (!ok) {
        S why = (const wchar_t*)sqlite3_errmsg16(gdb);
        if (began) dbExec("ROLLBACK");
        MessageBoxW(GetActiveWindow(), (L"Не удалось сохранить базы pcbase.sqlite3 и users.sqlite3: " + why +
                    L"\n\nИзменения не записаны. Проверьте права на папку и не открыта ли база другой программой.").c_str(),
                    L"pcbase", MB_ICONERROR);
    }
    return ok;
}

// ---- перенос старой текстовой базы pcbase.tsv ----
void loadTsv(const fs::path& path, vector<Pc>& out) {
    wistringstream ss(decode(readFile(path))); S l;
    while (getline(ss, l)) {
        if (!l.empty() && l.back() == L'\r') l.pop_back();
        if (l.empty() || l[0] == L'#') continue;
        Pc p; size_t a = 0;
        while (true) {
            size_t b = l.find(L'\t', a);
            p.push_back(l.substr(a, b == S::npos ? S::npos : b - a));
            if (b == S::npos) break;
            a = b + 1;
        }
        p.resize(14);
        Pc n(NF);
        n[F_NAME] = p[0]; n[F_FIO] = p[1]; n[F_INV] = p[2]; n[F_LOC] = p[3]; n[F_IP] = p[4];
        n[F_OS] = p[5]; n[F_CPU] = p[6]; n[F_MB] = p[7]; n[F_GPU] = p[9]; n[F_DISKMODEL] = p[10];
        n[F_DATE] = p[11]; n[F_FILE] = p[12]; n[F_PING] = p[13];
        out.push_back(n);
    }
}
void migrateOldTsv() {
    error_code ec;
    if (!db.empty() || !fs::exists(OLD_TSV, ec)) return;
    vector<Pc> old;
    loadTsv(OLD_TSV, old);
    if (old.empty()) return;
    db = old;
    if (saveDb()) fs::rename(OLD_TSV, fs::path(OLD_TSV).wstring() + L".bak", ec);
}
int findByName(const S& n) {
    S ln = lower(trim(n));
    while (!ln.empty() && ln[0] == L'\\') ln.erase(0, 1);
    for (size_t i = 0; i < db.size(); i++) {
        S cur = lower(trim(db[i][F_NAME]));
        while (!cur.empty() && cur[0] == L'\\') cur.erase(0, 1);
        if (cur == ln) return (int)i;
    }
    return -1;
}
void sortDbByName() {
    sort(db.begin(), db.end(), [](const Pc& a, const Pc& b) { return lower(a[F_NAME]) < lower(b[F_NAME]); });
}

// ---------- разбор репорта AIDA64 ----------
S fileDate(const fs::path& p) {
    struct _stat64 st;
    if (_wstat64(p.c_str(), &st) != 0) return L"";
    tm* tmv = localtime(&st.st_mtime);
    if (!tmv) return L"";
    wchar_t buf[32];
    wcsftime(buf, 32, L"%Y-%m-%d %H:%M", tmv);
    return buf;
}
void splitParen(const S& v, S& name, S& det) {
    size_t p = v.rfind(L'(');
    if (!v.empty() && v.back() == L')' && p != S::npos) {
        name = trim(v.substr(0, p));
        det = v.substr(p + 1, v.size() - p - 2);
    } else { name = v; det.clear(); }
}
S stripParentheses(const S& v) {
    S r;
    int depth = 0;
    for (wchar_t c : v) {
        if (c == L'(') { depth++; continue; }
        if (c == L')') { if (depth > 0) depth--; continue; }
        if (depth == 0) r += c;
    }
    return clean(r);
}
S extractRamSpeedMhz(const S& raw) {
    S mainPart = stripParentheses(raw);
    if (mainPart.empty()) return L"";
    static const regex rx(R"((?:DDR\d*[- ]?|PC\d*[- ]?)?\b(\d{3,4})\b)", regex_constants::icase);
    string u = toUtf8(mainPart);
    smatch m;
    string::const_iterator it = u.cbegin();
    while (regex_search(it, u.cend(), m, rx)) {
        S num = decode(m[1].str());
        int v = _wtoi(num.c_str());
        if (v >= 400 && v <= 9000) return num + L" МГц";
        it = m.suffix().first;
    }
    return L"";
}
vector<S> splitBy(const S& v, wchar_t ch) {
    vector<S> r; wistringstream ss(v); S x;
    while (getline(ss, x, ch)) r.push_back(trim(x));
    return r;
}
vector<S> splitGaps(const S& v) {
    vector<S> r; S cur; size_t i = 0;
    while (i < v.size()) {
        if (v[i] == L' ' && i + 1 < v.size() && v[i + 1] == L' ') {
            if (!cur.empty()) r.push_back(cur);
            cur.clear();
            while (i < v.size() && v[i] == L' ') i++;
        } else cur += v[i++];
    }
    if (!trim(cur).empty()) r.push_back(trim(cur));
    return r;
}
bool has(const S& hay, const wchar_t* needle) { return lower(hay).find(lower(needle)) != S::npos; }
S joinList(const vector<S>& v) {
    S r;
    for (auto& x : v) if (!x.empty()) r += (r.empty() ? L"" : L"; ") + x;
    return r;
}
S joinUniqueList(const vector<S>& v) {
    S r;
    for (auto& x : v) {
        S t = trim(x);
        if (t.empty()) continue;
        bool dup = false;
        for (auto& prev : splitBy(r, L';')) if (lower(prev) == lower(t)) { dup = true; break; }
        if (!dup) r += (r.empty() ? L"" : L"; ") + t;
    }
    return r;
}
S ramGb(const S& v) {
    double n = wcstod(v.c_str(), nullptr);
    if (has(v, L"МБ") || has(v, L"MB")) return to_wstring((long)((n + 512) / 1024)) + L" ГБ";
    return v;
}
void collectDdrTokens(const S& text, vector<S>& out) {
    S lo = lower(text);
    for (size_t i = 0; i < lo.size(); i++) {
        size_t start = S::npos;
        if (lo.compare(i, 5, L"lpddr") == 0) start = i;
        else if (lo.compare(i, 3, L"ddr") == 0 && (i == 0 || !iswalnum(lo[i - 1]))) start = i;
        if (start == S::npos) continue;
        size_t j = start + (lo.compare(start, 5, L"lpddr") == 0 ? 5 : 3);
        while (j < lo.size() && iswalnum(lo[j])) j++;
        S tok = upper(text.substr(start, j - start));
        if (tok.size() > 3 && find(out.begin(), out.end(), tok) == out.end())
            out.push_back(tok);
        i = j > start ? j - 1 : start;
    }
}
S diskIface(const S& part) {
    if (has(part, L"nvme") || has(part, L"pci")) return L"M.2 (NVMe)";
    if (has(part, L"sata")) return L"SATA";
    return part;
}
S ataIface(const S& v) {
    if (has(v, L"nvme")) return L"M.2 (NVMe)";
    if (has(v, L"sata")) return L"SATA";
    if (has(v, L"pata") || has(v, L"ide") || has(v, L"ata/atapi")) return L"IDE";
    return v;
}
S guessIface(const S& model) {
    S m = lower(model);
    auto in = [&](const wchar_t* k) { return m.find(k) != S::npos; };
    if (in(L"nvme")) return L"M.2 (NVMe)";
    size_t p = m.find(L"wds");
    if (p != S::npos) {
        size_t i = p + 3, d = i;
        while (i < m.size() && iswdigit(m[i])) i++;
        if (i > d && i + 4 < m.size() && (m[i] == L'g' || m[i] == L't') && iswdigit(m[i + 1]) &&
            iswalpha(m[i + 2]) && iswdigit(m[i + 3]) && iswalpha(m[i + 4])) {
            wchar_t l = m[i + 4];
            if (l == L'a') return L"SATA";
            if (l == L'b') return L"M.2 (SATA)";
            if (l >= L'c' && l <= L'e') return L"M.2 (NVMe)";
        }
    }
    for (size_t k = 0; k + 4 < m.size(); k++)
        if (m[k] == L's' && m[k + 1] == L'n' && iswdigit(m[k + 2]) && iswdigit(m[k + 3]) && iswdigit(m[k + 4]) &&
            (k == 0 || !iswalpha(m[k - 1]))) return L"M.2 (NVMe)";
    static const wchar_t* nv[] = {L"ssd 970", L"ssd 980", L"ssd 990", L"mzvl", L"mzvp", L"mzvk", L"mzql", L"pm9", L"pm8",
        L"snv", L"sa2000", L"kc2000", L"kc3000", L"sfyr", L"ssdpe", L"660p", L"670p", L"760p", L"sx8", L"gammix",
        L"ssd8", L"kxg", L"kbg", L"bg4", L"bg5", L"hfs", L"firecuda 5", L"p5 plus"};
    for (auto k : nv) if (in(k)) return L"M.2 (NVMe)";
    return L"";
}
S resolveIface(const S& fromSummary, const S& model, const map<S, S>& ata, const vector<S>& aspiNvme) {
    if (!fromSummary.empty()) return fromSummary;
    S nm = normKey(model);
    for (auto& kv : ata)
        if (kv.first == nm || (kv.first.size() > 4 && nm.size() > 4 && (kv.first.find(nm) != S::npos || nm.find(kv.first) != S::npos)))
            return kv.second;
    for (auto& a : aspiNvme) if (a.size() > 3 && nm.find(a) == 0) return L"M.2 (NVMe)";
    return guessIface(model);
}

static S classifyHddOrSsd(const S& text) {
    S lo = lower(text);
    if (lo.empty()) return L"";
    if (lo.find(L"ssd") != S::npos || lo.find(L"nvme") != S::npos ||
        lo.find(L"solid state") != S::npos || lo.find(L"твердотельн") != S::npos ||
        lo.find(L"non-rotational") != S::npos || lo.find(L"0 rpm") != S::npos)
        return L"SSD";
    if (lo.find(L"hdd") != S::npos || lo.find(L"hard disk") != S::npos ||
        lo.find(L"жесткий диск") != S::npos || lo.find(L"жёсткий диск") != S::npos ||
        lo.find(L"rpm") != S::npos || lo.find(L"об/мин") != S::npos ||
        lo.find(L"5400") != S::npos || lo.find(L"7200") != S::npos ||
        lo.find(L"10000") != S::npos || lo.find(L"15000") != S::npos ||
        lo.find(L"barracuda") != S::npos || lo.find(L"caviar") != S::npos ||
        lo.find(L"wd red") != S::npos || lo.find(L"wd blue") != S::npos ||
        lo.find(L"wd black") != S::npos || lo.find(L"wd purple") != S::npos ||
        lo.find(L"ultrastar") != S::npos || lo.find(L"deskstar") != S::npos ||
        lo.find(L"spinpoint") != S::npos || lo.find(L"constellation") != S::npos ||
        lo.find(L"exos") != S::npos || lo.find(L"ironwolf") != S::npos ||
        lo.find(L"skyhawk") != S::npos)
        return L"HDD";
    return L"";
}

S fallbackSocketFromCpu(const S& cpuIn) {
    S c = lower(cpuIn);
    auto mobile = [&](size_t pos) {
        size_t i = pos;
        while (i < c.size() && (iswdigit(c[i]) || c[i] == L'-')) i++;
        if (i < c.size() && wcschr(L"uyhpgc", c[i]) != nullptr) return true;
        return false;
    };
    for (auto k : {L"i3-", L"i5-", L"i7-", L"i9-"}) {
        size_t p = c.find(k);
        if (p == S::npos) continue;
        if (mobile(p + 3)) return L"BGA";
        S dg;
        for (size_t i = p + 3; i < c.size() && iswdigit(c[i]); i++) dg += c[i];
        int gen = dg.size() == 4 ? dg[0] - L'0' : dg.size() == 5 ? (dg[0] - L'0') * 10 + (dg[1] - L'0') : 0;
        if (gen == 2 || gen == 3) return L"LGA1155";
        if (gen == 4 || gen == 5) return L"LGA1150";
        if (gen >= 6 && gen <= 9) return L"LGA1151";
        if (gen == 10 || gen == 11) return L"LGA1200";
        if (gen >= 12 && gen <= 14) return L"LGA1700";
    }
    return L"";
}
S osVersionBuild(const S& full, const S& productHint = L"") {
    size_t n = full.size();
    S build, before;
    for (size_t i = 0; i < n && build.empty(); i++) {
        if (!iswdigit(full[i]) || (i > 0 && (iswdigit(full[i - 1]) || full[i - 1] == L'.'))) continue;
        size_t p = i;
        vector<S> g;
        while (g.size() < 4) {
            size_t st = p;
            while (p < n && iswdigit(full[p])) p++;
            if (p == st) break;
            g.push_back(full.substr(st, p - st));
            if (g.size() < 4) { if (p < n && full[p] == L'.') p++; else break; }
        }
        if (g.size() == 4) { build = g[2] + L"." + g[3]; before = trim(full.substr(0, i)); }
    }
    if (build.empty()) return L"";
    S ver;
    for (size_t i = 0; i + 3 < n && ver.empty(); i++)
        if (iswdigit(full[i]) && iswdigit(full[i + 1]) && towlower(full[i + 2]) == L'h' && iswdigit(full[i + 3]) &&
            (i == 0 || !iswalnum(full[i - 1])) && (i + 4 == n || !iswalnum(full[i + 4])))
            ver = full.substr(i, 4);
    for (auto& c : ver) c = towupper(c);
    S name = before.empty() ? trim(productHint) : before;
    if (lower(name).rfind(L"microsoft ", 0) == 0) name = trim(name.substr(10));
    S product;
    auto toks = splitBy(name, L' ');
    if (!toks.empty() && lower(toks[0]) == L"windows") {
        product = toks[0];
        for (size_t k = 1; k < toks.size(); k++) {
            S l = lower(toks[k]);
            bool num = !l.empty() && all_of(l.begin(), l.end(), [](wchar_t c) { return iswdigit(c) || c == L'.'; });
            if (num || l == L"server" || l == L"r2" || l == L"vista" || l == L"xp") product += L" " + toks[k]; else break;
        }
    } else product = name;
    return trim(product + (ver.empty() ? L"" : L" " + ver) + L" " + build);
}
struct Mon { S model, name, diag, sn; };

// ---------- база моделей HDD/SSD: hddssd.sqlite3 ----------
struct DrvRec {
    string vendor, model, type, iface, source;
    int prio = 0;
    bool trunc = false;
};
struct DrvPat { string family, regex, type; };
struct DrvCompiledPat {
    regex rx;
    string type;
};

static string drvTrim(const string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}
static string drvLowerAscii(string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return s;
}
static string drvNorm(const string& s) {
    string r;
    r.reserve(s.size());
    for (unsigned char c : s) {
        if (c >= 'A' && c <= 'Z') r += (char)(c + 32);
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) r += (char)c;
    }
    return r;
}
static bool drvIsDigit(char c) { return c >= '0' && c <= '9'; }
static bool drvAllDigits(const string& w) {
    if (w.empty()) return false;
    for (char c : w) if (!drvIsDigit(c)) return false;
    return true;
}
static bool drvIsCapacityWord(const string& w) {
    size_t i = 0;
    while (i < w.size() && drvIsDigit(w[i])) i++;
    if (i == 0) return false;
    if (i < w.size() && w[i] == '.') {
        size_t j = i + 1;
        while (j < w.size() && drvIsDigit(w[j])) j++;
        if (j > i + 1) i = j;
    }
    string u = drvLowerAscii(w.substr(i));
    return u == "gb" || u == "tb" || u == "mb" || u == "g" || u == "t";
}
static vector<string> drvWords(const string& s) {
    vector<string> w;
    string cur;
    for (char c : s) {
        if (c == ' ' || c == '_' || c == '\t' || c == ',') { if (!cur.empty()) { w.push_back(cur); cur.clear(); } }
        else cur += c;
    }
    if (!cur.empty()) w.push_back(cur);
    return w;
}
static string drvStripCapacity(const string& s) {
    auto ws = drvWords(s);
    vector<string> out;
    for (size_t i = 0; i < ws.size(); i++) {
        string l = drvLowerAscii(ws[i]);
        if ((l == "ssd" || l == "hdd" || l == "nvme") && out.empty()) continue;
        if (drvIsCapacityWord(ws[i])) continue;
        if (i + 1 < ws.size() && drvAllDigits(ws[i])) {
            string nl = drvLowerAscii(ws[i + 1]);
            if (nl == "gb" || nl == "tb" || nl == "mb") { i++; continue; }
        }
        out.push_back(ws[i]);
    }
    string r;
    for (auto& x : out) r += (r.empty() ? "" : " ") + x;
    return r;
}
static string drvBaseKey(const string& s) {
    size_t p = s.find_first_of("- ");
    string head = (p == string::npos) ? string() : s.substr(0, p);
    string k = drvNorm(head);
    if (k.size() < 6) return "";
    size_t d = 0;
    for (char c : k) if (drvIsDigit(c)) d++;
    if (d < 2 || d == k.size()) return "";
    return k;
}

static const char* kDrvVendors[] = {
    "samsung", "western digital", "wdc", "seagate", "kingston", "crucial",
    "intel", "sandisk", "adata", "transcend", "toshiba", "hgst", "hitachi",
    "corsair", "plextor", "ocz", "micron", "sk hynix", "hynix", "liteon",
    "lite-on", "patriot", "pny", "apacer", "silicon power", "team", "teamgroup",
    "netac", "hikvision", "kingspec", "maxtor", "fujitsu", "quantum", "ibm",
    "solidigm", "kioxia", "phison", "realtek", "marvell", "apple", "dell",
    "hp", "lenovo", "asus", "gigabyte", "msi", "biostar", "zotac", "deepcool",
    "xpg", "lexar", "mushkin", "g.skill", "ocz-vertex", "sandisk-sd"
};
static bool drvMatchVendor(const string& l, const char* v) {
    size_t n = strlen(v);
    if (l.size() < n || l.compare(0, n, v) != 0) return false;
    return l.size() == n || l[n] == ' ' || l[n] == '-';
}
static void drvSplitVendor(const string& raw, string& vendor, string& model) {
    string s = drvTrim(raw);
    string l = drvLowerAscii(s);
    for (const char* v : kDrvVendors) {
        if (drvMatchVendor(l, v)) {
            vendor = s.substr(0, strlen(v));
            model = drvTrim(s.substr(strlen(v)));
            if (!model.empty() && model[0] == '-') model = drvTrim(model.substr(1));
            return;
        }
    }
    vendor.clear();
    model = s;
}
static string drvClassifyFamily(const string& family, const vector<pair<string, char>>& presets) {
    string l = drvLowerAscii(family);
    for (const auto& p : presets) if (l.find(p.first) != string::npos) return p.second == 'S' ? "SSD" : "HDD";
    if (l.find("ssd") != string::npos || l.find("nvme") != string::npos ||
        l.find("solid state") != string::npos || l.find("flash") != string::npos) return "SSD";
    if (l.find("rpm") != string::npos || l.find("hdd") != string::npos ||
        l.find("barracuda") != string::npos || l.find("caviar") != string::npos ||
        l.find("ultrastar") != string::npos || l.find("deskstar") != string::npos ||
        l.find("spinpoint") != string::npos || l.find("constellation") != string::npos ||
        l.find("exos") != string::npos || l.find("ironwolf") != string::npos ||
        l.find("skyhawk") != string::npos || l.find("wd red") != string::npos ||
        l.find("wd blue") != string::npos || l.find("wd black") != string::npos ||
        l.find("wd purple") != string::npos || l.find("wd gold") != string::npos) return "HDD";
    return "";
}
static string drvUnescapeRegex(const string& s) {
    string r;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\\' && i + 1 < s.size()) { r += s[++i]; }
        else r += s[i];
    }
    return r;
}
static bool drvRegexToPrefix(const string& re, string& prefix, bool& anchoredStart) {
    anchoredStart = false;
    string s = re;
    if (!s.empty() && s[0] == '^') { anchoredStart = true; s.erase(0, 1); }
    string lit;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            if (n == 'd' || n == 'D' || n == 'w' || n == 'W' || n == 's' || n == 'S' || n == 'b' || n == 'B') break;
            lit += n;
        } else if (c == '[' || c == '(' || c == '.' || c == '*' || c == '+' || c == '?' || c == '{' || c == '|' || c == '$' || c == '^') {
            break;
        } else {
            lit += c;
        }
    }
    string k = drvNorm(lit);
    if (k.size() >= 5 && (anchoredStart || k.size() >= 7)) { prefix = k; return true; }
    return false;
}
static void drvParseSmartDrivedb(const string& text, const vector<pair<string, char>>& presets,
                                 vector<DrvRec>& recs, vector<DrvPat>& pats) {
    string clean;
    clean.reserve(text.size());
    bool inStr = false, inLineComment = false;
    for (size_t i = 0; i < text.size(); i++) {
        char c = text[i];
        if (inLineComment) { if (c == '\n') { inLineComment = false; clean += '\n'; } continue; }
        if (inStr) {
            clean += c;
            if (c == '\\' && i + 1 < text.size()) clean += text[++i];
            else if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; clean += c; continue; }
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') { inLineComment = true; i++; continue; }
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            i += 2;
            while (i + 1 < text.size() && !(text[i] == '*' && text[i + 1] == '/')) i++;
            i++;
            continue;
        }
        clean += c;
    }

    auto readStr = [&](size_t& pos) -> string {
        while (pos < clean.size() && clean[pos] != '"') pos++;
        if (pos >= clean.size()) return "";
        pos++;
        string r;
        while (pos < clean.size() && clean[pos] != '"') {
            if (clean[pos] == '\\' && pos + 1 < clean.size()) { r += clean[pos]; r += clean[++pos]; }
            else r += clean[pos];
            pos++;
        }
        if (pos < clean.size()) pos++;
        return r;
    };

    size_t pos = 0;
    while ((pos = clean.find('{', pos)) != string::npos) {
        int depth = 0;
        size_t end = pos;
        for (; end < clean.size(); end++) {
            if (clean[end] == '{') depth++;
            else if (clean[end] == '}') { if (--depth == 0) break; }
        }
        if (end >= clean.size()) break;
        pos = end + 1;

        size_t p = 0;
        string fam = drvUnescapeRegex(readStr(p));
        string re1 = drvUnescapeRegex(readStr(p));
        string re2 = drvUnescapeRegex(readStr(p));
        if (fam.empty() || re1.empty()) continue;

        string t = drvClassifyFamily(fam, presets);
        if (t.empty()) continue;

        pats.push_back({fam, re1, t});
        if (!re2.empty()) pats.push_back({fam, re2, t});

        string pref; bool anc = false;
        if (drvRegexToPrefix(re1, pref, anc)) {
            string v, m;
            drvSplitVendor(fam, v, m);
            recs.push_back({v, pref, t, "", "drivedb.h", 15, true});
        }
    }
}
static void drvParseLinuxHwList(const string& text, const string& type, const string& iface, const string& source, vector<DrvRec>& out) {
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        string line = drvTrim(text.substr(pos, nl == string::npos ? string::npos : nl - pos));
        pos = (nl == string::npos) ? text.size() : nl + 1;
        if (line.empty() || line[0] == '#') continue;
        size_t p = 0;
        while (p < line.size() && (unsigned char)line[p] > ' ') p++;
        string raw = drvTrim(line.substr(p));
        if (raw.empty()) continue;
        bool trunc = false;
        if (!raw.empty() && raw.back() == '*') { trunc = true; raw.pop_back(); raw = drvTrim(raw); }
        if (raw.empty()) continue;
        string v, m;
        drvSplitVendor(raw, v, m);
        string model = m.empty() ? raw : m;
        out.push_back({v, model, type, iface, source, (type == "SSD" && iface == "NVMe") ? 20 : 10, trunc});
    }
}

struct DrvCache {
    unordered_map<string, pair<char, int>> exact;
    unordered_map<string, pair<char, int>> base;
    vector<tuple<string, char, int>> prefixes;
    vector<DrvCompiledPat> compiledPatterns;
};
static DrvCache gDrv;
static mutex gDrvMtx;
static sqlite3* gDrvDb = nullptr;

static void drvPut(unordered_map<string, pair<char, int>>& m, const string& key, char t, int prio) {
    if (key.empty()) return;
    auto it = m.find(key);
    if (it == m.end()) m[key] = {t, prio};
    else if (prio > it->second.second) m[key] = {t, prio};
}
static void drvPutBase(unordered_map<string, pair<char, int>>& m, const string& key, char t, int prio) {
    if (key.empty()) return;
    auto it = m.find(key);
    if (it == m.end()) m[key] = {t, prio};
    else if (it->second.first != t) {
        if (prio > it->second.second) it->second = {t, prio};
        else if (prio == it->second.second) it->second.first = '?';
    }
}
static const char* drvTypeName(char t) { return t == 'S' ? "SSD" : (t == 'H' ? "HDD" : ""); }

static void drvCacheLoad(sqlite3* db) {
    DrvCache c;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT key_norm, vendor, model, type, prio, is_prefix FROM drive_model", -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            auto txt = [&](int col) -> string {
                const unsigned char* p = sqlite3_column_text(st, col);
                return p ? (const char*)p : "";
            };
            string key = txt(0), vendor = txt(1), model = txt(2), type = drvLowerAscii(txt(3));
            int prio = sqlite3_column_int(st, 4);
            bool trunc = sqlite3_column_int(st, 5) != 0;
            char t = (type == "ssd") ? 'S' : 'H';
            if (trunc) {
                if (key.size() >= 6) c.prefixes.emplace_back(key, t, prio);
                continue;
            }
            string nocap = drvNorm(drvStripCapacity(model));
            drvPut(c.exact, key, t, prio);
            drvPut(c.exact, nocap, t, prio);
            string vk = drvNorm(vendor);
            if (!vk.empty()) { drvPut(c.exact, vk + key, t, prio); drvPut(c.exact, vk + nocap, t, prio); }
            for (const string& cand : {model, drvStripCapacity(model)}) {
                string bk = drvBaseKey(cand);
                if (!bk.empty()) drvPutBase(c.base, bk, t, prio);
            }
        }
        sqlite3_finalize(st);
    }
    sort(c.prefixes.begin(), c.prefixes.end(), [](const auto& a, const auto& b) {
        if (get<0>(a).size() != get<0>(b).size()) return get<0>(a).size() > get<0>(b).size();
        return get<2>(a) > get<2>(b);
    });
    if (sqlite3_prepare_v2(db, "SELECT family, regex, type FROM drive_pattern", -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            auto txt = [&](int col) -> string {
                const unsigned char* p = sqlite3_column_text(st, col);
                return p ? (const char*)p : "";
            };
            string rxStr = txt(1);
            string tpStr = txt(2);
            if (!rxStr.empty() && !tpStr.empty()) {
                try {
                    c.compiledPatterns.push_back({regex(rxStr, regex::icase | regex::ECMAScript), tpStr});
                } catch (...) {}
            }
        }
        sqlite3_finalize(st);
    }
    lock_guard<mutex> lk(gDrvMtx);
    gDrv = move(c);
}

static bool drvOpenDb(sqlite3** outDb, S* errMsg = nullptr) {
    string path = toUtf8(fs::absolute(fs::path(DRVDBFILE)).wstring());
    sqlite3* db = nullptr;
    if (sqlite3_open(path.c_str(), &db) != SQLITE_OK) {
        if (errMsg && db) *errMsg = decode(sqlite3_errmsg(db));
        if (db) sqlite3_close(db);
        return false;
    }
    sqlite3_busy_timeout(db, 5000);
    const char* ddl =
        "PRAGMA journal_mode=WAL;"
        "PRAGMA synchronous=NORMAL;"
        "CREATE TABLE IF NOT EXISTS drive_model ("
        "  key_norm TEXT PRIMARY KEY,"
        "  vendor TEXT NOT NULL DEFAULT '',"
        "  model TEXT NOT NULL,"
        "  type TEXT NOT NULL CHECK(type IN ('HDD','SSD')),"
        "  iface TEXT NOT NULL DEFAULT '',"
        "  source TEXT NOT NULL,"
        "  prio INTEGER NOT NULL DEFAULT 10,"
        "  is_prefix INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_drive_model_type ON drive_model(type);"
        "CREATE TABLE IF NOT EXISTS drive_pattern ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  family TEXT NOT NULL,"
        "  regex TEXT NOT NULL,"
        "  type TEXT NOT NULL CHECK(type IN ('HDD','SSD'))"
        ");"
        "CREATE TABLE IF NOT EXISTS meta (k TEXT PRIMARY KEY, v TEXT NOT NULL);";
    char* err = nullptr;
    if (sqlite3_exec(db, ddl, nullptr, nullptr, &err) != SQLITE_OK) {
        if (errMsg && err) *errMsg = decode(err);
        if (err) sqlite3_free(err);
        sqlite3_close(db);
        return false;
    }
    *outDb = db;
    return true;
}

static void drvSaveToDb(sqlite3* db, const vector<DrvRec>& recs, const vector<DrvPat>& pats, const string& ver) {
    sqlite3_exec(db, "BEGIN IMMEDIATE;", nullptr, nullptr, nullptr);
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db,
            "INSERT INTO drive_model(key_norm,vendor,model,type,iface,source,prio,is_prefix) VALUES(?1,?2,?3,?4,?5,?6,?7,?8)"
            " ON CONFLICT(key_norm) DO UPDATE SET"
            " type = CASE WHEN excluded.prio > drive_model.prio THEN excluded.type ELSE drive_model.type END,"
            " iface = CASE WHEN excluded.iface != '' THEN excluded.iface ELSE drive_model.iface END,"
            " prio = MAX(drive_model.prio, excluded.prio),"
            " is_prefix = excluded.is_prefix, source = excluded.source;", -1, &st, nullptr) == SQLITE_OK) {
        for (const auto& r : recs) {
            string k = drvNorm(r.model);
            if (k.size() < 3) continue;
            if (r.type != "HDD" && r.type != "SSD") continue;
            sqlite3_bind_text(st, 1, k.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, r.vendor.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 3, r.model.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 4, r.type.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 5, r.iface.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 6, r.source.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st, 7, r.prio);
            sqlite3_bind_int(st, 8, r.trunc ? 1 : 0);
            sqlite3_step(st);
            sqlite3_reset(st);
        }
        sqlite3_finalize(st);
    }
    if (!pats.empty()) {
        sqlite3_exec(db, "DELETE FROM drive_pattern;", nullptr, nullptr, nullptr);
        if (sqlite3_prepare_v2(db, "INSERT INTO drive_pattern(family,regex,type) VALUES(?1,?2,?3);", -1, &st, nullptr) == SQLITE_OK) {
            for (const auto& p : pats) {
                sqlite3_bind_text(st, 1, p.family.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(st, 2, p.regex.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(st, 3, p.type.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_step(st);
                sqlite3_reset(st);
            }
            sqlite3_finalize(st);
        }
    }
    if (!ver.empty() && sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO meta(k,v) VALUES('drivedb_version',?1);", -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, ver.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
    sqlite3_exec(db, "COMMIT;", nullptr, nullptr, nullptr);
}

static bool drvHasAnyData(sqlite3* db) {
    sqlite3_stmt* st = nullptr;
    int n = 0;
    if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM drive_model;", -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    return n > 0;
}

static bool drvHttpGet(const string& url, string& out, S* errMsg = nullptr) {
    S wurl = decode(url);
    S ps = PS_TLS +
           L"$ProgressPreference='SilentlyContinue';"
           L"$wc = New-Object System.Net.WebClient;"
           L"$wc.Headers.Add('User-Agent','pcbase/1.0');"
           L"$bytes = $wc.DownloadData('" + escapePsSingleQuote(wurl) + L"');"
           L"[System.Convert]::ToBase64String($bytes)";
    S b64;
    if (!runPs(ps, 30000, b64)) {
        if (errMsg) *errMsg = L"PowerShell не смог загрузить " + wurl;
        return false;
    }
    string cleanB64;
    for (wchar_t c : b64) if ((c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'+' || c == L'/' || c == L'=')
        cleanB64 += (char)c;
    if (cleanB64.empty()) { if (errMsg) *errMsg = L"Пустой ответ при загрузке " + wurl; return false; }
    DWORD rawLen = 0;
    if (!CryptStringToBinaryA(cleanB64.c_str(), (DWORD)cleanB64.size(), CRYPT_STRING_BASE64, nullptr, &rawLen, nullptr, nullptr) || rawLen == 0) {
        if (errMsg) *errMsg = L"Ошибка декодирования Base64 для " + wurl;
        return false;
    }
    out.resize(rawLen);
    if (!CryptStringToBinaryA(cleanB64.c_str(), (DWORD)cleanB64.size(), CRYPT_STRING_BASE64, (BYTE*)&out[0], &rawLen, nullptr, nullptr)) {
        if (errMsg) *errMsg = L"Ошибка записи декодированных данных для " + wurl;
        return false;
    }
    out.resize(rawLen);
    return true;
}

static const char* kSmartUrls[] = {
    "https://raw.githubusercontent.com/smartmontools/smartmontools/master/smartmontools/drivedb.h",
    "https://sourceforge.net/p/smartmontools/code/HEAD/tree/trunk/smartmontools/drivedb.h?format=raw"
};
static const char* kNvmeUrls[] = {
    "https://raw.githubusercontent.com/torvalds/linux/master/drivers/nvme/host/pci.c",
    "https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/plain/drivers/nvme/host/pci.c"
};
static const char* kAtaUrls[] = {
    "https://raw.githubusercontent.com/torvalds/linux/master/drivers/ata/libata-core.c",
    "https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/plain/drivers/ata/libata-core.c"
};
static const char* kUsbUrls[] = {
    "https://raw.githubusercontent.com/torvalds/linux/master/drivers/usb/storage/unusual_devs.h",
    "https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/plain/drivers/usb/storage/unusual_devs.h"
};

static bool drvFetchFirstOk(const char* const* urls, size_t cnt, string& out, S& usedUrl) {
    for (size_t i = 0; i < cnt; i++) {
        if (drvHttpGet(urls[i], out, nullptr) && !out.empty()) { usedUrl = decode(urls[i]); return true; }
    }
    return false;
}

static void drvParseKernelTable(const string& text, const char* macro, const string& type, const string& iface, const string& source, vector<DrvRec>& out) {
    size_t pos = 0;
    string mstr = string(macro) + "(";
    while ((pos = text.find(mstr, pos)) != string::npos) {
        pos += mstr.size();
        while (pos < text.size() && (unsigned char)text[pos] <= ' ') pos++;
        if (pos >= text.size() || text[pos] != '"') continue;
        pos++;
        size_t endq = pos;
        while (endq < text.size() && text[endq] != '"') {
            if (text[endq] == '\\' && endq + 1 < text.size()) endq += 2;
            else endq++;
        }
        if (endq >= text.size()) break;
        string raw = drvUnescapeRegex(text.substr(pos, endq - pos));
        pos = endq + 1;
        bool trunc = false;
        if (!raw.empty() && raw.back() == '*') { trunc = true; raw.pop_back(); }
        raw = drvTrim(raw);
        if (raw.empty() || raw == "*") continue;
        string v, m;
        drvSplitVendor(raw, v, m);
        out.push_back({v, m.empty() ? raw : m, type, iface, source, (type == "SSD" && iface == "NVMe") ? 20 : 10, trunc});
    }
}

static bool drvSeedBuiltin(sqlite3* db) {
    static const char* kBuiltinSmart =
        "{ \"Samsung SSD 850/860/870 series\", \"(Samsung SSD (850|860|870) (EVO|PRO|QVO)( .*)?|MZ-7[678]E.*|MZ-7[678]6.*)\", \"\", \"\", \"\" }\n"
        "{ \"Samsung SSD 970/980/990 NVMe series\", \"(Samsung SSD (970|980|990) (EVO|PRO)( Plus)?.*|MZ-V[789]E.*|MZ-V[789]P.*)\", \"\", \"\", \"\" }\n"
        "{ \"Kingston A400/KC600/UV400/UV500 SSDs\", \"(KINGSTON SA400S37.*|KINGSTON SKC600.*|KINGSTON SUV[45]00.*)\", \"\", \"\", \"\" }\n"
        "{ \"Kingston NV1/NV2/KC3000 NVMe SSDs\", \"(KINGSTON SNV[S12]S.*|KINGSTON SKC3000.*)\", \"\", \"\", \"\" }\n"
        "{ \"Crucial MX500/BX500 SSDs\", \"(CT(120|240|250|480|500|960|1000|2000|4000)(MX500|BX500)SSD.*)\", \"\", \"\", \"\" }\n"
        "{ \"Crucial P1/P2/P3/P5 NVMe SSDs\", \"(CT(250|500|1000|2000|4000)P[1235]( Plus)?SSD.*)\", \"\", \"\", \"\" }\n"
        "{ \"Western Digital Blue/Green/Red SSDs\", \"(WDC WDS(120|240|250|480|500|1000|2000|4000)[12]G[012]A.*)\", \"\", \"\", \"\" }\n"
        "{ \"Western Digital WD_BLACK SN750/SN770/SN850 NVMe\", \"(WDS(250|500|1000|2000|4000)X[01]H[0-9].*|WD_BLACK SN(750|770|850).*)\", \"\", \"\", \"\" }\n"
        "{ \"Seagate Barracuda Compute HDDs\", \"(ST(500|1000|2000|3000|4000|6000|8000)DM00[0-9].*)\", \"\", \"\", \"\" }\n"
        "{ \"Seagate IronWolf / SkyHawk / Exos HDDs\", \"(ST(1000|2000|3000|4000|6000|8000|10000|12000|14000|16000|18000|20000|22000)(VN00[0-9]|VX00[0-9]|NM00[0-9]).*)\", \"\", \"\", \"\" }\n"
        "{ \"WD Caviar Blue / Green / Black / Red HDDs\", \"(WDC WD(1600|2500|3200|5000|6400|7500|10EZEX|20EZAZ|30EFRX|40EFRX|60EFRX|80EZZX|100EMAZ|120EMAZ|140EMAZ).*)\", \"\", \"\", \"\" }\n"
        "{ \"Toshiba P300 / DT01ACA / MQ01ABD HDDs\", \"(TOSHIBA (DT01ACA|P300|HDWD1|MQ01ABD|MQ04ABF).*)\", \"\", \"\", \"\" }\n";
    vector<pair<string, char>> presets = {
        {"ssd", 'S'}, {"nvme", 'S'}, {"barracuda", 'H'}, {"ironwolf", 'H'},
        {"skyhawk", 'H'}, {"exos", 'H'}, {"caviar", 'H'}, {"p300", 'H'}, {"dt01aca", 'H'}
    };
    vector<DrvRec> recs;
    vector<DrvPat> pats;
    drvParseSmartDrivedb(kBuiltinSmart, presets, recs, pats);
    drvParseLinuxHwList(
        "0x144d Samsung SSD 970 EVO Plus*\n"
        "0x144d Samsung SSD 980*\n"
        "0x144d Samsung SSD 990 PRO*\n"
        "0x15b7 WD Black SN750 NVMe SSD*\n"
        "0x15b7 WD Black SN850 NVMe SSD*\n"
        "0x1c5c SK hynix PC801 NVMe*\n"
        "0x1c5c SK hynix Platinum P41*\n"
        "0x2646 KINGSTON NV2 NVMe PCIe SSD*\n"
        "0x2646 KINGSTON KC3000 PCIe 4.0 NVMe SSD*\n"
        "0xc0a9 Crucial P3 Plus SSD*\n"
        "0x8086 Intel SSDPEKNW*\n", "SSD", "NVMe", "builtin_nvme", recs);
    drvSaveToDb(db, recs, pats, "builtin-2026");
    return true;
}

static bool drvUpdateFromWeb(sqlite3* db, S& logSummary) {
    appendLog(DRVLOGFILE, L"=== Обновление базы моделей HDD/SSD (hddssd.sqlite3) ===");
    vector<pair<string, char>> presets = {
        {"ssd", 'S'}, {"nvme", 'S'}, {"flash", 'S'}, {"solid state", 'S'},
        {"barracuda", 'H'}, {"ironwolf", 'H'}, {"skyhawk", 'H'}, {"exos", 'H'},
        {"caviar", 'H'}, {"ultrastar", 'H'}, {"deskstar", 'H'}, {"spinpoint", 'H'},
        {"constellation", 'H'}, {"p300", 'H'}, {"dt01aca", 'H'}, {"mq01abd", 'H'}
    };
    vector<DrvRec> recs;
    vector<DrvPat> pats;
    int okSources = 0;

    string smartTxt;
    S usedUrl;
    if (drvFetchFirstOk(kSmartUrls, 2, smartTxt, usedUrl)) {
        size_t before = recs.size();
        drvParseSmartDrivedb(smartTxt, presets, recs, pats);
        appendLog(DRVLOGFILE, L"smartmontools drivedb.h загружен (" + usedUrl + L"), записей: " + to_wstring(recs.size() - before));
        okSources++;
    } else appendLog(DRVLOGFILE, L"Не удалось загрузить smartmontools drivedb.h");

    string nvmeTxt;
    if (drvFetchFirstOk(kNvmeUrls, 2, nvmeTxt, usedUrl)) {
        size_t before = recs.size();
        drvParseKernelTable(nvmeTxt, "PCI_DEVICE_DATA", "SSD", "NVMe", "linux_nvme", recs);
        appendLog(DRVLOGFILE, L"Linux NVMe pci.c загружен (" + usedUrl + L"), записей: " + to_wstring(recs.size() - before));
        okSources++;
    } else appendLog(DRVLOGFILE, L"Не удалось загрузить Linux NVMe pci.c");

    string ataTxt;
    if (drvFetchFirstOk(kAtaUrls, 2, ataTxt, usedUrl)) {
        size_t before = recs.size();
        drvParseKernelTable(ataTxt, "ATA_HORKAGE_DUMP", "HDD", "SATA", "linux_ata", recs);
        appendLog(DRVLOGFILE, L"Linux libata-core.c загружен (" + usedUrl + L"), записей: " + to_wstring(recs.size() - before));
        okSources++;
    } else appendLog(DRVLOGFILE, L"Не удалось загрузить Linux libata-core.c");

    string usbTxt;
    if (drvFetchFirstOk(kUsbUrls, 2, usbTxt, usedUrl)) {
        size_t before = recs.size();
        drvParseKernelTable(usbTxt, "UNUSUAL_DEV", "HDD", "USB", "linux_usb", recs);
        appendLog(DRVLOGFILE, L"Linux unusual_devs.h загружен (" + usedUrl + L"), записей: " + to_wstring(recs.size() - before));
        okSources++;
    } else appendLog(DRVLOGFILE, L"Не удалось загрузить Linux unusual_devs.h");

    if (recs.empty()) {
        logSummary = L"Не удалось загрузить источники моделей HDD/SSD. Подробности: " + S(DRVLOGFILE);
        appendLog(DRVLOGFILE, logSummary);
        return false;
    }

    drvSaveToDb(db, recs, pats, "web-2026");
    drvCacheLoad(db);
    logSummary = L"База HDD/SSD обновлена: источников " + to_wstring(okSources) + L"/4, записей " + to_wstring(recs.size()) + L". Лог: " + DRVLOGFILE;
    appendLog(DRVLOGFILE, logSummary);
    return true;
}

static bool initDrvDb(S* errOut = nullptr) {
    lock_guard<mutex> lk(gDrvMtx);
    if (!gDrvDb) {
        if (!drvOpenDb(&gDrvDb, errOut)) return false;
    }
    if (!drvHasAnyData(gDrvDb)) drvSeedBuiltin(gDrvDb);
    drvCacheLoad(gDrvDb);
    return true;
}

static S lookupDrvDb(const S& modelWide) {
    string raw = toUtf8(modelWide);
    string n = drvNorm(raw);
    string nc = drvNorm(drvStripCapacity(raw));
    string bk1 = drvBaseKey(raw);
    string bk2 = drvBaseKey(drvStripCapacity(raw));

    lock_guard<mutex> lk(gDrvMtx);
    auto findExact = [&](const string& k) -> char {
        if (k.empty()) return 0;
        auto it = gDrv.exact.find(k);
        return (it != gDrv.exact.end() && (it->second.first == 'S' || it->second.first == 'H')) ? it->second.first : 0;
    };
    if (char t = findExact(n)) return decode(drvTypeName(t));
    if (char t = findExact(nc)) return decode(drvTypeName(t));
    for (const char* v : kDrvVendors) {
        if (drvMatchVendor(drvLowerAscii(raw), v)) {
            string vk = drvNorm(v);
            if (char t = findExact(vk + n)) return decode(drvTypeName(t));
            if (char t = findExact(vk + nc)) return decode(drvTypeName(t));
        }
    }
    for (const auto& p : gDrv.prefixes) {
        const string& pref = get<0>(p);
        char t = get<1>(p);
        if ((t == 'S' || t == 'H') && (n.rfind(pref, 0) == 0 || nc.rfind(pref, 0) == 0))
            return decode(drvTypeName(t));
    }
    for (const string& bk : {bk1, bk2}) {
        if (!bk.empty()) {
            auto it = gDrv.base.find(bk);
            if (it != gDrv.base.end() && (it->second.first == 'S' || it->second.first == 'H'))
                return decode(drvTypeName(it->second.first));
        }
    }
    for (const auto& cp : gDrv.compiledPatterns) {
        if (regex_search(raw, cp.rx))
            return decode(cp.type);
    }
    return L"";
}

static S resolveDiskType(const S& model, const S& iface, const S& extraHint = L"") {
    S byDb = lookupDrvDb(model);
    if (!byDb.empty()) return byDb;
    if (!extraHint.empty()) {
        S byDbHint = lookupDrvDb(extraHint);
        if (!byDbHint.empty()) return byDbHint;
    }
    S byText = classifyHddOrSsd(model + L" " + extraHint);
    if (!byText.empty()) return byText;
    if (has(iface, L"nvme")) return L"SSD";
    return L"";
}

Pc parseReport(const fs::path& path) {
    Pc r(NF);
    r[F_FILE] = path.filename().wstring();
    r[F_DATE] = fileDate(path);

    S sec, sub, cpuName, cpuSocket, mbName, osFull, osProduct, osArch;
    vector<S> ramTypes, ramMods, ramSpeeds, dSummary, dModel, dSize, dType, gpuList, vramList;
    map<S, S> ataIf, diskTypeByKey;
    vector<S> aspiNvme;
    vector<Mon> mons;
    int slotTotal = 0, slotUsed = 0;

    wistringstream ss(decode(readFile(path)));
    S line;
    while (getline(ss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        S t = trim(line);
        if (t.empty() || t.find_first_not_of(L"-=* ") == S::npos) continue;
        if (t.size() > 4 && t.front() == L'[' && t.back() == L']') {
            sec = t.substr(1, t.size() - 2); sub.clear(); continue;
        }
        if (line.size() > 2 && line[0] != L' ' && line[0] != L'\t' && t.back() == L':' && t.find(L" : ") == S::npos) {
            sub = trim(t.substr(0, t.size() - 1)); continue;
        }
        size_t eq = line.find(L" : ");
        S k, v;
        if (eq != S::npos) { k = trim(line.substr(0, eq)); v = trim(line.substr(eq + 3)); }
        else v = t;
        if (v.empty()) continue;

        if (sec == L"Компьютер") {
            if (k == L"Имя компьютера" && r[F_NAME].empty()) r[F_NAME] = v;
            else if (k == L"IP-адрес" && r[F_IP].empty()) {
                for (auto& x : splitBy(v, L','))
                    if (!x.empty() && x.rfind(L"169.254.", 0) != 0 && x != L"127.0.0.1") { r[F_IP] = x; break; }
            }
            else if ((k == L"Операционная система" || k == L"ОС") && osFull.empty()) osFull = v;
            else if (k == L"Тип ОС" && osArch.empty()) osArch = v;
        }
        else if (sec == L"Операционная система") {
            if (k == L"Сведения об ОС" && osFull.empty()) osFull = v;
            else if (k == L"Название ОС" && osProduct.empty()) osProduct = v;
            else if (k == L"Архитектура ОС" && osArch.empty()) osArch = v;
        }
        else if (sec == L"Системная плата") {
            if (sub.empty() && k == L"Тип ЦП" && cpuName.empty()) cpuName = v;
            else if (sub.empty() && k == L"Системная плата" && mbName.empty()) mbName = v;
            else if (sub == L"Свойства ЦП" && k == L"Версия ЦП" && cpuName.empty()) cpuName = v;
            else if (sub == L"Свойства ЦП" && k == L"Тип корпуса ЦП" && cpuSocket.empty()) cpuSocket = v;
            else if (sub == L"Свойства ЦП" && k == L"Информация о корпусе ЦП" && cpuSocket.empty()) cpuSocket = v;
            else if (sub == L"Свойства системной платы" && k == L"Системная плата" && mbName.empty()) mbName = v;
            else if (sub.rfind(L"SPD", 0) == 0 && k == L"Тип памяти" && find(ramTypes.begin(), ramTypes.end(), v) == ramTypes.end())
                ramTypes.push_back(v);
            else if (sub.rfind(L"SPD", 0) == 0 && (k == L"Скорость памяти" || k == L"Тактовая частота памяти" || k == L"Частота памяти")) {
                S spd = extractRamSpeedMhz(v);
                if (!spd.empty() && find(ramSpeeds.begin(), ramSpeeds.end(), spd) == ramSpeeds.end())
                    ramSpeeds.push_back(spd);
            }
            else if (sub.rfind(L"SPD", 0) == 0 && k == L"Модуль памяти") ramMods.push_back(v);
            else if (sub.rfind(L"SPD", 0) == 0 && k == L"Размер модуля") {
                S gb = ramGb(v);
                if (!gb.empty()) dSize.push_back(gb);
            }
            else if (sub.rfind(L"SPD", 0) == 0 && k == L"Тип и скорость") {
                collectDdrTokens(v, ramTypes);
                S spd = extractRamSpeedMhz(v);
                if (!spd.empty() && find(ramSpeeds.begin(), ramSpeeds.end(), spd) == ramSpeeds.end())
                    ramSpeeds.push_back(spd);
            }
            else if (sub == L"DMI" && k == L"Всего / занято слотов памяти") {
                size_t sl = v.find(L'/');
                if (sl != S::npos) { slotTotal = _wtoi(v.c_str()); slotUsed = _wtoi(v.substr(sl + 1).c_str()); }
            }
            else if (sub == L"DMI" && k == L"Устройство памяти" && eq == S::npos) {
                if (!has(v, L"empty") && !has(v, L"пусто") && !has(v, L"нет")) slotUsed++;
            }
        }
        else if (sec == L"Хранение данных") {
            if (sub.empty() && eq == S::npos) {
                auto parts = splitBy(v, L'-');
                if (parts.size() >= 2) {
                    S m = trim(parts.back());
                    for (size_t i = 1; i + 1 < parts.size(); i++)
                        if (has(parts[i], L"ssd") || has(parts[i], L"hdd") || has(parts[i], L"nvme")) m = trim(parts[i]);
                    dSummary.push_back(diskIface(parts[0]));
                    dModel.push_back(m);
                    S tp = resolveDiskType(m, diskIface(parts[0]), v);
                    if (!tp.empty()) diskTypeByKey[normKey(m)] = tp;
                }
            } else if (sub.rfind(L"ATA", 0) == 0 || sub.rfind(L"NVMe", 0) == 0 || sub.rfind(L"SCSI", 0) == 0) {
                if (k == L"Модель устройства") {
                    S ifc = ataIface(sub);
                    if (ifc.empty() && sub.rfind(L"NVMe", 0) == 0) ifc = L"M.2 (NVMe)";
                    if (!ifc.empty()) ataIf[normKey(v)] = ifc;
                    S tp = resolveDiskType(v, ifc, sub);
                    if (!tp.empty()) diskTypeByKey[normKey(v)] = tp;
                } else if (k == L"Тип устройства" || k == L"Форм-фактор" || k == L"Скорость вращения шпинделя") {
                    S tp = classifyHddOrSsd(v);
                    if (!tp.empty()) {
                        S curSubKey = normKey(sub);
                        for (auto& kv : ataIf)
                            if (curSubKey.find(kv.first) != S::npos || kv.first.find(curSubKey) != S::npos)
                                diskTypeByKey[kv.first] = tp;
                    }
                }
            } else if (sub == L"ASPI" && eq == S::npos && has(v, L"nvme")) {
                auto g = splitGaps(v);
                if (g.size() >= 2) aspiNvme.push_back(normKey(g[1]));
            }
        }
        else if (sec == L"Отображение") {
            if ((sub == L"Видеоадаптер Windows" || sub == L"Видеоадаптер PCI/AGP") && eq == S::npos) {
                auto g = splitGaps(v);
                if (g.size() >= 2) {
                    S gn = g[0];
                    if (gn.rfind(L"NVIDIA ", 0) == 0) gn = gn.substr(7);
                    else if (gn.rfind(L"AMD ", 0) == 0) gn = gn.substr(4);
                    gpuList.push_back(gn);
                    for (size_t i = 1; i < g.size(); i++)
                        if (has(g[i], L"гб") || has(g[i], L"gb") || has(g[i], L"мб") || has(g[i], L"mb"))
                            vramList.push_back(ramGb(g[i]));
                }
            } else if (sub == L"Монитор" && eq == S::npos) {
                auto g = splitGaps(v);
                if (!g.empty()) {
                    S mod = g[0], extra;
                    for (size_t i = 1; i < g.size(); i++)
                        if (!has(g[i], L"дюйм") && !has(g[i], L"inch") && !has(g[i], L"x") && !has(g[i], L"\u00D7") && g[i].size() > 4)
                            extra = g[i];
                    MonInfo mi;
                    bool found = lookupMonitor(mod, mi) || (!extra.empty() && lookupMonitor(extra, mi));
                    S name = found ? mi.name : (!extra.empty() ? extra : mod);
                    S diag = found ? mi.diag : S();
                    if (diag.empty())
                        for (size_t i = 1; i < g.size(); i++)
                            if (has(g[i], L"дюйм") || has(g[i], L"inch")) { diag = trim(g[i].substr(0, g[i].find(L' '))); break; }
                    mons.push_back({mod, name, diag, L""});
                }
            } else if (sub.rfind(L"Монитор:", 0) == 0 && !mons.empty()) {
                if (k == L"Имя монитора" || k == L"Код модели монитора") {
                    MonInfo mi;
                    if (lookupMonitor(v, mi)) {
                        mons.back().name = mi.name;
                        if (!mi.diag.empty()) mons.back().diag = mi.diag;
                    } else if (k == L"Имя монитора" && mons.back().name == mons.back().model) mons.back().name = v;
                } else if (k == L"Серийный номер") mons.back().sn = v;
                else if (k == L"Максимальное разрешение экрана" && mons.back().diag.empty()) {
                    size_t x = v.find(L'x');
                    if (x == S::npos) x = v.find(L'\u00D7');
                    if (x != S::npos) {
                        int w = _wtoi(v.c_str()), h = _wtoi(v.substr(x + 1).c_str());
                        if (w > 0 && h > 0) {
                            wchar_t buf[16];
                            swprintf(buf, 16, L"%.1f", std::hypot((double)w, (double)h) / 96.0);
                            mons.back().diag = buf;
                        }
                    }
                }
            }
        }
    }

    if (r[F_NAME].empty()) {
        S fn = path.stem().wstring();
        if (fn.rfind(L"report_", 0) == 0) fn = fn.substr(7);
        size_t u = fn.find(L'_');
        r[F_NAME] = (u == S::npos) ? fn : fn.substr(0, u);
    }
    r[F_CPU] = cpuName;
    if (!cpuSocket.empty()) r[F_SOCKET] = cpuSocket;
    else {
        r[F_SOCKET] = lookupSocketInDb(cpuName);
        if (r[F_SOCKET].empty()) r[F_SOCKET] = fallbackSocketFromCpu(cpuName);
    }
    r[F_MB] = mbName;

    vector<S> rName, rSz;
    for (auto& m : ramMods) { S n, d; splitParen(m, n, d); rName.push_back(n); collectDdrTokens(d, ramTypes); S spd = extractRamSpeedMhz(d); if (!spd.empty() && find(ramSpeeds.begin(), ramSpeeds.end(), spd) == ramSpeeds.end()) ramSpeeds.push_back(spd); }
    for (auto& x : dSize) rSz.push_back(x);
    r[F_RAMTYPE] = joinList(ramTypes);
    if (!rSz.empty()) {
        long long sum = 0; bool ok = true;
        for (auto& x : rSz) {
            size_t sp = x.find(L' ');
            if (sp == S::npos) { ok = false; break; }
            long long val = wcstoll(x.substr(0, sp).c_str(), nullptr, 10);
            S unit = x.substr(sp + 1);
            if (val <= 0) { ok = false; break; }
            if (unit == L"ГБ") sum += val;
            else if (unit == L"ТБ") sum += val * 1024;
            else { ok = false; break; }
        }
        if (ok && sum > 0) {
            if (sum >= 1024 && sum % 1024 == 0) r[F_RAMSIZE] = to_wstring(sum / 1024) + L" ТБ";
            else r[F_RAMSIZE] = to_wstring(sum) + L" ГБ";
        } else r[F_RAMSIZE] = joinList(rSz);
    }
    r[F_RAMFREQ] = joinUniqueList(ramSpeeds);
    if (slotUsed > 0 || slotTotal > 0)
        r[F_RAMSLOTS] = to_wstring(slotUsed > 0 ? slotUsed : (int)rName.size()) + (slotTotal > 0 ? L"/" + to_wstring(slotTotal) : L"");
    else if (!rName.empty()) r[F_RAMSLOTS] = to_wstring(rName.size());

    vector<S> dIfc;
    for (size_t i = 0; i < dModel.size(); i++) {
        S ifc = resolveIface(i < dSummary.size() ? dSummary[i] : S(), dModel[i], ataIf, aspiNvme);
        dIfc.push_back(ifc);
        S km = normKey(dModel[i]);
        S tp;
        auto it = diskTypeByKey.find(km);
        if (it != diskTypeByKey.end()) tp = it->second;
        else {
            for (const auto& kv : diskTypeByKey) {
                if (kv.first.size() > 4 && km.size() > 4 && (kv.first.find(km) != S::npos || km.find(kv.first) != S::npos)) {
                    tp = kv.second;
                    break;
                }
            }
        }
        if (tp.empty()) tp = resolveDiskType(dModel[i], ifc);
        if (!tp.empty()) dType.push_back(tp);
    }
    r[F_DISKIF] = joinList(dIfc);
    r[F_DISKMODEL] = joinList(dModel);
    r[F_DISKTYPE] = joinUniqueList(dType);
    r[F_DISKSIZE].clear();
    if (!dModel.empty()) r[F_DISKCNT] = to_wstring(dModel.size());

    r[F_GPU] = joinList(gpuList);
    r[F_VRAM] = joinList(vramList);

    vector<S> mMod, mDiag, mSn;
    for (auto& m : mons) { mMod.push_back(m.name); if (!m.diag.empty()) mDiag.push_back(m.diag); if (!m.sn.empty()) mSn.push_back(m.sn); }
    r[F_MONMODEL] = joinList(mMod);
    r[F_MONDIAG] = joinList(mDiag);
    r[F_MONSN] = joinList(mSn);

    r[F_OS] = osFull.empty() ? osProduct : osFull;
    if (has(osArch, L"64") || has(osFull, L"64-bit") || has(osFull, L"x64")) r[F_OSBIT] = L"64-bit";
    else if (has(osArch, L"32") || has(osFull, L"32-bit") || has(osFull, L"x86")) r[F_OSBIT] = L"32-bit";
    r[F_OSBUILD] = osVersionBuild(osFull, osProduct);
    return r;
}

static int dumpReportCli(const fs::path& inReport, const fs::path& outFile, int argc, wchar_t** argv) {
 {
    auto writeOut = [&](const S& txt) {
        ofstream f(outFile, ios::binary);
        f << toUtf8(txt);
    };
    error_code ec;
    if (!fs::exists(inReport, ec)) {
        S err = L"ERROR: report file not found: " + inReport.wstring() + L"\n";
        writeOut(err);
        fwprintf(stderr, L"%ls", err.c_str());
        fflush(stderr);
        return 2;
    }
            loadCfg();
    bool offline = false;
    for (int i = 1; i < argc; i++) {
        if (wcscmp(argv[i], L"--offline") == 0) {
            offline = true;
            break;
        }
    }
    if (!offline) {
        openSocketDb();
        openMonitorDb();
        S drvErr;
        initDrvDb(&drvErr);
    }
    Pc p = parseReport(inReport);
    S out;
    for (int i = 0; i < NF; i++) {
        out += S(LBL[i]) + L" [" + decode(COLN[i]) + L"]: " + p[i] + L"\n";
    }
    writeOut(out);
    fwprintf(stdout, L"Dumped %d fields to %ls\n", NF, outFile.wstring().c_str());
    fflush(stdout);
    return 0;
}

// В функции wWinMain уберите неиспользуемые параметры
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmdLine, int) {
    if (cmdLine && *cmdLine) {
        int argc = 0;
        wchar_t** argv = CommandLineToArgvW(cmdLine, &argc);
        if (argv) {
            // cmdLine не содержит имя программы: "--dump report.txt dump.txt"
            // => argv[0] = "--dump", argv[1] = репорт, argv[2] = выходной файл
            if (argc >= 3 && wcscmp(argv[0], L"--dump") == 0) {
                                int rc = dumpReportCli(fs::path(argv[1]), fs::path(argv[2]), wcsstr(cmdLine, L"--offline") != nullptr);

                LocalFree(argv);
                return rc;
            }
            LocalFree(argv);
        }
    }
    return 0;
}
