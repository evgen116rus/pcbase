// pcbase.cpp - база компьютеров из репортов AIDA64, графический интерфейс (Win32, C++17)
// Сборка: см. .github/workflows/build.yml
#define UNICODE
#define _UNICODE
#include "sqlite3.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <commctrl.h>
#include <commdlg.h>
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
    return string((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
}
string toUtf8(const S& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), 0, 0, 0, 0);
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
    for (const wchar_t* pref : {L"dualcore ", L"quadcore ", L"hexacore ", L"octacore ", L"decacore ", L"dodecscore "}) {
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
        PostMessageW(hw, WM_STATUS, 0, (LPARAM)new S(L"Обновление сокетов: загрузка " + to_wstring(i + 1) + L" / " + to_wstring(urls.size()) + L"..."));
        PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)i, (LPARAM)urls.size());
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

    PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)urls.size(), (LPARAM)urls.size());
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
    vector<string> w = drvWords(s), out;
    for (size_t k = 0; k < w.size(); k++) {
        if (drvIsCapacityWord(w[k])) continue;
        if (drvAllDigits(w[k]) && k + 1 < w.size()) {
            string nx = drvLowerAscii(w[k + 1]);
            if (nx == "gb" || nx == "tb") { k++; continue; }
        }
        out.push_back(w[k]);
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
    bool dg = false;
    for (char c : k) if (drvIsDigit(c)) { dg = true; break; }
    return dg ? k : "";
}

static size_t drvParseLinuxhw(const string& text, const char* type, const char* iface, const char* source, int prio,
                              vector<DrvRec>& out) {
    set<pair<string, string>> seen;
    size_t added = 0, pos = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos);
        if (e == string::npos) e = text.size();
        string line = text.substr(pos, e - pos);
        pos = e + 1;
        if (line.size() < 5 || line[0] != '|') continue;
        vector<string> c;
        size_t a = 1;
        while (a <= line.size()) {
            size_t b = line.find('|', a);
            if (b == string::npos) b = line.size();
            c.push_back(drvTrim(line.substr(a, b - a)));
            a = b + 1;
        }
        if (c.size() < 3) continue;
        string vendor = c[0], model = c[1];
        if (vendor == "MFG" || vendor.rfind("---", 0) == 0 || model.empty()) continue;
        bool trunc = false;
        while (model.size() >= 3 && model.compare(model.size() - 3, 3, "...") == 0) { model.erase(model.size() - 3); trunc = true; }
        model = drvTrim(model);
        if (model.size() < 2) continue;
        if (!seen.insert({drvLowerAscii(vendor), drvLowerAscii(model) + (trunc ? "~" : "")}).second) continue;
        DrvRec r;
        r.vendor = vendor; r.model = model; r.type = type; r.iface = iface; r.source = source; r.prio = prio; r.trunc = trunc;
        out.push_back(r);
        added++;
    }
    return added;
}

static bool drvContainsAny(const string& hay, std::initializer_list<const char*> needles) {
    for (const char* n : needles) if (hay.find(n) != string::npos) return true;
    return false;
}
static string drvClassifyFamily(const string& family, const string& presets) {
    string f = drvLowerAscii(family);
    if (drvContainsAny(f, {"ssd", "solid state", "flash", "nvme", "sandforce", "indilinx", "emmc", "msata", "cfast", "compactflash"}))
        return "SSD";
    if (drvContainsAny(f, {"phison", "silicon motion", "jmicron jmf", "marvell based", "ocz vertex", "ocz agility", "ocz vector",
                           "ocz arc", "ocz octane", "ocz petrol", "ocz onyx", "ocz trion", "ocz vx", "plextor m", "crucial m4",
                           "crucial m500", "crucial bx", "crucial mx", "micron m5", "micron m6", "intel x25", "intel 3", "intel 5",
                           "intel 7", "intel dc", "intel optane", "toshiba thn", "kingston v+", "innodisk", "innolite", "sf-"}))
        return "SSD";
    string p = drvLowerAscii(presets);
    if (drvContainsAny(p, {"wear_leveling", "media_wearout", "ssd_life", "percent_lifetime", "lifetime_remain", "remaining_life",
                           "erase_fail", "program_fail", "available_reserv", "unused_rsvd", "host_writes", "nand_writes",
                           "total_lbas_written", "wear_range", "remaining_lifetime", "life_curve"}))
        return "SSD";
    return "HDD";
}
struct DrvTok { char kind; string s; };
static void drvTokenize(const string& t, vector<DrvTok>& out) {
    size_t i = 0, n = t.size();
    bool lastStr = false;
    while (i < n) {
        char c = t[i];
        if (c == '/' && i + 1 < n && t[i + 1] == '/') { while (i < n && t[i] != '\n') i++; continue; }
        if (c == '/' && i + 1 < n && t[i + 1] == '*') {
            size_t e = t.find("*/", i + 2);
            i = (e == string::npos) ? n : e + 2;
            continue;
        }
        if (c == '"') {
            string s;
            i++;
            while (i < n && t[i] != '"') {
                if (t[i] == '\\' && i + 1 < n) {
                    char x = t[i + 1];
                    s += (x == 'n') ? '\n' : (x == 't') ? '\t' : x;
                    i += 2;
                } else s += t[i++];
            }
            i++;
            if (lastStr && !out.empty() && out.back().kind == 's') out.back().s += s;
            else out.push_back({'s', s});
            lastStr = true;
            continue;
        }
        if (c == '{' || c == '}' || c == ',') { out.push_back({c, string()}); lastStr = false; i++; continue; }
        i++;
    }
}
static size_t drvParseSmartDrivedb(const string& text, vector<DrvPat>& out) {
    size_t at = text.find("builtin_knowndrives");
    if (at == string::npos) return 0;
    vector<DrvTok> tk;
    drvTokenize(text.substr(at), tk);
    size_t added = 0;
    int depth = 0;
    vector<string> cur;
    for (const auto& t : tk) {
        if (t.kind == '{') { depth++; if (depth == 2) cur.clear(); continue; }
        if (t.kind == '}') {
            if (depth == 2 && cur.size() >= 2) {
                const string& fam = cur[0];
                const string& rx = cur[1];
                string presets = cur.size() >= 5 ? cur[4] : string();
                bool special = fam.rfind("VERSION", 0) == 0 || fam == "DEFAULT" || fam.rfind("USB:", 0) == 0;
                if (!special && !rx.empty() && rx != "-" && rx != ".*") {
                    out.push_back({fam, rx, drvClassifyFamily(fam, presets)});
                    added++;
                }
            }
            depth--;
            if (depth <= 0) break;
            continue;
        }
        if (t.kind == 's' && depth == 2) cur.push_back(t.s);
    }
    return added;
}

static bool drvDbExec(sqlite3* db, const char* sql) { return sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK; }
static bool drvDbEnsureSchema(sqlite3* db) {
    return drvDbExec(db,
        "CREATE TABLE IF NOT EXISTS drive_model ("
        " key TEXT NOT NULL,"
        " vendor TEXT NOT NULL DEFAULT '',"
        " model TEXT NOT NULL,"
        " type TEXT NOT NULL,"
        " iface TEXT NOT NULL DEFAULT '',"
        " source TEXT NOT NULL,"
        " prio INTEGER NOT NULL DEFAULT 0,"
        " trunc INTEGER NOT NULL DEFAULT 0,"
        " updated TEXT NOT NULL DEFAULT '',"
        " PRIMARY KEY (key, vendor, source))") &&
        drvDbExec(db, "CREATE INDEX IF NOT EXISTS ix_drive_model_key ON drive_model(key)") &&
        drvDbExec(db,
        "CREATE TABLE IF NOT EXISTS drive_pattern ("
        " ord INTEGER PRIMARY KEY,"
        " regex TEXT NOT NULL,"
        " family TEXT NOT NULL DEFAULT '',"
        " type TEXT NOT NULL,"
        " source TEXT NOT NULL,"
        " updated TEXT NOT NULL DEFAULT '')") &&
        drvDbExec(db,
        "CREATE TABLE IF NOT EXISTS drive_source ("
        " source TEXT PRIMARY KEY,"
        " url TEXT NOT NULL DEFAULT '',"
        " records INTEGER NOT NULL DEFAULT 0,"
        " updated TEXT NOT NULL DEFAULT '')");
}
static bool drvDbSourceInfo(sqlite3* db, const string& source, const string& url, size_t records, const string& stamp) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO drive_source(source,url,records,updated) VALUES(?1,?2,?3,?4)", -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, source.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, url.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 3, (sqlite3_int64)records);
    sqlite3_bind_text(st, 4, stamp.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}
static bool drvDbReplaceModels(sqlite3* db, const string& source, const string& url, const vector<DrvRec>& recs, const string& stamp, string& err) {
    if (!drvDbExec(db, "BEGIN IMMEDIATE")) { err = "не удалось начать транзакцию: " + string(sqlite3_errmsg(db)); return false; }
    bool ok = true;
    sqlite3_stmt* del = nullptr;
    if (sqlite3_prepare_v2(db, "DELETE FROM drive_model WHERE source=?1", -1, &del, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(del, 1, source.c_str(), -1, SQLITE_TRANSIENT);
        ok = sqlite3_step(del) == SQLITE_DONE;
        sqlite3_finalize(del);
    } else ok = false;
    sqlite3_stmt* ins = nullptr;
    if (ok && sqlite3_prepare_v2(db,
            "INSERT OR REPLACE INTO drive_model(key,vendor,model,type,iface,source,prio,trunc,updated) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9)",
            -1, &ins, nullptr) != SQLITE_OK) ok = false;
    for (size_t i = 0; ok && i < recs.size(); i++) {
        const DrvRec& r = recs[i];
        string key = drvNorm(r.model);
        if (key.empty()) continue;
        sqlite3_bind_text(ins, 1, key.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 2, r.vendor.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 3, r.model.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 4, r.type.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 5, r.iface.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 6, r.source.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(ins, 7, r.prio);
        sqlite3_bind_int(ins, 8, r.trunc ? 1 : 0);
        sqlite3_bind_text(ins, 9, stamp.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(ins) != SQLITE_DONE) ok = false;
        sqlite3_reset(ins);
    }
    if (ins) sqlite3_finalize(ins);
    if (ok) ok = drvDbSourceInfo(db, source, url, recs.size(), stamp);
    if (!ok) err = sqlite3_errmsg(db);
    drvDbExec(db, ok ? "COMMIT" : "ROLLBACK");
    return ok;
}
static bool drvDbReplacePatterns(sqlite3* db, const string& source, const string& url, const vector<DrvPat>& pats, const string& stamp, string& err) {
    if (!drvDbExec(db, "BEGIN IMMEDIATE")) { err = "не удалось начать транзакцию: " + string(sqlite3_errmsg(db)); return false; }
    bool ok = drvDbExec(db, "DELETE FROM drive_pattern");
    sqlite3_stmt* ins = nullptr;
    if (ok && sqlite3_prepare_v2(db, "INSERT INTO drive_pattern(ord,regex,family,type,source,updated) VALUES(?1,?2,?3,?4,?5,?6)", -1, &ins, nullptr) != SQLITE_OK) ok = false;
    for (size_t i = 0; ok && i < pats.size(); i++) {
        sqlite3_bind_int(ins, 1, (int)i + 1);
        sqlite3_bind_text(ins, 2, pats[i].regex.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 3, pats[i].family.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 4, pats[i].type.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 5, source.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 6, stamp.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(ins) != SQLITE_DONE) ok = false;
        sqlite3_reset(ins);
    }
    if (ins) sqlite3_finalize(ins);
    if (ok) ok = drvDbSourceInfo(db, source, url, pats.size(), stamp);
    if (!ok) err = sqlite3_errmsg(db);
    drvDbExec(db, ok ? "COMMIT" : "ROLLBACK");
    return ok;
}

struct DrvCompiled { string lit, src; char type; shared_ptr<regex> rx; bool bad = false; };
struct DrvCache {
    unordered_map<string, pair<char, int>> exact;
    unordered_map<string, pair<char, int>> base;
    vector<tuple<string, char, int>> prefixes;
    set<string> vendors;
    vector<DrvCompiled> patterns;
    size_t models = 0;
    bool loaded = false;
};
static DrvCache gDrv;
static mutex gDrvMtx;

static void drvPut(unordered_map<string, pair<char, int>>& m, const string& key, char t, int prio) {
    if (key.size() < 3) return;
    auto it = m.find(key);
    if (it == m.end()) m[key] = {t, prio};
    else if (prio > it->second.second) it->second = {t, prio};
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
static string drvLiteralPrefix(const string& rx) {
    size_t i = (!rx.empty() && rx[0] == '^') ? 1 : 0;
    if (i == 0) return "";
    string lit;
    while (i < rx.size()) {
        char c = rx[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || drvIsDigit(c) || c == ' ' || c == '-' || c == '_';
        if (!ok) break;
        if (i + 1 < rx.size() && (rx[i + 1] == '?' || rx[i + 1] == '*' || rx[i + 1] == '+' || rx[i + 1] == '{' || rx[i + 1] == '|')) break;
        lit += c;
        i++;
    }
    return drvLowerAscii(lit);
}
static bool drvCacheLoad(sqlite3* db) {
    DrvCache c;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT key, vendor, model, type, prio, trunc FROM drive_model", -1, &st, nullptr) != SQLITE_OK) return false;
    while (sqlite3_step(st) == SQLITE_ROW) {
        auto txt = [&](int i) { const unsigned char* p = sqlite3_column_text(st, i); return p ? string((const char*)p) : string(); };
        string key = txt(0), vendor = txt(1), model = txt(2), type = txt(3);
        int prio = sqlite3_column_int(st, 4);
        bool trunc = sqlite3_column_int(st, 5) != 0;
        char t = (type == "SSD") ? 'S' : 'H';
        string vk = drvNorm(vendor);
        if (vk.size() >= 2) c.vendors.insert(vk);
        c.models++;
        if (trunc) {
            if (key.size() >= 6) c.prefixes.emplace_back(key, t, prio);
            continue;
        }
        string nocap = drvNorm(drvStripCapacity(model));
        drvPut(c.exact, key, t, prio);
        drvPut(c.exact, nocap, t, prio);
        if (!vk.empty()) { drvPut(c.exact, vk + key, t, prio); drvPut(c.exact, vk + nocap, t, prio); }
        drvPutBase(c.base, drvBaseKey(model), t, prio);
    }
    sqlite3_finalize(st);
    static const char* extra[] = {"westerndigital", "wdc", "seagate", "samsung", "hitachi", "hgst", "toshiba", "fujitsu", "maxtor",
        "kingston", "crucial", "micron", "intel", "sandisk", "adata", "ocz", "corsair", "plextor", "transcend", "smartbuy",
        "siliconpower", "skhynix", "hynix", "apacer", "gigabyte", "teamgroup", "liteon", "patriot", "pny", "kioxia", "phison",
        "netac", "goodram", "apple", "quantum", "lexar", "mushkin", "innodisk", "hikvision", "kingspec", "verbatim", "sabrent",
        "addlink", "inland", "ibm", "hpe", "spcc", "dell", "lenovo", "asus", "msi", "zotac", "colorful", "zhitai", "wd"};
    for (const char* v : extra) c.vendors.insert(v);

    if (sqlite3_prepare_v2(db, "SELECT regex, type FROM drive_pattern ORDER BY ord", -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            const unsigned char* r = sqlite3_column_text(st, 0);
            const unsigned char* ty = sqlite3_column_text(st, 1);
            if (!r) continue;
            DrvCompiled p;
            p.src = (const char*)r;
            p.type = (ty && string((const char*)ty) == "SSD") ? 'S' : 'H';
            p.lit = drvLiteralPrefix(p.src);
            c.patterns.push_back(std::move(p));
        }
        sqlite3_finalize(st);
    }
    c.loaded = true;
    lock_guard<mutex> g(gDrvMtx);
    gDrv = std::move(c);
    return true;
}
static size_t drvCacheModels() { lock_guard<mutex> g(gDrvMtx); return gDrv.models; }

struct DrvHit { string type; string how; };
static string drvTypeName(char t) { return t == 'S' ? "SSD" : t == 'H' ? "HDD" : ""; }

static DrvHit drvLookup(const string& modelRaw) {
    DrvHit hit;
    string s = drvTrim(modelRaw);
    for (const char* pre : {"nvme ", "ata ", "scsi ", "sata ", "usb "}) {
        if (drvLowerAscii(s).rfind(pre, 0) == 0) { s = drvTrim(s.substr(strlen(pre))); break; }
    }
    if (drvNorm(s).size() < 3) return hit;

    lock_guard<mutex> g(gDrvMtx);
    if (!gDrv.loaded) return hit;

    string full = drvNorm(s), nocapS = drvStripCapacity(s), nocap = drvNorm(nocapS);
    auto stripVendor = [&](const string& k) {
        size_t best = 0;
        for (const string& v : gDrv.vendors)
            if (v.size() > best && k.size() >= v.size() + 3 && k.compare(0, v.size(), v) == 0) best = v.size();
        return best ? k.substr(best) : k;
    };
    string nv = stripVendor(full), nvc = stripVendor(nocap);

    for (const string& k : {full, nocap, nv, nvc}) {
        auto it = gDrv.exact.find(k);
        if (it != gDrv.exact.end()) { hit.type = drvTypeName(it->second.first); hit.how = "точное совпадение"; return hit; }
    }
    {
        string vs = s;
        string lowS = drvLowerAscii(s);
        size_t cut = 0;
        for (const string& v : gDrv.vendors) {
            if (v.size() < 2 || lowS.size() < v.size()) continue;
            size_t i = 0, j = 0;
            while (i < lowS.size() && j < v.size()) {
                char ch = lowS[i];
                bool alnum = (ch >= 'a' && ch <= 'z') || drvIsDigit(ch);
                if (!alnum) { i++; continue; }
                if (ch != v[j]) break;
                i++; j++;
            }
            if (j == v.size() && i > cut && i < lowS.size()) cut = i;
        }
        if (cut) vs = drvTrim(s.substr(cut));
        for (const string& cand : {vs, s}) {
            string b = drvBaseKey(cand);
            if (b.empty()) continue;
            auto it = gDrv.base.find(b);
            if (it != gDrv.base.end() && it->second.first != '?') { hit.type = drvTypeName(it->second.first); hit.how = "семейство модели"; return hit; }
        }
    }
    for (const string& k : {nv, nvc, full}) {
        for (const auto& p : gDrv.prefixes)
            if (k.compare(0, get<0>(p).size(), get<0>(p)) == 0) { hit.type = drvTypeName(get<1>(p)); hit.how = "префикс"; return hit; }
    }
    string low = drvLowerAscii(s);
    for (auto& p : gDrv.patterns) {
        if (p.bad) continue;
        if (!p.lit.empty() && low.find(p.lit) == string::npos) continue;
        if (!p.rx) {
            try { p.rx = make_shared<regex>(p.src, regex::ECMAScript | regex::icase | regex::nosubs); }
            catch (...) { p.bad = true; continue; }
        }
        try {
            if (regex_search(s, *p.rx)) { hit.type = drvTypeName(p.type); hit.how = "правило smartmontools"; return hit; }
        } catch (...) {}
    }
    return hit;
}

static const char* DRV_URL_HDD = "https://raw.githubusercontent.com/linuxhw/DiskList/master/hdd/by_id.txt";
static const char* DRV_URL_SSD = "https://raw.githubusercontent.com/linuxhw/DiskList/master/ssd/by_id.txt";
static const char* DRV_URL_NVME = "https://raw.githubusercontent.com/linuxhw/DiskList/master/nvme/by_id.txt";
static const char* DRV_URL_SMART = "https://raw.githubusercontent.com/smartmontools/smartmontools/master/smartmontools/drivedb.h";

static string drvTodayStamp() {
    time_t t = time(nullptr);
    tm tm{};
    localtime_s(&tm, &t);
    char buf[32];
    strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm);
    return buf;
}

static bool drvOpenDb(sqlite3** outDb, string& err) {
    int rc = sqlite3_open(toUtf8(DRVDBFILE).c_str(), outDb);
    if (rc != SQLITE_OK) {
        err = *outDb ? sqlite3_errmsg(*outDb) : "не удалось открыть БД";
        if (*outDb) { sqlite3_close(*outDb); *outDb = nullptr; }
        return false;
    }
    sqlite3_busy_timeout(*outDb, 5000);
    if (!drvDbEnsureSchema(*outDb)) {
        err = sqlite3_errmsg(*outDb);
        sqlite3_close(*outDb);
        *outDb = nullptr;
        return false;
    }
    return true;
}

static void drvEnsureInit() {
    if (drvCacheModels() > 0) return;
    string err;
    sqlite3* db = nullptr;
    if (drvOpenDb(&db, err)) {
        drvCacheLoad(db);
        sqlite3_close(db);
    }
}

static bool drvDownloadUtf8(const string& url, string& outText, string& err) {
    wstring wurl(url.begin(), url.end());
    S ps = PS_TLS +
           L"$u='" + escapePsSingleQuote(wurl) + L"'; "
           L"try { "
           L"  $hdr=@{ 'User-Agent'='Mozilla/5.0 (Windows NT 10.0; Win64; x64) pcbase/1.0' }; "
           L"  $resp = Invoke-WebRequest -Uri $u -UseBasicParsing -TimeoutSec 40 -Headers $hdr; "
           L"  [Console]::OutputEncoding = [System.Text.Encoding]::UTF8; "
           L"  [string]$resp.Content "
           L"} catch { "
           L"  $d = $_.Exception.Message; "
           L"  if ($_.Exception.InnerException) { $d += ' | ' + $_.Exception.InnerException.Message } "
           L"  Write-Output ('ERR:' + $d); exit 1 "
           L"}";
    S wout;
    bool ok = runPs(ps, 50000, wout);
    outText = toUtf8(wout);
    if (!outText.empty() && (unsigned char)outText[0] == 0xEF && outText.size() >= 3 &&
        (unsigned char)outText[1] == 0xBB && (unsigned char)outText[2] == 0xBF) {
        outText.erase(0, 3);
    }
    string low = drvLowerAscii(outText);
    size_t ep = low.find("err:");
    if (ep != string::npos && (ep == 0 || outText[ep - 1] == '\n' || outText[ep - 1] == '\r')) {
        size_t nl = outText.find_first_of("\r\n", ep);
        err = drvTrim(outText.substr(ep + 4, nl == string::npos ? string::npos : nl - (ep + 4)));
        return false;
    }
    if (!ok && drvTrim(outText).empty()) {
        err = "PowerShell не вернул данные (таймаут или нет доступа к сети)";
        return false;
    }
    if (outText.size() < 20) {
        err = "слишком короткий ответ от сервера";
        return false;
    }
    return true;
}

struct DrvUpdateRes {
    int okCount = 0;
    int totalCount = 4;
    size_t modelsTotal = 0;
    S summary;
};

static DrvUpdateRes drvUpdateFromWeb(HWND hw) {
    DrvUpdateRes res;
    error_code ec;
    appendLog(DRVLOGFILE, L"=== Начало обновления базы HDD/SSD hddssd.sqlite3 ===");
    appendLog(DRVLOGFILE, L"Файл БД: " + fs::absolute(DRVDBFILE, ec).wstring());

    string dbErr;
    sqlite3* db = nullptr;
    if (!drvOpenDb(&db, dbErr)) {
        res.summary = L"Ошибка открытия hddssd.sqlite3: " + decode(dbErr);
        appendLog(DRVLOGFILE, res.summary);
        return res;
    }

    string stamp = drvTodayStamp();
    struct SrcItem { const char* name; const char* url; const char* type; const char* iface; int prio; bool isPat; };
    const SrcItem items[4] = {
        {"linuxhw-hdd",  DRV_URL_HDD,   "HDD",  "SATA/ATA", 10, false},
        {"linuxhw-ssd",  DRV_URL_SSD,   "SSD",  "SATA/ATA", 10, false},
        {"linuxhw-nvme", DRV_URL_NVME,  "SSD",  "NVMe",     20, false},
        {"smartmontools",DRV_URL_SMART, "",     "",          0, true}
    };

    for (int i = 0; i < 4; i++) {
        const auto& it = items[i];
        wstring wname(it.name, it.name + strlen(it.name));
        wstring wurl(it.url, it.url + strlen(it.url));
        PostMessageW(hw, WM_STATUS, 0, (LPARAM)new S(L"Обновление HDD/SSD: загрузка " + to_wstring(i + 1) + L"/4 (" + wname + L")..."));
        PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)i, (LPARAM)4);
        appendLog(DRVLOGFILE, L"[" + to_wstring(i + 1) + L"/4] " + wname + L" <- " + wurl);

        string body, dlErr;
        if (!drvDownloadUtf8(it.url, body, dlErr)) {
            appendLog(DRVLOGFILE, L"  ОШИБКА загрузки " + wname + L": " + decode(dlErr));
            continue;
        }

        string storeErr;
        if (!it.isPat) {
            vector<DrvRec> recs;
            size_t cnt = drvParseLinuxhw(body, it.type, it.iface, it.name, it.prio, recs);
            if (cnt < 10) {
                appendLog(DRVLOGFILE, L"  ОШИБКА разбора " + wname + L": получено записей " + to_wstring(cnt));
                continue;
            }
            if (!drvDbReplaceModels(db, it.name, it.url, recs, stamp, storeErr)) {
                appendLog(DRVLOGFILE, L"  ОШИБКА записи в БД (" + wname + L"): " + decode(storeErr));
                continue;
            }
            res.okCount++;
            appendLog(DRVLOGFILE, L"  ОК (" + wname + L"): загружено моделей " + to_wstring(cnt));
        } else {
            vector<DrvPat> pats;
            size_t cnt = drvParseSmartDrivedb(body, pats);
            if (cnt < 20) {
                appendLog(DRVLOGFILE, L"  ОШИБКА разбора " + wname + L": получено правил " + to_wstring(cnt));
                continue;
            }
            if (!drvDbReplacePatterns(db, it.name, it.url, pats, stamp, storeErr)) {
                appendLog(DRVLOGFILE, L"  ОШИБКА записи правил в БД: " + decode(storeErr));
                continue;
            }
            res.okCount++;
            appendLog(DRVLOGFILE, L"  ОК (" + wname + L"): загружено правил " + to_wstring(cnt));
        }
    }

    PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)4, (LPARAM)4);
    drvCacheLoad(db);
    sqlite3_close(db);
    res.modelsTotal = drvCacheModels();

    if (res.okCount > 0) {
        res.summary = L"База HDD/SSD обновлена (источников: " + to_wstring(res.okCount) + L"/4, моделей в кэше: " +
                      to_wstring(res.modelsTotal) + L"). Лог: " + DRVLOGFILE;
    } else {
        res.summary = L"Не удалось обновить базу HDD/SSD из сети. Подробности: " + S(DRVLOGFILE);
    }
    appendLog(DRVLOGFILE, res.summary);
    appendLog(DRVLOGFILE, L"=== Завершение обновления базы HDD/SSD ===");
    return res;
}

S guessDiskType(const S& model, const S& iface = L"", const S& rawDetail = L"") {
    S hint = classifyHddOrSsd(rawDetail + L" " + iface);
    if (!hint.empty()) return hint;

    drvEnsureInit();
    string u8 = toUtf8(trim(model));
    if (!u8.empty()) {
        DrvHit h = drvLookup(u8);
        if (h.type == "SSD") return L"SSD";
        if (h.type == "HDD") return L"HDD";
    }

    S hintModel = classifyHddOrSsd(model);
    if (!hintModel.empty()) return hintModel;
    if (has(iface, L"nvme")) return L"SSD";
    return L"";
}

S formatDiskSize(const S& raw) {
    S t = trim(raw);
    if (t.empty()) return L"";
    double val = 0;
    size_t i = 0;
    while (i < t.size() && (iswdigit(t[i]) || t[i] == L'.' || t[i] == L',')) i++;
    S numStr = t.substr(0, i);
    for (auto& c : numStr) if (c == L',') c = L'.';
    if (!numStr.empty()) val = wcstod(numStr.c_str(), nullptr);
    S unit = trim(t.substr(i));
    S lu = lower(unit);
    if (val > 0) {
        if (lu.rfind(L"tb", 0) == 0 || lu.rfind(L"тб", 0) == 0) {
            double gb = val * 1000.0;
            long igb = (long)(gb + 0.5);
            if (fabs(gb - igb) < 0.05) return to_wstring(igb) + L" ГБ";
            wchar_t b[32]; swprintf(b, 32, L"%.1f ГБ", gb); return b;
        }
        if (lu.rfind(L"gb", 0) == 0 || lu.rfind(L"гб", 0) == 0) {
            long igb = (long)(val + 0.5);
            if (fabs(val - igb) < 0.05) return to_wstring(igb) + L" ГБ";
            wchar_t b[32]; swprintf(b, 32, L"%.1f ГБ", val); return b;
        }
        if (lu.rfind(L"mb", 0) == 0 || lu.rfind(L"мб", 0) == 0) {
            long gb = (long)((val + 512.0) / 1024.0);
            return to_wstring(max<long>(1, gb)) + L" ГБ";
        }
    }
    return t;
}

Pc parseReport(const fs::path& p) {
    Pc r(NF);
    r[F_FILE] = p.filename().wstring();
    r[F_DATE] = fileDate(p);
    S txt = decode(readFile(p));
    wistringstream ss(txt); S line, sec, curKey, curVal;
    map<S, S> kv;
    vector<S> dSum, dPhy, dAta, dAspi, gpus, mons, sysDev;
    vector<pair<S, S>> spd;
    S osProd, osVer, osBuild, osBit;
    auto flushKv = [&]() {
        if (!curKey.empty()) {
            S v = trim(curVal);
            if (sec.find(L"компьютер") != S::npos || sec.find(L"computer") != S::npos) {
                if (curKey.find(L"имя компьютера") != S::npos || curKey.find(L"computer name") != S::npos)
                    { size_t d = v.find(L'.'); r[F_NAME] = upper(d == S::npos ? v : v.substr(0, d)); }
                else if (curKey.find(L"операционная система") != S::npos || curKey.find(L"operating system") != S::npos)
                    r[F_OS] = v;
                else if (curKey.find(L"тип цп") != S::npos || curKey.find(L"cpu type") != S::npos)
                    r[F_CPU] = v;
                else if (curKey.find(L"системная плата") != S::npos || curKey.find(L"motherboard name") != S::npos)
                    r[F_MB] = v;
                else if (curKey.find(L"системная память") != S::npos || curKey.find(L"system memory") != S::npos)
                    r[F_RAMSIZE] = ramGb(v);
                else if (curKey.find(L"видеоадаптер") != S::npos || curKey.find(L"video adapter") != S::npos)
                    gpus.push_back(v);
                else if (curKey.find(L"монитор") != S::npos || curKey.find(L"monitor") != S::npos)
                    mons.push_back(v);
                else if (curKey.find(L"дисковый накопитель") != S::npos || curKey.find(L"disk drive") != S::npos)
                    dSum.push_back(v);
            } else if (sec.find(L"операционная система") != S::npos || sec.find(L"operating system") != S::npos) {
                if (curKey == L"свойства ос" || curKey == L"os properties") {
                    if (r[F_OS].empty()) r[F_OS] = v;
                } else if (curKey.find(L"сведения о версии ос") != S::npos || curKey.find(L"os version info") != S::npos)
                    osVer = v;
                else if (curKey.find(L"сборка ос") != S::npos || curKey.find(L"os build") != S::npos)
                    osBuild = v;
                else if (curKey.find(L"архитектура ос") != S::npos || curKey.find(L"os architecture") != S::npos ||
                         curKey.find(L"разрядность") != S::npos || curKey == L"тип ос" || curKey == L"os type")
                    osBit = v;
                else if (curKey == L"продукт" || curKey == L"product")
                    osProd = v;
            } else if (sec.find(L"системная плата") != S::npos || sec.find(L"motherboard") != S::npos) {
                if (curKey == L"тип цп" || curKey == L"cpu type") { if (r[F_CPU].empty()) r[F_CPU] = v; }
                else if (curKey == L"системная плата" || curKey == L"motherboard name") { if (r[F_MB].empty()) r[F_MB] = v; }
                else if (curKey.find(L"тип шины") != S::npos || curKey.find(L"bus type") != S::npos) {
                    vector<S> ddr;
                    collectDdrTokens(v, ddr);
                    if (!ddr.empty()) r[F_RAMTYPE] = joinList(ddr);
                }
            } else if (sec.find(L"spd") != S::npos) {
                if (curKey.find(L"модуль памяти") != S::npos || curKey.find(L"memory module") != S::npos)
                    spd.push_back({v, L""});
                else if (!spd.empty() && (curKey.find(L"тип памяти") != S::npos || curKey.find(L"memory type") != S::npos ||
                         curKey.find(L"скорость памяти") != S::npos || curKey.find(L"memory speed") != S::npos))
                    spd.back().second += L" " + v;
            } else if (sec.find(L"отображение") != S::npos || sec.find(L"display") != S::npos) {
                if (curKey.find(L"видеоадаптер") != S::npos || curKey.find(L"video adapter") != S::npos)
                    gpus.push_back(v);
                else if (curKey.find(L"монитор") != S::npos || curKey.find(L"monitor") != S::npos)
                    mons.push_back(v);
            } else if (sec.find(L"хранение данных") != S::npos || sec.find(L"storage") != S::npos) {
                if (curKey.find(L"дисковый накопитель") != S::npos || curKey.find(L"disk drive") != S::npos)
                    dPhy.push_back(v);
                else if (curKey.find(L"модель") != S::npos || curKey.find(L"model") != S::npos)
                    dAta.push_back(L"M=" + v);
                else if (curKey.find(L"интерфейс") != S::npos || curKey.find(L"interface") != S::npos)
                    dAta.push_back(L"I=" + v);
                else if (curKey.find(L"тип устройства") != S::npos || curKey.find(L"device type") != S::npos)
                    dAta.push_back(L"T=" + v);
            } else if (sec.find(L"сеть") != S::npos || sec.find(L"network") != S::npos) {
                if ((curKey.find(L"ip") != S::npos || curKey.find(L"tcp/ip") != S::npos) && r[F_IP].empty()) {
                    wregex re(L"\\b(?:\\d{1,3}\\.){3}\\d{1,3}\\b"); wsmatch m;
                    string u = toUtf8(v); smatch sm;
                    if (regex_search(u, sm, re)) {
                        S ip = decode(sm.str());
                        if (ip != L"127.0.0.1" && ip.rfind(L"169.254.", 0) != 0) r[F_IP] = ip;
                    }
                }
            } else if (sec.find(L"устройства") != S::npos || sec.find(L"devices") != S::npos) {
                if (curKey.find(L"монитор") != S::npos || curKey.find(L"monitor") != S::npos)
                    mons.push_back(v);
                else if (curKey.find(L"диск") != S::npos || curKey.find(L"disk") != S::npos || curKey.find(L"nvme") != S::npos)
                    sysDev.push_back(curKey + L" | " + v);
            }
            kv[sec + L"|" + curKey] = v;
        }
        curKey.clear(); curVal.clear();
    };
    while (getline(ss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        S t = trim(line);
        if (t.empty()) { flushKv(); continue; }
        if (t.size() > 4 && t.substr(0, 3) == L"---" && t.substr(t.size() - 3) == L"---") {
            flushKv(); sec = lower(trim(t.substr(3, t.size() - 6))); continue;
        }
        if (t.find_first_not_of(L"-=* ") == S::npos && t.size() >= 3) { flushKv(); continue; }
        size_t c = t.find(L':');
        bool ind = !line.empty() && (line[0] == L' ' || line[0] == L'\t');
        if (c != S::npos && c > 0 && c < 45 && !ind && t.substr(0, 2) != L"\\\\") {
            flushKv(); curKey = lower(trim(t.substr(0, c))); curVal = trim(t.substr(c + 1));
        } else if (!curKey.empty()) curVal += L" " + t;
    }
    flushKv();

    if (r[F_NAME].empty()) {
        S fn = p.stem().wstring(); size_t d = fn.find(L'.');
        r[F_NAME] = upper(d == S::npos ? fn : fn.substr(0, d));
    }

    S osFull = r[F_OS];
    if (!osVer.empty() && !has(osFull, osVer.c_str())) osFull += (osFull.empty() ? L"" : L" ") + osVer;
    if (!osBuild.empty() && !has(osFull, osBuild.c_str())) osFull += (osFull.empty() ? L"" : L" (") + osBuild + (osFull.empty() ? L"" : L")");
    r[F_OS] = osFull;

    S ob = lower(osBit + L" " + osFull);
    if (ob.find(L"64-bit") != S::npos || ob.find(L"x64") != S::npos || ob.find(L"amd64") != S::npos || ob.find(L"64 бит") != S::npos)
        r[F_OSBIT] = L"64-bit";
    else if (ob.find(L"32-bit") != S::npos || ob.find(L"x86") != S::npos || ob.find(L"32 бит") != S::npos)
        r[F_OSBIT] = L"32-bit";

    S vb = osVersionBuild(osFull, osProd);
    if (vb.empty()) vb = osVersionBuild(osVer + L" " + osBuild, osProd);
    r[F_OSBUILD] = vb;

    if (r[F_MB] == L"Unknown") r[F_MB].clear();
    if (r[F_CPU] == L"Unknown") r[F_CPU].clear();
    r[F_SOCKET] = lookupSocketInDb(r[F_CPU]);
    if (r[F_SOCKET].empty()) r[F_SOCKET] = fallbackSocketFromCpu(r[F_CPU]);

    vector<S> spdTypes, spdSpeeds;
    for (auto& sp : spd) {
        S a, b; splitParen(sp.first, a, b);
        S det = b + sp.second;
        vector<S> ddr;
        collectDdrTokens(det, ddr);
        for (auto& d : ddr) if (find(spdTypes.begin(), spdTypes.end(), d) == spdTypes.end()) spdTypes.push_back(d);
        wregex rx(L"\\b(?:DDR\\d*[- ]?|PC\\d*[- ]?)?(\\d{3,4})\\b");
        string u = toUtf8(det); smatch m; string::const_iterator it = u.cbegin();
        while (regex_search(it, u.cend(), m, rx)) {
            S num = decode(m[1].str());
            int v = _wtoi(num.c_str());
            if (v >= 400 && v <= 9000) {
                S spStr = num + L" МГц";
                if (find(spdSpeeds.begin(), spdSpeeds.end(), spStr) == spdSpeeds.end()) spdSpeeds.push_back(spStr);
            }
            it = m.suffix().first;
        }
    }
    if (!spdTypes.empty()) {
        vector<S> curTypes = splitBy(r[F_RAMTYPE], L';');
        for (auto& t : spdTypes) if (find(curTypes.begin(), curTypes.end(), t) == curTypes.end()) curTypes.push_back(t);
        r[F_RAMTYPE] = joinList(curTypes);
    }
    if (r[F_RAMTYPE].empty()) {
        vector<S> ddr;
        collectDdrTokens(r[F_MB] + L" " + r[F_CPU], ddr);
        r[F_RAMTYPE] = joinList(ddr);
    }
    if (!spdSpeeds.empty()) r[F_RAMFREQ] = joinList(spdSpeeds);
    if (!spd.empty()) r[F_RAMSLOTS] = to_wstring(spd.size());

    map<S, S> ataIf;
    {
        S curM, curI, curT;
        auto fl = [&]() {
            if (!curM.empty() && !curI.empty()) {
                S inf = ataIface(curI);
                if (inf == L"SATA" && !curT.empty()) {
                    S dt = classifyHddOrSsd(curT + L" " + curM);
                    if (dt == L"SSD") inf = L"M.2 (SATA)";
                }
                ataIf[normKey(curM)] = inf;
            }
            curM.clear(); curI.clear(); curT.clear();
        };
        for (auto& x : dAta) {
            if (x.rfind(L"M=", 0) == 0) { fl(); curM = x.substr(2); }
            else if (x.rfind(L"I=", 0) == 0) curI = x.substr(2);
            else if (x.rfind(L"T=", 0) == 0) curT = x.substr(2);
        }
        fl();
    }
    vector<S> aspiNvme;
    for (auto& sd : sysDev) {
        if (has(sd, L"nvme")) {
            auto parts = splitBy(sd, L'|');
            if (parts.size() >= 2) {
                S tail = parts[1]; size_t p = tail.find(L'['); if (p != S::npos) tail = tail.substr(0, p);
                aspiNvme.push_back(normKey(tail));
            }
        }
    }

    struct Dk { S iface, model, type, sz; };
    vector<Dk> disks;
    for (auto& raw : dPhy) {
        auto parts = splitBy(raw, L'|');
        S head = parts[0], tail = parts.size() > 1 ? parts[1] : L"";
        size_t br = head.find(L'['); if (br != S::npos) head = trim(head.substr(0, br));
        S m, det; splitParen(head, m, det);
        if (has(m, L"usb") || has(det, L"usb") || has(tail, L"usb") || has(m, L"card") || has(m, L"reader")) continue;
        S sz;
        for (auto& g : splitGaps(tail))
            if ((has(g, L"ГБ") || has(g, L"GB") || has(g, L"ТБ") || has(g, L"TB")) && !has(g, L"/s")) { sz = formatDiskSize(g); break; }
        S inf = resolveIface(L"", m, ataIf, aspiNvme);
        S dt = guessDiskType(m, inf, raw);
        disks.push_back({inf, m, dt, sz});
    }
    if (disks.empty()) {
        for (auto& raw : dSum) {
            S m, det; splitParen(raw, m, det);
            if (has(m, L"usb") || has(det, L"usb")) continue;
            S sz, inf;
            for (auto& pr : splitBy(det, L',')) {
                if (has(pr, L"ГБ") || has(pr, L"GB") || has(pr, L"ТБ") || has(pr, L"TB")) sz = formatDiskSize(pr);
                else if (has(pr, L"sata") || has(pr, L"nvme") || has(pr, L"pci")) inf = diskIface(pr);
            }
            inf = resolveIface(inf, m, ataIf, aspiNvme);
            S dt = guessDiskType(m, inf, raw);
            disks.push_back({inf, m, dt, sz});
        }
    }
    vector<S> vIf, vMod, vType, vSz;
    for (auto& d : disks) {
        if (!d.iface.empty()) vIf.push_back(d.iface);
        if (!d.model.empty()) vMod.push_back(d.model);
        if (!d.type.empty()) vType.push_back(d.type);
        if (!d.sz.empty()) vSz.push_back(d.sz);
    }
    r[F_DISKIF] = joinUniqueList(vIf);
    r[F_DISKMODEL] = joinList(vMod);
    r[F_DISKTYPE] = joinUniqueList(vType);
    r[F_DISKSIZE] = joinList(vSz);
    if (!disks.empty()) r[F_DISKCNT] = to_wstring(disks.size());

    vector<S> gMod, gRam;
    for (auto& raw : gpus) {
        S m, det; splitParen(raw, m, det);
        if (!m.empty() && find(gMod.begin(), gMod.end(), m) == gMod.end()) gMod.push_back(m);
        for (auto& pr : splitBy(det, L','))
            if (has(pr, L"ГБ") || has(pr, L"GB") || has(pr, L"МБ") || has(pr, L"MB")) {
                S g = ramGb(pr);
                if (!g.empty() && find(gRam.begin(), gRam.end(), g) == gRam.end()) gRam.push_back(g);
            }
    }
    r[F_GPU] = joinList(gMod);
    r[F_VRAM] = joinList(gRam);

    vector<Mon> mlist;
    for (auto& raw : mons) {
        S m, det; splitParen(raw, m, det);
        if (m.empty() || has(m, L"default monitor") || has(m, L"generic pnp")) continue;
        S diag, sn;
        for (auto& pr : splitBy(det, L',')) {
            if (has(pr, L"\"") || has(pr, L"дюйм") || has(pr, L"inch")) {
                S d = trim(pr);
                size_t sp = d.find_first_of(L" \"");
                if (sp != S::npos) d = d.substr(0, sp);
                diag = d;
            } else if (has(pr, L"s/n") || has(pr, L"сер")) {
                size_t eq = pr.find_first_of(L":=");
                sn = trim(eq == S::npos ? pr : pr.substr(eq + 1));
            }
        }
        MonInfo mi;
        S dispName = m;
        if (lookupMonitor(m, mi)) {
            dispName = mi.name;
            if (diag.empty() && !mi.diag.empty()) diag = mi.diag;
        }
        mlist.push_back({m, dispName, diag, sn});
    }
    vector<S> mNames, mDiags, mSns;
    for (auto& x : mlist) {
        if (!x.name.empty()) mNames.push_back(x.name);
        if (!x.diag.empty()) mDiags.push_back(x.diag);
        if (!x.sn.empty()) mSns.push_back(x.sn);
    }
    r[F_MONMODEL] = joinList(mNames);
    r[F_MONDIAG] = joinList(mDiags);
    r[F_MONSN] = joinList(mSns);
    return r;
}

// ---------- ping и время работы ПК ----------
S pingHost(const S& host, S& outIp) {
    outIp.clear();
    if (!validHost(host)) return L"нет";
    string u8 = toUtf8(host);
    addrinfo hints{}; hints.ai_family = AF_INET; addrinfo* res = nullptr;
    if (getaddrinfo(u8.c_str(), nullptr, &hints, &res) != 0 || !res) return L"нет";
    in_addr addr = ((sockaddr_in*)res->ai_addr)->sin_addr;
    char ipBuf[INET_ADDRSTRLEN]{};
    inet_ntop(AF_INET, &addr, ipBuf, sizeof ipBuf);
    freeaddrinfo(res);
    S ipW = decode(ipBuf);
    if (ipW.empty() || ipW == L"0.0.0.0") return L"нет";

    HANDLE hIcmp = IcmpCreateFile();
    if (hIcmp == INVALID_HANDLE_VALUE) return L"нет";
    char sendData[32] = "pcbase-ping";
    DWORD replySize = sizeof(ICMP_ECHO_REPLY) + sizeof(sendData) + 16;
    vector<char> replyBuf(replySize);
    DWORD dwRet = IcmpSendEcho(hIcmp, addr.S_un.S_addr, sendData, sizeof(sendData),
                               nullptr, replyBuf.data(), replySize, 1200);
    IcmpCloseHandle(hIcmp);
    if (dwRet > 0) {
        auto* pEcho = (ICMP_ECHO_REPLY*)replyBuf.data();
        if (pEcho->Status == IP_SUCCESS) {
            outIp = ipW;
            return L"в сети (" + to_wstring(pEcho->RoundTripTime) + L" мс) " + nowStr();
        }
    }
    return L"нет";
}

static S formatUptimeDuration(long long totalSec) {
    if (totalSec < 0) return L"";
    long long days = totalSec / 86400;
    long long hours = (totalSec % 86400) / 3600;
    long long mins = (totalSec % 3600) / 60;
    S res;
    if (days > 0) res += to_wstring(days) + L" д ";
    res += to_wstring(hours) + L" ч ";
    res += to_wstring(mins) + L" мин";
    return trim(res);
}

static S queryRemoteUptime(const S& host, const S& knownIp) {
    S target = validHost(host) ? host : (validHost(knownIp) ? knownIp : S());
    if (target.empty()) return L"";
    S ps = L"$ErrorActionPreference='Stop'; "
           L"$bo = $null; "
           L"try { $bo = (Get-CimInstance -ClassName Win32_OperatingSystem -ComputerName '" + escapePsSingleQuote(target) + L"' -OperationTimeoutSec 4).LastBootUpTime } catch {}; "
           L"if (-not $bo) { try { $bo = [Management.ManagementDateTimeConverter]::ToDateTime((Get-WmiObject -Class Win32_OperatingSystem -ComputerName '" + escapePsSingleQuote(target) + L"').LastBootUpTime) } catch {} }; "
           L"if ($bo) { $s = [math]::Max(0, [long](([datetime]::Now - [datetime]$bo).TotalSeconds)); Write-Output ('OK:' + $s); exit 0 } "
           L"exit 1";
    S out;
    if (runPs(ps, 9000, out)) {
        wistringstream ss(out);
        S line;
        while (getline(ss, line)) {
            if (!line.empty() && line.back() == L'\r') line.pop_back();
            line = trim(line);
            if (line.rfind(L"OK:", 0) == 0) {
                long long sec = wcstoll(line.substr(3).c_str(), nullptr, 10);
                return formatUptimeDuration(sec);
            }
        }
    }
    return L"";
}

// ---------- поиск файлов репортов ----------
void collectReports(const fs::path& dir, vector<fs::path>& out) {
    error_code ec;
    if (!fs::exists(dir, ec)) return;
    for (auto& it : fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec)) {
        if (!it.is_regular_file(ec)) continue;
        S ext = lower(it.path().extension().wstring());
        if (ext == L".txt" || ext == L".htm" || ext == L".html" || ext == L".log" || ext.empty())
            out.push_back(it.path());
    }
}

// ---------- выгрузка в Excel (.xlsx через PowerShell + COM Excel или CSV/HTML) ----------
S xmlEsc(const S& s) {
    S r;
    for (wchar_t c : s) {
        if (c == L'&') r += L"&amp;";
        else if (c == L'<') r += L"&lt;";
        else if (c == L'>') r += L"&gt;";
        else if (c == L'"') r += L"&quot;";
        else if ((wchar_t)c >= 0x20 || c == L'\t') r += c;
    }
    return r;
}
S colName(int idx) {
    S r;
    int n = idx;
    while (n >= 0) { r = wchar_t(L'A' + (n % 26)) + r; n = n / 26 - 1; }
    return r;
}
bool writeXlsx(const fs::path& path, const vector<int>& cols, const vector<const Pc*>& rows) {
    error_code ec;
    fs::path tmp = fs::temp_directory_path(ec) / (L"pcbase_xlsx_" + to_wstring(GetCurrentThreadId()) + L"_" + to_wstring(GetTickCount()));
    fs::create_directories(tmp / L"_rels", ec);
    fs::create_directories(tmp / L"xl" / L"_rels", ec);
    fs::create_directories(tmp / L"xl" / L"worksheets", ec);

    {
        ofstream f(tmp / L"[Content_Types].xml", ios::binary);
        f << "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
             "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
             "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
             "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
             "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
             "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
             "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
             "</Types>";
    }
    {
        ofstream f(tmp / L"_rels" / L".rels", ios::binary);
        f << "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
             "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
             "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
             "</Relationships>";
    }
    {
        ofstream f(tmp / L"xl" / L"_rels" / L"workbook.xml.rels", ios::binary);
        f << "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
             "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
             "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
             "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
             "</Relationships>";
    }
    {
        ofstream f(tmp / L"xl" / L"workbook.xml", ios::binary);
        f << "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
             "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
             "<sheets><sheet name=\"PC\" sheetId=\"1\" r:id=\"rId1\"/></sheets>"
             "</workbook>";
    }
    {
        ofstream f(tmp / L"xl" / L"styles.xml", ios::binary);
        f << "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
             "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
             "<fonts count=\"2\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font><font><b/><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts>"
             "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills>"
             "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
             "<cellXfs count=\"2\"><xf xfId=\"0\" fontId=\"0\" applyFont=\"1\"/><xf xfId=\"0\" fontId=\"1\" applyFont=\"1\"/></cellXfs>"
             "</styleSheet>";
    }
    {
        ofstream f(tmp / L"xl" / L"worksheets" / L"sheet1.xml", ios::binary);
        f << "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
             "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
             "<cols>";
        for (size_t c = 0; c < cols.size(); c++) {
            double w = max(10.0, COLW[cols[c]] / 7.5);
            f << "<col min=\"" << (c + 1) << "\" max=\"" << (c + 1) << "\" width=\"" << w << "\" customWidth=\"1\"/>";
        }
        f << "</cols><sheetData>";
        auto writeRow = [&](int rowIdx, int styleId, const function<S(size_t)>& cellVal) {
            f << "<row r=\"" << rowIdx << "\">";
            for (size_t c = 0; c < cols.size(); c++) {
                S v = xmlEsc(cellVal(c));
                f << "<c r=\"" << toUtf8(colName((int)c) + to_wstring(rowIdx)) << "\" s=\"" << styleId << "\" t=\"inlineStr\"><is><t>" << toUtf8(v) << "</t></is></c>";
            }
            f << "</row>";
        };
        writeRow(1, 1, [&](size_t c) { return S(LBL[cols[c]]); });
        for (size_t r = 0; r < rows.size(); r++)
            writeRow((int)r + 2, 0, [&](size_t c) { return (*rows[r])[cols[c]]; });
        f << "</sheetData></worksheet>";
    }

    fs::path absOut = fs::absolute(path, ec);
    fs::remove(absOut, ec);
    fs::path zipTmp = absOut.wstring() + L".zip";
    fs::remove(zipTmp, ec);
    S ps = L"Compress-Archive -Path '" + escapePsSingleQuote(tmp.wstring()) + L"\\*' -DestinationPath '" +
           escapePsSingleQuote(zipTmp.wstring()) + L"' -Force";
    S psOut;
    bool ok = runPs(ps, 30000, psOut);
    if (ok && fs::exists(zipTmp, ec)) {
        fs::rename(zipTmp, absOut, ec);
        ok = !ec && fs::exists(absOut, ec);
    } else ok = false;
    fs::remove_all(tmp, ec);
    fs::remove(zipTmp, ec);
    return ok;
}
void writeCsv(const fs::path& path, const vector<int>& cols, const vector<const Pc*>& rows) {
    ofstream f(path, ios::binary);
    f << "\xEF\xBB\xBF";
    auto cell = [&](const S& v) {
        S s = v;
        size_t p = 0; while ((p = s.find(L'"', p)) != S::npos) { s.insert(p, L"\""); p += 2; }
        return toUtf8(L"\"" + s + L"\"");
    };
    for (size_t c = 0; c < cols.size(); c++) f << (c ? ";" : "") << cell(LBL[cols[c]]);
    f << "\r\n";
    for (auto* pr : rows) {
        for (size_t c = 0; c < cols.size(); c++) f << (c ? ";" : "") << cell((*pr)[cols[c]]);
        f << "\r\n";
    }
}

// ---------- главное окно ----------
struct ColFilter {
    bool allChecked = true;
    set<S> checked;
    bool blankChecked = true;
    S search;
};
static HWND gMain, gList, gStatus, gProg, gFind;
static HFONT gFont;
static HBRUSH gBrHdr, gBrEven, gBrOdd, gBrSel, gBrOff, gBrOn;
static vector<int> shown;
static int sortCol = F_NAME;
static bool sortAsc = true;
static array<ColFilter, NF> colFilters;
static bool periodicPingEnabled = false;
static int periodicPingMinutes = 5;
static atomic<bool> busy{false}, cancelOp{false};
static mutex dbMtx;

bool hasActiveFilter(int col) {
    const auto& cf = colFilters[col];
    return !cf.allChecked || !trim(cf.search).empty();
}
bool anyFilterActive() {
    for (int c = 0; c < NF; c++) if (hasActiveFilter(c)) return true;
    return false;
}
void resetAllFilters() {
    for (int c = 0; c < NF; c++) {
        colFilters[c].allChecked = true;
        colFilters[c].checked.clear();
        colFilters[c].blankChecked = true;
        colFilters[c].search.clear();
    }
}
bool matchCellFilter(int col, const S& val) {
    const auto& cf = colFilters[col];
    S q = lower(trim(cf.search));
    if (!q.empty() && lower(val).find(q) == S::npos) return false;
    if (cf.allChecked) return true;
    S t = trim(val);
    if (t.empty()) return cf.blankChecked;
    return cf.checked.count(val) > 0;
}

void setStatus(const S& s) {
    if (gStatus) SetWindowTextW(gStatus, s.c_str());
}
void refreshList(const S& keepName = L"") {
    wchar_t qBuf[256]{};
    if (gFind) GetWindowTextW(gFind, qBuf, 256);
    S q = lower(trim(qBuf));
    shown.clear();
    lock_guard<mutex> lk(dbMtx);
    for (int i = 0; i < (int)db.size(); i++) {
        bool ok = true;
        for (int c = 0; c < NF; c++) {
            if (!matchCellFilter(c, db[i][c])) { ok = false; break; }
        }
        if (!ok) continue;
        if (!q.empty()) {
            bool hit = false;
            for (int f = 0; f < NF; f++) if (lower(db[i][f]).find(q) != S::npos) { hit = true; break; }
            if (!hit) continue;
        }
        shown.push_back(i);
    }
    if (sortCol >= 0 && sortCol < NF) {
        int sc = sortCol; bool asc = sortAsc;
        sort(shown.begin(), shown.end(), [&](int a, int b) {
            S va = lower(db[a][sc]), vb = lower(db[b][sc]);
            if (va == vb) return a < b;
            return asc ? (va < vb) : (va > vb);
        });
    }
    ListView_SetItemCountEx(gList, (int)shown.size(), LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    InvalidateRect(gList, nullptr, TRUE);
    int selIdx = -1;
    if (!keepName.empty()) {
        for (int k = 0; k < (int)shown.size(); k++)
            if (_wcsicmp(db[shown[k]][F_NAME].c_str(), keepName.c_str()) == 0) { selIdx = k; break; }
    }
    ListView_SetItemState(gList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    if (selIdx >= 0) {
        ListView_SetItemState(gList, selIdx, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(gList, selIdx, FALSE);
    }
    S st = L"Записей: " + to_wstring(shown.size()) + L" из " + to_wstring(db.size());
    if (anyFilterActive()) st += L" (фильтр)";
    if (periodicPingEnabled) st += L" | Авто-ping: каждые " + to_wstring(periodicPingMinutes) + L" мин";
    setStatus(st);
}

void applyPeriodicPingTimer(HWND hw) {
    KillTimer(hw, ID_TIMER_PERIODIC_PING);
    if (periodicPingEnabled) {
        UINT ms = (UINT)max(1, periodicPingMinutes) * 60u * 1000u;
        SetTimer(hw, ID_TIMER_PERIODIC_PING, ms, nullptr);
    }
}

void startPingAll(HWND hw, bool silentAuto = false) {
    if (busy.exchange(true)) {
        if (!silentAuto) MessageBoxW(hw, L"Операция уже выполняется", L"pcbase", MB_ICONINFORMATION);
        return;
    }
    cancelOp = false;
    vector<S> names;
    {
        lock_guard<mutex> lk(dbMtx);
        for (auto& p : db) names.push_back(p[F_NAME]);
    }
    if (names.empty()) { busy = false; return; }
    SendMessageW(gProg, PBM_SETRANGE, 0, MAKELPARAM(0, (int)names.size()));
    SendMessageW(gProg, PBM_SETPOS, 0, 0);
    thread([hw, names, silentAuto]() {
        size_t total = names.size();
        atomic<size_t> done{0}, online{0};
        vector<pair<S, S>> res(total);
        unsigned hwT = thread::hardware_concurrency();
        size_t workers = min<size_t>(total, max<size_t>(4, min<size_t>(32, hwT ? hwT * 4 : 16)));
        atomic<size_t> nextIdx{0};
        auto worker = [&]() {
            for (;;) {
                if (cancelOp.load()) break;
                size_t i = nextIdx.fetch_add(1);
                if (i >= total) break;
                S ip;
                S st = pingHost(names[i], ip);
                res[i] = {st, ip};
                if (st.rfind(L"в сети", 0) == 0) online.fetch_add(1);
                size_t d = done.fetch_add(1) + 1;
                if (d % 4 == 0 || d == total)
                    PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)d, (LPARAM)total);
            }
        };
        vector<thread> pool;
        pool.reserve(workers);
        for (size_t w = 0; w < workers; w++) pool.emplace_back(worker);
        for (auto& th : pool) th.join();
        bool changed = false;
        {
            lock_guard<mutex> lk(dbMtx);
            for (size_t i = 0; i < total; i++) {
                if (res[i].first.empty()) continue;
                int idx = findByName(names[i]);
                if (idx >= 0) {
                    db[idx][F_PING] = res[i].first;
                    if (!res[i].second.empty()) db[idx][F_IP] = res[i].second;
                    changed = true;
                }
            }
            if (changed) saveDb();
        }
        busy = false;
        S msg = (cancelOp ? L"Ping прерван. " : (silentAuto ? L"Авто-ping: " : L"Ping завершён. ")) +
                L"В сети: " + to_wstring(online.load()) + L" из " + to_wstring(total);
        PostMessageW(hw, WM_PING_DONE, 0, (LPARAM)new S(msg));
    }).detach();
}

void startUptimeAll(HWND hw) {
    if (busy.exchange(true)) { MessageBoxW(hw, L"Операция уже выполняется", L"pcbase", MB_ICONINFORMATION); return; }
    cancelOp = false;
    vector<pair<S, S>> targets;
    {
        lock_guard<mutex> lk(dbMtx);
        for (auto& p : db) targets.emplace_back(p[F_NAME], p[F_IP]);
    }
    if (targets.empty()) { busy = false; return; }
    SendMessageW(gProg, PBM_SETRANGE, 0, MAKELPARAM(0, (int)targets.size()));
    SendMessageW(gProg, PBM_SETPOS, 0, 0);
    thread([hw, targets]() {
        size_t total = targets.size();
        atomic<size_t> done{0}, updated{0};
        vector<S> res(total);
        unsigned hwT = thread::hardware_concurrency();
        size_t workers = min<size_t>(total, max<size_t>(2, min<size_t>(12, hwT ? hwT * 2 : 8)));
        atomic<size_t> nextIdx{0};
        auto worker = [&]() {
            for (;;) {
                if (cancelOp.load()) break;
                size_t i = nextIdx.fetch_add(1);
                if (i >= total) break;
                S up = queryRemoteUptime(targets[i].first, targets[i].second);
                res[i] = up;
                if (!up.empty()) updated.fetch_add(1);
                size_t d = done.fetch_add(1) + 1;
                PostMessageW(hw, WM_UPTIME_PROGRESS, (WPARAM)d, (LPARAM)total);
            }
        };
        vector<thread> pool;
        pool.reserve(workers);
        for (size_t w = 0; w < workers; w++) pool.emplace_back(worker);
        for (auto& th : pool) th.join();
        bool changed = false;
        {
            lock_guard<mutex> lk(dbMtx);
            for (size_t i = 0; i < total; i++) {
                if (res[i].empty()) continue;
                int idx = findByName(targets[i].first);
                if (idx >= 0) { db[idx][F_UPTIME] = res[i]; changed = true; }
            }
            if (changed) saveDb();
        }
        busy = false;
        S msg = (cancelOp ? L"Опрос времени работы прерван. " : L"Опрос времени работы завершён. ") +
                L"Обновлено: " + to_wstring(updated.load()) + L" из " + to_wstring(total);
        PostMessageW(hw, WM_UPTIME_DONE, 0, (LPARAM)new S(msg));
    }).detach();
}

void startSocketWebUpdate(HWND hw) {
    if (busy.exchange(true)) { MessageBoxW(hw, L"Операция уже выполняется", L"pcbase", MB_ICONINFORMATION); return; }
    SendMessageW(gProg, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
    SendMessageW(gProg, PBM_SETPOS, 0, 0);
    setStatus(L"Обновление базы сокетов из сети...");
    thread([hw]() {
        SocketWebUpdateResult r = updateSocketsFromWeb(hw);
        reloadSocketCache();
        bool dbChanged = false;
        {
            lock_guard<mutex> lk(dbMtx);
            for (auto& p : db) {
                S sk = lookupSocketInDb(p[F_CPU]);
                if (sk.empty()) sk = fallbackSocketFromCpu(p[F_CPU]);
                if (!sk.empty() && p[F_SOCKET] != sk) { p[F_SOCKET] = sk; dbChanged = true; }
            }
            if (dbChanged) saveDb();
        }
        busy = false;
        S msg = r.summary + (dbChanged ? L" (сокеты в базе ПК пересчитаны)" : L"");
        PostMessageW(hw, WM_SOCKETS_DONE, 0, (LPARAM)new S(msg));
    }).detach();
}

void startDrvDbUpdate(HWND hw) {
    if (busy.exchange(true)) { MessageBoxW(hw, L"Операция уже выполняется", L"pcbase", MB_ICONINFORMATION); return; }
    SendMessageW(gProg, PBM_SETRANGE, 0, MAKELPARAM(0, 4));
    SendMessageW(gProg, PBM_SETPOS, 0, 0);
    setStatus(L"Обновление базы моделей HDD/SSD из сети...");
    thread([hw]() {
        DrvUpdateRes r = drvUpdateFromWeb(hw);
        bool dbChanged = false;
        {
            lock_guard<mutex> lk(dbMtx);
            for (auto& p : db) {
                if (p[F_DISKMODEL].empty()) continue;
                auto mods = splitBy(p[F_DISKMODEL], L';');
                auto ifs = splitBy(p[F_DISKIF], L';');
                vector<S> vType;
                for (size_t k = 0; k < mods.size(); k++) {
                    S inf = k < ifs.size() ? ifs[k] : L"";
                    S dt = guessDiskType(mods[k], inf, L"");
                    if (!dt.empty()) vType.push_back(dt);
                }
                S jt = joinUniqueList(vType);
                if (!jt.empty() && p[F_DISKTYPE] != jt) { p[F_DISKTYPE] = jt; dbChanged = true; }
            }
            if (dbChanged) saveDb();
        }
        busy = false;
        S msg = r.summary + (dbChanged ? L" (типы дисков в базе ПК обновлены)" : L"");
        PostMessageW(hw, WM_DRVDB_DONE, 0, (LPARAM)new S(msg));
    }).detach();
}

// ---------- опрос Active Directory через PowerShell ----------
struct AdQueryResult {
    bool ok = false;
    S errorMsg;
    vector<Pc> entries;
};

static S resolveAdScriptPath() {
    error_code ec;
    fs::path p(cfg.adScript);
    if (p.is_absolute()) return fs::exists(p, ec) ? p.wstring() : S();
    fs::path here = fs::current_path(ec) / p;
    if (fs::exists(here, ec)) return here.wstring();
    wchar_t exeBuf[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exeBuf, MAX_PATH) > 0) {
        fs::path beside = fs::path(exeBuf).parent_path() / p;
        if (fs::exists(beside, ec)) return beside.wstring();
    }
    return S();
}

static S jsonUnescape(const S& s) {
    S r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == L'\\' && i + 1 < s.size()) {
            wchar_t n = s[++i];
            if (n == L'"') r += L'"';
            else if (n == L'\\') r += L'\\';
            else if (n == L'/') r += L'/';
            else if (n == L'b') r += L'\b';
            else if (n == L'f') r += L'\f';
            else if (n == L'n') r += L'\n';
            else if (n == L'r') r += L'\r';
            else if (n == L't') r += L'\t';
            else if (n == L'u' && i + 4 < s.size()) {
                unsigned int cp = 0;
                bool okHex = true;
                for (int k = 1; k <= 4; k++) {
                    wchar_t h = s[i + k];
                    cp <<= 4;
                    if (h >= L'0' && h <= L'9') cp |= (unsigned int)(h - L'0');
                    else if (h >= L'a' && h <= L'f') cp |= (unsigned int)(10 + h - L'a');
                    else if (h >= L'A' && h <= L'F') cp |= (unsigned int)(10 + h - L'A');
                    else { okHex = false; break; }
                }
                if (okHex) { r += (wchar_t)cp; i += 4; }
                else r += n;
            } else r += n;
        } else r += s[i];
    }
    return r;
}

static S extractJsonStringField(const S& obj, const wchar_t* fieldName) {
    S pat = S(L"\"") + fieldName + L"\"";
    size_t p = obj.find(pat);
    if (p == S::npos) return L"";
    p = obj.find(L':', p + pat.size());
    if (p == S::npos) return L"";
    p++;
    while (p < obj.size() && iswspace(obj[p])) p++;
    if (p >= obj.size()) return L"";
    if (obj.compare(p, 4, L"null") == 0) return L"";
    if (obj[p] != L'"') {
        size_t e = obj.find_first_of(L",}", p);
        return clean(obj.substr(p, e == S::npos ? S::npos : e - p));
    }
    p++;
    S raw;
    while (p < obj.size()) {
        if (obj[p] == L'\\' && p + 1 < obj.size()) { raw += obj[p]; raw += obj[p + 1]; p += 2; continue; }
        if (obj[p] == L'"') break;
        raw += obj[p++];
    }
    return clean(jsonUnescape(raw));
}

static vector<Pc> parseAdJsonOutput(const S& rawOut) {
    vector<Pc> out;
    size_t start = rawOut.find(L'[');
    if (start == S::npos) start = rawOut.find(L'{');
    if (start == S::npos) return out;
    S json = rawOut.substr(start);
    size_t pos = 0;
    while (pos < json.size()) {
        size_t obStart = json.find(L'{', pos);
        if (obStart == S::npos) break;
        int depth = 0;
        bool inStr = false;
        size_t obEnd = S::npos;
        for (size_t i = obStart; i < json.size(); i++) {
            wchar_t c = json[i];
            if (c == L'"' && (i == 0 || json[i - 1] != L'\\')) inStr = !inStr;
            if (!inStr) {
                if (c == L'{') depth++;
                else if (c == L'}') {
                    depth--;
                    if (depth == 0) { obEnd = i; break; }
                }
            }
        }
        if (obEnd == S::npos) break;
        S item = json.substr(obStart, obEnd - obStart + 1);
        pos = obEnd + 1;

        S name = upper(extractJsonStringField(item, L"Name"));
        if (name.empty()) name = upper(extractJsonStringField(item, L"ComputerName"));
        if (name.empty()) name = upper(extractJsonStringField(item, L"HostName"));
        if (name.empty()) continue;
        size_t dot = name.find(L'.');
        if (dot != S::npos) name = name.substr(0, dot);

        Pc rec(NF);
        rec[F_NAME] = name;
        rec[F_IP] = extractJsonStringField(item, L"IPv4Address");
        if (rec[F_IP].empty()) rec[F_IP] = extractJsonStringField(item, L"IPAddress");
        rec[F_OS] = extractJsonStringField(item, L"OperatingSystem");
        rec[F_OSBUILD] = extractJsonStringField(item, L"OperatingSystemVersion");
        rec[F_LOC] = extractJsonStringField(item, L"Location");
        rec[F_DEPT] = extractJsonStringField(item, L"Department");
        rec[F_FIO] = extractJsonStringField(item, L"ManagedBy");
        if (rec[F_FIO].empty()) rec[F_FIO] = extractJsonStringField(item, L"UserName");
        rec[F_NOTE] = extractJsonStringField(item, L"Description");
        out.push_back(rec);
    }
    return out;
}

static AdQueryResult runAdLookupScript(const S& filterName = L"") {
    AdQueryResult res;
    S scriptPath = resolveAdScriptPath();
    if (scriptPath.empty()) {
        res.errorMsg = L"Не найден скрипт Active Directory: " + cfg.adScript +
                       L"\nУкажите путь к скрипту в меню «Настройки» или положите файл рядом с pcbase.exe.";
        return res;
    }
    S ps = L"$ErrorActionPreference='Stop'; [Console]::OutputEncoding=[System.Text.Encoding]::UTF8; ";
    if (!trim(filterName).empty())
        ps += L"$FilterName='" + escapePsSingleQuote(trim(filterName)) + L"'; ";
    ps += L"& '" + escapePsSingleQuote(scriptPath) + L"'";
    if (!trim(filterName).empty())
        ps += L" -FilterName $FilterName";
    ps += L" | ConvertTo-Json -Depth 4 -Compress";

    S out;
    bool ok = runPs(ps, 60000, out);
    res.entries = parseAdJsonOutput(out);
    if (!res.entries.empty()) {
        res.ok = true;
        return res;
    }
    if (!ok) {
        S cleanErr = clean(out);
        res.errorMsg = cleanErr.empty()
            ? L"Скрипт Active Directory завершился с ошибкой (проверьте доступ к домену и RSAT/ActiveDirectory)."
            : L"Ошибка выполнения " + cfg.adScript + L":\n" + cleanErr;
        return res;
    }
    res.ok = true;
    return res;
}

static void applyAdEntriesToDb(const vector<Pc>& entries, int& added, int& updated) {
    added = 0;
    updated = 0;
    lock_guard<mutex> lk(dbMtx);
    for (const auto& ad : entries) {
        if (ad[F_NAME].empty()) continue;
        int idx = findByName(ad[F_NAME]);
        if (idx < 0) {
            Pc p(NF);
            p[F_NAME] = ad[F_NAME];
            if (!ad[F_IP].empty()) p[F_IP] = ad[F_IP];
            if (!ad[F_OS].empty()) p[F_OS] = ad[F_OS];
            if (!ad[F_OSBUILD].empty()) p[F_OSBUILD] = ad[F_OSBUILD];
            if (!ad[F_LOC].empty()) p[F_LOC] = ad[F_LOC];
            if (!ad[F_DEPT].empty()) p[F_DEPT] = ad[F_DEPT];
            if (!ad[F_FIO].empty()) p[F_FIO] = ad[F_FIO];
            if (!ad[F_NOTE].empty()) p[F_NOTE] = ad[F_NOTE];
            db.push_back(p);
            added++;
        } else {
            auto fillIfEmpty = [&](int f) {
                if (db[idx][f].empty() && !ad[f].empty()) db[idx][f] = ad[f];
            };
            fillIfEmpty(F_IP);
            fillIfEmpty(F_OS);
            fillIfEmpty(F_OSBUILD);
            fillIfEmpty(F_LOC);
            fillIfEmpty(F_DEPT);
            fillIfEmpty(F_FIO);
            fillIfEmpty(F_NOTE);
            updated++;
        }
    }
    if (added > 0 || updated > 0) {
        sortDbByName();
        saveDb();
    }
}

void startAdSyncAll(HWND hw) {
    if (busy.exchange(true)) { MessageBoxW(hw, L"Операция уже выполняется", L"pcbase", MB_ICONINFORMATION); return; }
    setStatus(L"Запрос данных из Active Directory (" + cfg.adScript + L")...");
    thread([hw]() {
        AdQueryResult r = runAdLookupScript(L"");
        int added = 0, updated = 0;
        if (r.ok && !r.entries.empty()) applyAdEntriesToDb(r.entries, added, updated);
        busy = false;
        S msg;
        if (!r.ok) msg = r.errorMsg;
        else if (r.entries.empty()) msg = L"Active Directory не вернул записей о компьютерах.";
        else msg = L"AD синхронизировано (" + to_wstring(r.entries.size()) + L" ПК): добавлено " +
                   to_wstring(added) + L", дополнено " + to_wstring(updated) + L".";
        PostMessageW(hw, WM_AD_DONE, r.ok ? 1 : 0, (LPARAM)new S(msg));
    }).detach();
}

// ---------- диалог карточки ПК ----------
struct CardCtx { Pc pc; bool isNew; HWND hEd[NF]; int scrollY = 0, maxScroll = 0; };
static LRESULT CALLBACK cardProc(HWND hw, UINT m, WPARAM w, LPARAM l) {
    auto* c = (CardCtx*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    if (m == WM_CREATE) {
        c = (CardCtx*)((CREATESTRUCTW*)l)->lpCreateParams;
        SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)c);
        c->scrollY = 0;
        const int rowH = 30, topY = 12, lx = 14, lw = 195, ex = 216, ew = 420;
        for (int i = 0; i < NF; i++) {
            int y = topY + i * rowH;
            HWND hl = CreateWindowW(L"STATIC", LBL[i], WS_CHILD | WS_VISIBLE, lx, y + 4, lw, 20, hw, 0, 0, 0);
            SendMessageW(hl, WM_SETFONT, (WPARAM)gFont, TRUE);
            DWORD st = WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL;
            if (i == F_FILE) st |= ES_READONLY;
            c->hEd[i] = CreateWindowW(L"EDIT", c->pc[i].c_str(), st, ex, y, ew, 24, hw, (HMENU)(INT_PTR)(100 + i), 0, 0);
            SendMessageW(c->hEd[i], WM_SETFONT, (WPARAM)gFont, TRUE);
        }
        int btnY = topY + NF * rowH + 8;
        int col = 0;
        auto addBtn = [&](int id, const wchar_t* txt, int wBtn = 132) {
            HWND hb = CreateWindowW(L"BUTTON", txt, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                    ex + col * 140, btnY, wBtn, 28, hw, (HMENU)(INT_PTR)id, 0, 0);
            SendMessageW(hb, WM_SETFONT, (WPARAM)gFont, TRUE);
            col++;
        };
        addBtn(1, L"Сохранить", 120);
        addBtn(2, L"Отмена", 100);
        if (!c->isNew) {
            btnY += 36; col = 0;
            addBtn(3, L"Ping", 110);
            addBtn(4, L"Из AD", 110);
            addBtn(5, L"Удалить", 110);
        }
        RECT cr{}; GetClientRect(hw, &cr);
        int totalH = btnY + 42;
        c->maxScroll = max(0, totalH - cr.bottom);
        SCROLLINFO si{}; si.cbSize = sizeof si; si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMin = 0; si.nMax = totalH; si.nPage = cr.bottom; si.nPos = 0;
        SetScrollInfo(hw, SB_VERT, &si, TRUE);
        return 0;
    }
    if (m == WM_SIZE && c) {
        RECT cr{}; GetClientRect(hw, &cr);
        int totalH = 12 + NF * 30 + 8 + (c->isNew ? 42 : 78);
        c->maxScroll = max(0, totalH - cr.bottom);
        if (c->scrollY > c->maxScroll) c->scrollY = c->maxScroll;
        SCROLLINFO si{}; si.cbSize = sizeof si; si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMin = 0; si.nMax = totalH; si.nPage = cr.bottom; si.nPos = c->scrollY;
        SetScrollInfo(hw, SB_VERT, &si, TRUE);
        return 0;
    }
    if (m == WM_VSCROLL && c) {
        RECT cr{}; GetClientRect(hw, &cr);
        int oldY = c->scrollY, step = 30;
        switch (LOWORD(w)) {
            case SB_LINEUP: c->scrollY -= step; break;
            case SB_LINEDOWN: c->scrollY += step; break;
            case SB_PAGEUP: c->scrollY -= max(step, (int)cr.bottom - step); break;
            case SB_PAGEDOWN: c->scrollY += max(step, (int)cr.bottom - step); break;
            case SB_THUMBTRACK: case SB_THUMBPOSITION: c->scrollY = HIWORD(w); break;
        }
        c->scrollY = max(0, min(c->maxScroll, c->scrollY));
        if (c->scrollY != oldY) {
            ScrollWindowEx(hw, 0, oldY - c->scrollY, nullptr, nullptr, nullptr, nullptr, SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
            SetScrollPos(hw, SB_VERT, c->scrollY, TRUE);
            UpdateWindow(hw);
        }
        return 0;
    }
    if (m == WM_MOUSEWHEEL && c) {
        int z = GET_WHEEL_DELTA_WPARAM(w);
        SendMessageW(hw, WM_VSCROLL, MAKEWPARAM(z > 0 ? SB_LINEUP : SB_LINEDOWN, 0), 0);
        return 0;
    }
    if (m == WM_COMMAND && c) {
        int id = LOWORD(w);
        if (id == 1 || id == 3 || id == 4) {
            for (int i = 0; i < NF; i++) {
                int len = GetWindowTextLengthW(c->hEd[i]);
                S v(len + 1, 0);
                GetWindowTextW(c->hEd[i], &v[0], len + 1);
                v.resize(len);
                c->pc[i] = (i == F_NOTE) ? cleanNote(v) : clean(v);
            }
            c->pc[F_NAME] = upper(c->pc[F_NAME]);
            if (c->pc[F_NAME].empty()) { MessageBoxW(hw, L"Укажите имя ПК", L"pcbase", MB_ICONWARNING); return 0; }
            if (c->pc[F_SOCKET].empty()) {
                c->pc[F_SOCKET] = lookupSocketInDb(c->pc[F_CPU]);
                if (c->pc[F_SOCKET].empty()) c->pc[F_SOCKET] = fallbackSocketFromCpu(c->pc[F_CPU]);
            }
            if (id == 3) {
                S ip;
                c->pc[F_PING] = pingHost(c->pc[F_NAME], ip);
                if (!ip.empty()) c->pc[F_IP] = ip;
                SetWindowTextW(c->hEd[F_PING], c->pc[F_PING].c_str());
                SetWindowTextW(c->hEd[F_IP], c->pc[F_IP].c_str());
                return 0;
            }
            if (id == 4) {
                AdQueryResult r = runAdLookupScript(c->pc[F_NAME]);
                if (!r.ok) {
                    MessageBoxW(hw, r.errorMsg.c_str(), L"Active Directory", MB_ICONWARNING);
                    return 0;
                }
                if (r.entries.empty()) {
                    MessageBoxW(hw, (L"Компьютер «" + c->pc[F_NAME] + L"» не найден в Active Directory.").c_str(),
                                L"Active Directory", MB_ICONINFORMATION);
                    return 0;
                }
                const Pc& ad = r.entries[0];
                if (!ad[F_IP].empty()) c->pc[F_IP] = ad[F_IP];
                if (!ad[F_OS].empty()) c->pc[F_OS] = ad[F_OS];
                if (!ad[F_OSBUILD].empty()) c->pc[F_OSBUILD] = ad[F_OSBUILD];
                if (!ad[F_LOC].empty()) c->pc[F_LOC] = ad[F_LOC];
                if (!ad[F_DEPT].empty()) c->pc[F_DEPT] = ad[F_DEPT];
                if (!ad[F_FIO].empty()) c->pc[F_FIO] = ad[F_FIO];
                if (!ad[F_NOTE].empty()) c->pc[F_NOTE] = ad[F_NOTE];
                for (int i = 0; i < NF; i++) SetWindowTextW(c->hEd[i], c->pc[i].c_str());
                MessageBoxW(hw, L"Данные подставлены из Active Directory. Нажмите «Сохранить» для записи в базу.",
                            L"Active Directory", MB_ICONINFORMATION);
                return 0;
            }
            EndDialog(hw, 1);
            return 0;
        }
        if (id == 2) { EndDialog(hw, 0); return 0; }
        if (id == 5) {
            if (MessageBoxW(hw, L"Удалить запись о компьютере из базы?", L"pcbase", MB_YESNO | MB_ICONQUESTION) == IDYES)
                EndDialog(hw, 2);
            return 0;
        }
    }
    if (m == WM_CLOSE) { EndDialog(hw, 0); return 0; }
    return DefWindowProcW(hw, m, w, l);
}
int showCard(HWND owner, Pc& pc, bool isNew) {
    WNDCLASSW wc{}; wc.lpfnWndProc = cardProc; wc.hInstance = GetModuleHandleW(0);
    wc.lpszClassName = L"PcCard"; wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); wc.hCursor = LoadCursorW(0, IDC_ARROW);
    RegisterClassW(&wc);
    CardCtx ctx{pc, isNew, {}};
    EnableWindow(owner, FALSE);
    HWND hw = CreateWindowExW(WS_EX_DLGMODALFRAME, L"PcCard", isNew ? L"Добавить ПК" : (L"Карточка ПК — " + pc[F_NAME]).c_str(),
                            WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VSCROLL | WS_THICKFRAME,
                            CW_USEDEFAULT, CW_USEDEFAULT, 675, min(860, GetSystemMetrics(SM_CYSCREEN) - 60),
                            owner, 0, wc.hInstance, &ctx);
    ShowWindow(hw, SW_SHOW);
    MSG msg; int ret = 0;
    while (IsWindow(hw) && GetMessageW(&msg, 0, 0, 0) > 0) {
        if (msg.hwnd == hw || IsChild(hw, msg.hwnd)) {
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { ret = 0; break; }
            if (msg.message == WM_SYSCOMMAND && (msg.wParam & 0xFFF0) == SC_CLOSE) { ret = 0; break; }
        }
        TranslateMessage(&msg); DispatchMessageW(&msg);
        if (!IsWindow(hw)) break;
        if (msg.message == WM_NULL && msg.wParam == 0xDEAD) { ret = (int)msg.lParam; break; }
    }
    EnableWindow(owner, TRUE); SetForegroundWindow(owner);
    if (IsWindow(hw)) DestroyWindow(hw);
    if (ret == 1) pc = ctx.pc;
    return ret;
}
struct EndDlgHook {
    static LRESULT CALLBACK proc(HWND hw, UINT m, WPARAM w, LPARAM l) {
        if (m == 0x0400 + 99) { PostMessageW(hw, WM_NULL, 0xDEAD, l); return 0; }
        return CallWindowProcW((WNDPROC)GetPropW(hw, L"orig"), hw, m, w, l);
    }
};
#undef EndDialog
#define EndDialog(hw, code) PostMessageW(hw, WM_NULL, 0xDEAD, (LPARAM)(code))

// ---------- выпадающее окно фильтра по столбцу ----------
struct ColFilterPopupCtx {
    int col = -1;
    HWND hEdit = nullptr;
    HWND hChkAll = nullptr;
    HWND hChkBlank = nullptr;
    HWND hList = nullptr;
    HWND hBtnOk = nullptr;
    HWND hBtnReset = nullptr;
    vector<S> allDistinct;
    vector<S> visibleDistinct;
    set<S> tempChecked;
    bool tempAll = true;
    bool tempBlank = true;
    bool closed = false;
};
static HWND gFilterPopup = nullptr;

static void rebuildFilterPopupList(ColFilterPopupCtx* ctx) {
    if (!ctx || !ctx->hList) return;
    int len = GetWindowTextLengthW(ctx->hEdit);
    S q(len + 1, 0);
    GetWindowTextW(ctx->hEdit, &q[0], len + 1);
    q.resize(len);
    q = lower(trim(q));

    ctx->visibleDistinct.clear();
    SendMessageW(ctx->hList, LB_RESETCONTENT, 0, 0);
    for (const auto& v : ctx->allDistinct) {
        if (!q.empty() && lower(v).find(q) == S::npos) continue;
        ctx->visibleDistinct.push_back(v);
        int idx = (int)SendMessageW(ctx->hList, LB_ADDSTRING, 0, (LPARAM)v.c_str());
        bool isChk = ctx->tempAll || (ctx->tempChecked.count(v) > 0);
        SendMessageW(ctx->hList, LB_SETSEL, isChk ? TRUE : FALSE, idx);
    }
    SendMessageW(ctx->hChkAll, BM_SETCHECK, ctx->tempAll ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(ctx->hChkBlank, BM_SETCHECK, ctx->tempBlank ? BST_CHECKED : BST_UNCHECKED, 0);
}

static LRESULT CALLBACK colFilterPopupProc(HWND hw, UINT m, WPARAM w, LPARAM l) {
    auto* ctx = (ColFilterPopupCtx*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    if (m == WM_CREATE) {
        ctx = (ColFilterPopupCtx*)((CREATESTRUCTW*)l)->lpCreateParams;
        SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)ctx);

        const auto& cf = colFilters[ctx->col];
        ctx->tempAll = cf.allChecked;
        ctx->tempChecked = cf.checked;
        ctx->tempBlank = cf.blankChecked;

        set<S> uniq;
        {
            lock_guard<mutex> lk(dbMtx);
            for (const auto& row : db) {
                S t = trim(row[ctx->col]);
                if (!t.empty()) uniq.insert(row[ctx->col]);
            }
        }
        ctx->allDistinct.assign(uniq.begin(), uniq.end());

        HWND hLbl = CreateWindowW(L"STATIC", (S(L"Фильтр: ") + LBL[ctx->col]).c_str(),
                                  WS_CHILD | WS_VISIBLE, 8, 6, 274, 18, hw, 0, 0, 0);
        SendMessageW(hLbl, WM_SETFONT, (WPARAM)gFont, TRUE);

        ctx->hEdit = CreateWindowW(L"EDIT", cf.search.c_str(),
                                   WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                   8, 26, 274, 22, hw, (HMENU)201, 0, 0);
        SendMessageW(ctx->hEdit, WM_SETFONT, (WPARAM)gFont, TRUE);

        ctx->hChkAll = CreateWindowW(L"BUTTON", L"(Выбрать все)",
                                     WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                     8, 52, 135, 20, hw, (HMENU)202, 0, 0);
        SendMessageW(ctx->hChkAll, WM_SETFONT, (WPARAM)gFont, TRUE);

        ctx->hChkBlank = CreateWindowW(L"BUTTON", L"(Пустые)",
                                       WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                       148, 52, 134, 20, hw, (HMENU)203, 0, 0);
        SendMessageW(ctx->hChkBlank, WM_SETFONT, (WPARAM)gFont, TRUE);

        ctx->hList = CreateWindowW(L"LISTBOX", nullptr,
                                   WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_MULTIPLESEL | LBS_NOINTEGRALHEIGHT,
                                   8, 76, 274, 175, hw, (HMENU)204, 0, 0);
        SendMessageW(ctx->hList, WM_SETFONT, (WPARAM)gFont, TRUE);

        ctx->hBtnOk = CreateWindowW(L"BUTTON", L"Применить",
                                    WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                    8, 258, 132, 26, hw, (HMENU)IDOK, 0, 0);
        SendMessageW(ctx->hBtnOk, WM_SETFONT, (WPARAM)gFont, TRUE);

        ctx->hBtnReset = CreateWindowW(L"BUTTON", L"Сбросить",
                                       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                       150, 258, 132, 26, hw, (HMENU)205, 0, 0);
        SendMessageW(ctx->hBtnReset, WM_SETFONT, (WPARAM)gFont, TRUE);

        rebuildFilterPopupList(ctx);
        SetFocus(ctx->hEdit);
        return 0;
    }
    if (m == WM_COMMAND && ctx) {
        int id = LOWORD(w), code = HIWORD(w);
        if (id == 201 && code == EN_CHANGE) {
            rebuildFilterPopupList(ctx);
            return 0;
        }
        if (id == 202) {
            ctx->tempAll = (SendMessageW(ctx->hChkAll, BM_GETCHECK, 0, 0) == BST_CHECKED);
            if (ctx->tempAll) {
                ctx->tempChecked.insert(ctx->allDistinct.begin(), ctx->allDistinct.end());
                ctx->tempBlank = true;
            } else {
                ctx->tempChecked.clear();
            }
            rebuildFilterPopupList(ctx);
            return 0;
        }
        if (id == 203) {
            ctx->tempBlank = (SendMessageW(ctx->hChkBlank, BM_GETCHECK, 0, 0) == BST_CHECKED);
            ctx->tempAll = false;
            SendMessageW(ctx->hChkAll, BM_SETCHECK, BST_UNCHECKED, 0);
            return 0;
        }
        if (id == 204 && code == LBN_SELCHANGE) {
            ctx->tempAll = false;
            SendMessageW(ctx->hChkAll, BM_SETCHECK, BST_UNCHECKED, 0);
            int cnt = (int)SendMessageW(ctx->hList, LB_GETCOUNT, 0, 0);
            for (int i = 0; i < cnt && i < (int)ctx->visibleDistinct.size(); i++) {
                BOOL sel = SendMessageW(ctx->hList, LB_GETSEL, i, 0) > 0;
                if (sel) ctx->tempChecked.insert(ctx->visibleDistinct[i]);
                else ctx->tempChecked.erase(ctx->visibleDistinct[i]);
            }
            return 0;
        }
        if (id == 205) {
            colFilters[ctx->col] = ColFilter{};
            refreshList();
            DestroyWindow(hw);
            return 0;
        }
        if (id == IDOK) {
            int len = GetWindowTextLengthW(ctx->hEdit);
            S q(len + 1, 0);
            GetWindowTextW(ctx->hEdit, &q[0], len + 1);
            q.resize(len);

            auto& cf = colFilters[ctx->col];
            cf.search = trim(q);
            cf.allChecked = ctx->tempAll;
            cf.blankChecked = ctx->tempBlank;
            cf.checked = ctx->tempChecked;
            if (!cf.allChecked && cf.checked.empty() && !cf.blankChecked && trim(cf.search).empty())
                cf.allChecked = true;
            refreshList();
            DestroyWindow(hw);
            return 0;
        }
        if (id == IDCANCEL) {
            DestroyWindow(hw);
            return 0;
        }
    }
    if (m == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE) {
        DestroyWindow(hw);
        return 0;
    }
    if (m == WM_DESTROY) {
        if (gFilterPopup == hw) gFilterPopup = nullptr;
        delete ctx;
        return 0;
    }
    return DefWindowProcW(hw, m, w, l);
}

static void openColumnFilterPopup(HWND owner, int col, POINT screenPt) {
    if (col < 0 || col >= NF) return;
    if (gFilterPopup && IsWindow(gFilterPopup)) DestroyWindow(gFilterPopup);

    WNDCLASSW wc{};
    wc.lpfnWndProc = colFilterPopupProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"PcColFilterPopup";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);

    auto* ctx = new ColFilterPopupCtx;
    ctx->col = col;
    int wPop = 292, hPop = 294;
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int x = max(4, min(sw - wPop - 4, (int)screenPt.x));
    int y = max(4, min(sh - hPop - 4, (int)screenPt.y));

    gFilterPopup = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"PcColFilterPopup", L"",
                                   WS_POPUP | WS_BORDER, x, y, wPop, hPop, owner, nullptr, wc.hInstance, ctx);
    ShowWindow(gFilterPopup, SW_SHOW);
    UpdateWindow(gFilterPopup);
}

// ---------- редактор ячейки с переносом строк ----------
struct EditCtx {
    int row, col; S orig; bool done = false, commit = false;
    HWND hEdit, hBar, hBtnOk, hBtnCancel, hBtnClear;
    int scrollY = 0, maxScroll = 0, textH = 0;
};
static LRESULT CALLBACK editProc(HWND hw, UINT m, WPARAM w, LPARAM l) {
    auto* d = (EditCtx*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    if (m == WM_CREATE) {
        d = (EditCtx*)((CREATESTRUCTW*)l)->lpCreateParams;
        SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)d);
        d->hBar = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 34, hw, 0, 0, 0);
        d->hBtnOk = CreateWindowW(L"BUTTON", L"Сохранить (Ctrl+Enter)", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 6, 4, 155, 26, hw, (HMENU)1, 0, 0);
        d->hBtnClear = CreateWindowW(L"BUTTON", L"Очистить", WS_CHILD | WS_VISIBLE, 167, 4, 85, 26, hw, (HMENU)3, 0, 0);
        d->hBtnCancel = CreateWindowW(L"BUTTON", L"Отмена (Esc)", WS_CHILD | WS_VISIBLE, 258, 4, 105, 26, hw, (HMENU)2, 0, 0);
        for (HWND hb : {d->hBtnOk, d->hBtnClear, d->hBtnCancel}) SendMessageW(hb, WM_SETFONT, (WPARAM)gFont, TRUE);

        S initTxt = d->orig;
        if (d->col == F_NOTE) {
            size_t p = 0;
            while ((p = initTxt.find(L" / ", p)) != S::npos) { initTxt.replace(p, 3, L"\r\n"); p += 2; }
        }
        d->hEdit = CreateWindowExW(0, L"EDIT", initTxt.c_str(),
                                   WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL,
                                   0, 34, 10, 10, hw, (HMENU)10, 0, 0);
        SendMessageW(d->hEdit, WM_SETFONT, (WPARAM)gFont, TRUE);
        SendMessageW(d->hEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(8, 8));
        SendMessageW(d->hEdit, EM_SETSEL, initTxt.size(), initTxt.size());
        return 0;
    }
    if (m == WM_SIZE && d) {
        RECT cr{}; GetClientRect(hw, &cr);
        int barH = 34;
        MoveWindow(d->hBar, 0, 0, cr.right, barH, TRUE);
        HDC hdc = GetDC(d->hEdit);
        HFONT oldF = (HFONT)SelectObject(hdc, gFont);
        int len = GetWindowTextLengthW(d->hEdit);
        S cur(len + 1, 0);
        GetWindowTextW(d->hEdit, &cur[0], len + 1);
        cur.resize(len);
        RECT rcCalc{0, 0, max<long>(40, (long)cr.right - 24), 0};
        DrawTextW(hdc, cur.empty() ? L" " : cur.c_str(), -1, &rcCalc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(hdc, oldF);
        ReleaseDC(d->hEdit, hdc);
        int lineH = 20;
        int contentH = max<long>(80, (long)rcCalc.bottom + lineH * 2);
        d->textH = contentH;
        d->maxScroll = max<long>(0, contentH - (cr.bottom - barH));
        if (d->scrollY > d->maxScroll) d->scrollY = d->maxScroll;
        MoveWindow(d->hEdit, 0, barH - d->scrollY, cr.right, contentH, TRUE);
        SCROLLINFO si{}; si.cbSize = sizeof si; si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMin = 0; si.nMax = contentH; si.nPage = max<long>(1, (long)cr.bottom - barH); si.nPos = d->scrollY;
        SetScrollInfo(hw, SB_VERT, &si, TRUE);
        return 0;
    }
    if (m == WM_VSCROLL && d) {
        RECT cr{}; GetClientRect(hw, &cr);
        int barH = 34, viewH = max<long>(1, (long)cr.bottom - barH), step = 24;
        switch (LOWORD(w)) {
            case SB_LINEUP: d->scrollY -= step; break;
            case SB_LINEDOWN: d->scrollY += step; break;
            case SB_PAGEUP: d->scrollY -= viewH; break;
            case SB_PAGEDOWN: d->scrollY += viewH; break;
            case SB_THUMBTRACK: case SB_THUMBPOSITION: d->scrollY = HIWORD(w); break;
        }
        d->scrollY = max<long>(0, min<long>(d->maxScroll, d->scrollY));
        MoveWindow(d->hEdit, 0, barH - d->scrollY, cr.right, d->textH, TRUE);
        SetScrollPos(hw, SB_VERT, d->scrollY, TRUE);
        return 0;
    }
    if (m == WM_MOUSEWHEEL && d) {
        int z = GET_WHEEL_DELTA_WPARAM(w);
        SendMessageW(hw, WM_VSCROLL, MAKEWPARAM(z > 0 ? SB_LINEUP : SB_LINEDOWN, 0), 0);
        return 0;
    }
    if (m == WM_COMMAND && d) {
        int id = LOWORD(w), code = HIWORD(w);
        if (id == 1) { d->commit = true; d->done = true; return 0; }
        if (id == 2) { d->commit = false; d->done = true; return 0; }
        if (id == 3) { SetWindowTextW(d->hEdit, L""); SetFocus(d->hEdit); return 0; }
        if (id == 10 && code == EN_CHANGE) {
            RECT cr{}; GetClientRect(hw, &cr);
            SendMessageW(hw, WM_SIZE, 0, MAKELPARAM(cr.right, cr.bottom));
        }
    }
    if (m == WM_CTLCOLORSTATIC && d && (HWND)l == d->hBar) {
        SetBkColor((HDC)w, GetSysColor(COLOR_BTNFACE));
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    }
    if (m == WM_CLOSE && d) { d->commit = false; d->done = true; return 0; }
    return DefWindowProcW(hw, m, w, l);
}
void editCell(int row, int col) {
    if (row < 0 || row >= (int)shown.size() || col < 0 || col >= NF || col == F_FILE) return;
    int idx = shown[row];
    RECT rc{};
    if (!ListView_GetSubItemRect(gList, row, col, LVIR_BOUNDS, &rc)) return;
    MapWindowPoints(gList, gMain, (POINT*)&rc, 2);
    RECT mrc{}; GetClientRect(gMain, &mrc);
    int w = max(375, min((int)(rc.right - rc.left), (int)mrc.right - 20));
    int h = max(150, min(320, (int)(rc.bottom - rc.top) * 4 + 34));
    int x = max(10, min((int)rc.left, (int)mrc.right - w - 10));
    int y = max(10, min((int)rc.top, (int)mrc.bottom - h - 30));
    WNDCLASSW wc{}; wc.lpfnWndProc = editProc; wc.hInstance = GetModuleHandleW(0);
    wc.lpszClassName = L"PcCellPop"; wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); wc.hCursor = LoadCursorW(0, IDC_ARROW);
    RegisterClassW(&wc);
    EditCtx ctx{row, col, db[idx][col], false, false, 0, 0, 0, 0, 0, 0, 0, 0};
    HWND pop = CreateWindowExW(WS_EX_TOOLWINDOW, L"PcCellPop", L"", WS_POPUP | WS_BORDER | WS_VSCROLL | WS_THICKFRAME,
                             x, y, w, h, gMain, 0, wc.hInstance, &ctx);
    ShowWindow(pop, SW_SHOW);
    SetFocus(ctx.hEdit);
    EnableWindow(gList, FALSE);
    MSG msg;
    while (!ctx.done && GetMessageW(&msg, 0, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN) {
            if (msg.wParam == VK_ESCAPE) { ctx.commit = false; ctx.done = true; break; }
            if (msg.wParam == VK_RETURN && (GetKeyState(VK_CONTROL) & 0x8000)) { ctx.commit = true; ctx.done = true; break; }
        }
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    EnableWindow(gList, TRUE); SetForegroundWindow(gMain);
    S val;
    if (ctx.commit) {
        int len = GetWindowTextLengthW(ctx.hEdit);
        val.resize(len + 1); GetWindowTextW(ctx.hEdit, &val[0], len + 1); val.resize(len);
        val = (col == F_NOTE) ? cleanNote(val) : clean(val);
        if (col == F_NAME) val = upper(val);
    }
    DestroyWindow(pop);
    if (ctx.commit) {
        lock_guard<mutex> lk(dbMtx);
        db[idx][col] = val;
        if (col == F_CPU) {
            S sk = lookupSocketInDb(val);
            if (sk.empty()) sk = fallbackSocketFromCpu(val);
            db[idx][F_SOCKET] = sk;
        }
        saveDb();
    }
    refreshList(db[idx][F_NAME]);
}

// ---------- диалог выгрузки в Excel / CSV ----------
struct ExpCtx {
    bool ch[NF];
    HWND hCh[NF]{};
    bool allRows = true;
    int fmt = 0; // 0 = xlsx, 1 = csv
    bool ok = false;
};
static LRESULT CALLBACK expProc(HWND hw, UINT m, WPARAM w, LPARAM l) {
    auto* c = (ExpCtx*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    if (m == WM_CREATE) {
        c = (ExpCtx*)((CREATESTRUCTW*)l)->lpCreateParams;
        SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)c);
        auto mk = [&](DWORD st, const wchar_t* t, int x, int y, int wBtn, int hBtn, int id) {
            HWND h = CreateWindowW(L"BUTTON", t, WS_CHILD | WS_VISIBLE | st, x, y, wBtn, hBtn, hw, (HMENU)(INT_PTR)id, 0, 0);
            SendMessageW(h, WM_SETFONT, (WPARAM)gFont, TRUE); return h;
        };
        mk(BS_PUSHBUTTON, L"Выбрать все", 14, 10, 115, 24, 10);
        mk(BS_PUSHBUTTON, L"Снять все", 135, 10, 115, 24, 11);
        mk(BS_PUSHBUTTON, L"Кратко", 256, 10, 95, 24, 12);
        mk(BS_PUSHBUTTON, L"Оборудование", 357, 10, 115, 24, 13);

        int cols = 2, rows = (NF + 1) / 2;
        for (int i = 0; i < NF; i++) {
            int col = i / rows, r = i % rows;
            c->hCh[i] = mk(BS_AUTOCHECKBOX, LBL[i], 14 + col * 245, 42 + r * 22, 238, 20, 100 + i);
            SendMessageW(c->hCh[i], BM_SETCHECK, c->ch[i] ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        int baseY = 42 + rows * 22 + 8;
        HWND r1 = CreateWindowW(L"BUTTON", (L"Выгружать все компьютеры (" + to_wstring(db.size()) + L")").c_str(),
                                WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP, 14, baseY, 245, 22, hw, (HMENU)20, 0, 0);
        SendMessageW(r1, WM_SETFONT, (WPARAM)gFont, TRUE);
        HWND r2 = CreateWindowW(L"BUTTON", (L"Только отфильтрованные (" + to_wstring(shown.size()) + L")").c_str(),
                                WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON, 265, baseY, 245, 22, hw, (HMENU)21, 0, 0);
        SendMessageW(r2, WM_SETFONT, (WPARAM)gFont, TRUE);
        SendMessageW(c->allRows ? r1 : r2, BM_SETCHECK, BST_CHECKED, 0);

        baseY += 26;
        HWND f1 = CreateWindowW(L"BUTTON", L"Excel (.xlsx)",
                                WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP, 14, baseY, 130, 22, hw, (HMENU)22, 0, 0);
        SendMessageW(f1, WM_SETFONT, (WPARAM)gFont, TRUE);
        HWND f2 = CreateWindowW(L"BUTTON", L"CSV (.csv, UTF-8)",
                                WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON, 150, baseY, 160, 22, hw, (HMENU)23, 0, 0);
        SendMessageW(f2, WM_SETFONT, (WPARAM)gFont, TRUE);
        SendMessageW(c->fmt == 0 ? f1 : f2, BM_SETCHECK, BST_CHECKED, 0);

        baseY += 30;
        mk(BS_DEFPUSHBUTTON, L"Выгрузить...", 14, baseY, 130, 28, 1);
        mk(BS_PUSHBUTTON, L"Отмена", 152, baseY, 100, 28, 2);
        return 0;
    }
    if (m == WM_COMMAND && c) {
        int id = LOWORD(w);
        auto setPreset = [&](const initializer_list<int>& on) {
            for (int i = 0; i < NF; i++) { c->ch[i] = false; SendMessageW(c->hCh[i], BM_SETCHECK, BST_UNCHECKED, 0); }
            for (int i : on) { c->ch[i] = true; SendMessageW(c->hCh[i], BM_SETCHECK, BST_CHECKED, 0); }
        };
        if (id == 10) for (int i = 0; i < NF; i++) { c->ch[i] = true; SendMessageW(c->hCh[i], BM_SETCHECK, BST_CHECKED, 0); }
        else if (id == 11) setPreset({});
        else if (id == 12) setPreset({F_NAME, F_DEPT, F_FIO, F_LOC, F_IP, F_CPU, F_SOCKET, F_RAMSIZE, F_DISKTYPE, F_MONMODEL, F_OS, F_PING});
        else if (id == 13) setPreset({F_NAME, F_CPU, F_SOCKET, F_MB, F_RAMTYPE, F_RAMSIZE, F_RAMFREQ, F_RAMSLOTS,
                                       F_DISKIF, F_DISKMODEL, F_DISKTYPE, F_DISKSIZE, F_DISKCNT, F_GPU, F_VRAM,
                                       F_MONMODEL, F_MONDIAG, F_MONSN, F_OS, F_OSBIT, F_OSBUILD});
        else if (id == 20) c->allRows = true;
        else if (id == 21) c->allRows = false;
        else if (id == 22) c->fmt = 0;
        else if (id == 23) c->fmt = 1;
        else if (id >= 100 && id < 100 + NF) c->ch[id - 100] = (SendMessageW(c->hCh[id - 100], BM_GETCHECK, 0, 0) == BST_CHECKED);
        else if (id == 1) {
            if (!any_of(begin(c->ch), end(c->ch), [](bool x) { return x; })) {
                MessageBoxW(hw, L"Выберите хотя бы один столбец", L"pcbase", MB_ICONWARNING); return 0;
            }
            c->ok = true; EndDialog(hw, 1); return 0;
        } else if (id == 2) { EndDialog(hw, 0); return 0; }
    }
    if (m == WM_CLOSE) { EndDialog(hw, 0); return 0; }
    return DefWindowProcW(hw, m, w, l);
}
void doExport(HWND owner) {
    WNDCLASSW wc{}; wc.lpfnWndProc = expProc; wc.hInstance = GetModuleHandleW(0);
    wc.lpszClassName = L"PcExpDlg"; wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); wc.hCursor = LoadCursorW(0, IDC_ARROW);
    RegisterClassW(&wc);
    ExpCtx ctx;
    for (int i = 0; i < NF; i++) ctx.ch[i] = true;
    ctx.allRows = shown.size() == db.size();
    EnableWindow(owner, FALSE);
    int rows = (NF + 1) / 2;
    int hDlg = 42 + rows * 22 + 8 + 26 + 30 + 28 + 42;
    HWND hw = CreateWindowExW(WS_EX_DLGMODALFRAME, L"PcExpDlg", L"Выгрузка в Excel / CSV",
                            WS_POPUP | WS_CAPTION | WS_SYSMENU,
                            CW_USEDEFAULT, CW_USEDEFAULT, 520, hDlg, owner, 0, wc.hInstance, &ctx);
    ShowWindow(hw, SW_SHOW);
    MSG msg;
    while (IsWindow(hw) && GetMessageW(&msg, 0, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { ctx.ok = false; break; }
        if (msg.message == WM_SYSCOMMAND && (msg.wParam & 0xFFF0) == SC_CLOSE) { ctx.ok = false; break; }
        TranslateMessage(&msg); DispatchMessageW(&msg);
        if (msg.message == WM_NULL && msg.wParam == 0xDEAD) break;
    }
    EnableWindow(owner, TRUE); SetForegroundWindow(owner);
    if (IsWindow(hw)) DestroyWindow(hw);
    if (!ctx.ok) return;

    vector<int> cols;
    for (int i = 0; i < NF; i++) if (ctx.ch[i]) cols.push_back(i);
    vector<const Pc*> rowsPtr;
    {
        lock_guard<mutex> lk(dbMtx);
        if (ctx.allRows) for (auto& p : db) rowsPtr.push_back(&p);
        else for (int idx : shown) rowsPtr.push_back(&db[idx]);
    }
    wchar_t fn[MAX_PATH]{};
    wcscpy_s(fn, ctx.fmt == 0 ? L"pcbase.xlsx" : L"pcbase.csv");
    OPENFILENAMEW ofn{}; ofn.lStructSize = sizeof ofn; ofn.hwndOwner = owner;
    ofn.lpstrFilter = ctx.fmt == 0 ? L"Excel (*.xlsx)\0*.xlsx\0Все файлы\0*.*\0" : L"CSV (*.csv)\0*.csv\0Все файлы\0*.*\0";
    ofn.lpstrFile = fn; ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = ctx.fmt == 0 ? L"xlsx" : L"csv";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) return;

    if (ctx.fmt == 0) {
        setStatus(L"Формирование .xlsx...");
        if (writeXlsx(fn, cols, rowsPtr)) {
            setStatus(S(L"Выгружено в ") + fn);
            MessageBoxW(owner, (S(L"Готово:\n") + fn).c_str(), L"pcbase", MB_ICONINFORMATION);
        } else {
            fs::path csvFallback = fs::path(fn).replace_extension(L".csv");
            writeCsv(csvFallback, cols, rowsPtr);
            setStatus(S(L"Сохранено в CSV: ") + csvFallback.wstring());
            MessageBoxW(owner, (L"Не удалось упаковать .xlsx, данные сохранены в CSV:\n" + csvFallback.wstring()).c_str(),
                        L"pcbase", MB_ICONWARNING);
        }
    } else {
        writeCsv(fn, cols, rowsPtr);
        setStatus(S(L"Выгружено в ") + fn);
        MessageBoxW(owner, (S(L"Готово:\n") + fn).c_str(), L"pcbase", MB_ICONINFORMATION);
    }
}

// ---------- диалог настроек ----------
struct CfgCtx {
    S rep, scr, adScr;
    bool autoPing;
    int pingMin;
    bool ok = false;
    HWND eRep, eScr, eAdScr, cAutoPing, ePingMin;
};
static LRESULT CALLBACK cfgProc(HWND hw, UINT m, WPARAM w, LPARAM l) {
    auto* c = (CfgCtx*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    if (m == WM_CREATE) {
        c = (CfgCtx*)((CREATESTRUCTW*)l)->lpCreateParams;
        SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)c);
        auto lbl = [&](const wchar_t* t, int y) {
            HWND h = CreateWindowW(L"STATIC", t, WS_CHILD | WS_VISIBLE, 14, y + 3, 175, 20, hw, 0, 0, 0);
            SendMessageW(h, WM_SETFONT, (WPARAM)gFont, TRUE);
        };
        auto ed = [&](const S& v, int y, int id, int x = 195, int wEd = 330) {
            HWND h = CreateWindowW(L"EDIT", v.c_str(), WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, x, y, wEd, 24, hw, (HMENU)(INT_PTR)id, 0, 0);
            SendMessageW(h, WM_SETFONT, (WPARAM)gFont, TRUE); return h;
        };
        auto btn = [&](const wchar_t* t, int x, int y, int wBtn, int id) {
            HWND h = CreateWindowW(L"BUTTON", t, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, x, y, wBtn, 24, hw, (HMENU)(INT_PTR)id, 0, 0);
            SendMessageW(h, WM_SETFONT, (WPARAM)gFont, TRUE); return h;
        };
        lbl(L"Папка репортов:", 14); c->eRep = ed(c->rep, 14, 10, 195, 290); btn(L"Обзор...", 491, 14, 74, 11);
        lbl(L"Скрипт опроса:", 46); c->eScr = ed(c->scr, 46, 12, 195, 290); btn(L"Файл...", 491, 46, 74, 13);
        lbl(L"Скрипт AD:", 78); c->eAdScr = ed(c->adScr, 78, 14, 195, 290); btn(L"Файл...", 491, 78, 74, 15);

        c->cAutoPing = CreateWindowW(L"BUTTON", L"Периодический авто-ping всех ПК, интервал (мин):",
                                     WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 14, 114, 345, 22, hw, (HMENU)16, 0, 0);
        SendMessageW(c->cAutoPing, WM_SETFONT, (WPARAM)gFont, TRUE);
        SendMessageW(c->cAutoPing, BM_SETCHECK, c->autoPing ? BST_CHECKED : BST_UNCHECKED, 0);
        c->ePingMin = ed(to_wstring(c->pingMin), 113, 17, 365, 65);

        btn(L"ОК", 195, 154, 100, 1);
        btn(L"Отмена", 305, 154, 100, 2);
        return 0;
    }
    if (m == WM_COMMAND && c) {
        int id = LOWORD(w);
        if (id == 11) {
            BROWSEINFOW bi{}; bi.hwndOwner = hw; bi.lpszTitle = L"Выберите папку репортов"; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            if (PIDLIST_ABSOLUTE p = SHBrowseForFolderW(&bi)) {
                wchar_t b[MAX_PATH]{}; SHGetPathFromIDListW(p, b); CoTaskMemFree(p);
                if (*b) SetWindowTextW(c->eRep, b);
            }
        } else if (id == 13 || id == 15) {
            wchar_t fn[MAX_PATH]{};
            GetWindowTextW(id == 13 ? c->eScr : c->eAdScr, fn, MAX_PATH);
            OPENFILENAMEW ofn{}; ofn.lStructSize = sizeof ofn; ofn.hwndOwner = hw;
            ofn.lpstrFilter = id == 13 ? L"Скрипты (*.cmd;*.bat;*.ps1)\0*.cmd;*.bat;*.ps1\0Все файлы\0*.*\0"
                                       : L"PowerShell (*.ps1)\0*.ps1\0Все файлы\0*.*\0";
            ofn.lpstrFile = fn; ofn.nMaxFile = MAX_PATH; ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (GetOpenFileNameW(&ofn)) SetWindowTextW(id == 13 ? c->eScr : c->eAdScr, fn);
        } else if (id == 1) {
            auto getW = [](HWND h) { int n = GetWindowTextLengthW(h); S s(n + 1, 0); GetWindowTextW(h, &s[0], n + 1); s.resize(n); return trim(s); };
            c->rep = getW(c->eRep); c->scr = getW(c->eScr); c->adScr = getW(c->eAdScr);
            c->autoPing = (SendMessageW(c->cAutoPing, BM_GETCHECK, 0, 0) == BST_CHECKED);
            c->pingMin = max(1, min(1440, _wtoi(getW(c->ePingMin).c_str())));
            c->ok = true; EndDialog(hw, 1);
        } else if (id == 2) { EndDialog(hw, 0); }
    }
    if (m == WM_CLOSE) EndDialog(hw, 0);
    return DefWindowProcW(hw, m, w, l);
}
void doCfg(HWND owner) {
    WNDCLASSW wc{}; wc.lpfnWndProc = cfgProc; wc.hInstance = GetModuleHandleW(0);
    wc.lpszClassName = L"PcCfgDlg"; wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); wc.hCursor = LoadCursorW(0, IDC_ARROW);
    RegisterClassW(&wc);
    CfgCtx ctx{cfg.reports, cfg.script, cfg.adScript, periodicPingEnabled, periodicPingMinutes, false, 0, 0, 0, 0, 0};
    EnableWindow(owner, FALSE);
    HWND hw = CreateWindowExW(WS_EX_DLGMODALFRAME, L"PcCfgDlg", L"Настройки",
                            WS_POPUP | WS_CAPTION | WS_SYSMENU,
                            CW_USEDEFAULT, CW_USEDEFAULT, 590, 232, owner, 0, wc.hInstance, &ctx);
    ShowWindow(hw, SW_SHOW);
    MSG msg;
    while (IsWindow(hw) && GetMessageW(&msg, 0, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) break;
        if (msg.message == WM_SYSCOMMAND && (msg.wParam & 0xFFF0) == SC_CLOSE) break;
        TranslateMessage(&msg); DispatchMessageW(&msg);
        if (msg.message == WM_NULL && msg.wParam == 0xDEAD) break;
    }
    EnableWindow(owner, TRUE); SetForegroundWindow(owner);
    if (IsWindow(hw)) DestroyWindow(hw);
    if (ctx.ok) {
        cfg.reports = ctx.rep; cfg.script = ctx.scr; cfg.adScript = ctx.adScr;
        periodicPingEnabled = ctx.autoPing; periodicPingMinutes = ctx.pingMin;
        saveCfg();
        applyPeriodicPingTimer(owner);
        refreshList();
    }
}

// ---------- разбор репортов из папки ----------
void runScan(HWND hw, const fs::path& folder) {
    if (busy.exchange(true)) { MessageBoxW(hw, L"Операция уже выполняется", L"pcbase", MB_ICONINFORMATION); return; }
    cancelOp = false;
    vector<fs::path> files;
    collectReports(folder, files);
    if (files.empty()) {
        busy = false;
        MessageBoxW(hw, (L"В папке «" + folder.wstring() + L"» файлы репортов не найдены").c_str(), L"pcbase", MB_ICONINFORMATION);
        return;
    }
    SendMessageW(gProg, PBM_SETRANGE, 0, MAKELPARAM(0, (int)files.size()));
    SendMessageW(gProg, PBM_SETPOS, 0, 0);
    thread([hw, files]() {
        vector<Pc> parsed;
        parsed.reserve(files.size());
        for (size_t i = 0; i < files.size(); i++) {
            if (cancelOp) break;
            try { parsed.push_back(parseReport(files[i])); } catch (...) {}
            if (i % 5 == 0 || i + 1 == files.size())
                PostMessageW(hw, WM_REPORT_PROGRESS, (WPARAM)(i + 1), (LPARAM)files.size());
        }
        int added = 0, upd = 0;
        {
            lock_guard<mutex> lk(dbMtx);
            for (auto& pr : parsed) {
                if (pr[F_NAME].empty()) continue;
                int idx = findByName(pr[F_NAME]);
                if (idx < 0) { db.push_back(pr); added++; }
                else {
                    for (int f = F_NAME; f < NF; f++) if (!pr[f].empty()) db[idx][f] = pr[f];
                    if (db[idx][F_SOCKET].empty()) {
                        db[idx][F_SOCKET] = lookupSocketInDb(db[idx][F_CPU]);
                        if (db[idx][F_SOCKET].empty()) db[idx][F_SOCKET] = fallbackSocketFromCpu(db[idx][F_CPU]);
                    }
                    upd++;
                }
            }
            sortDbByName();
            saveDb();
        }
        busy = false;
        S msg = (cancelOp ? L"Прервано. " : L"Готово. ") + L"Добавлено: " + to_wstring(added) + L", обновлено: " + to_wstring(upd);
        PostMessageW(hw, WM_REPORT_DONE, 0, (LPARAM)new S(msg));
    }).detach();
}

// ---------- главное окно ----------
enum { ID_ADD = 101, ID_EDIT, ID_DEL, ID_SCAN, ID_SCAN_DIR, ID_RUN_SCR, ID_PING, ID_UPTIME, ID_AD_SYNC,
       ID_SOCK_UPD, ID_DRV_UPD, ID_EXP, ID_CFG, ID_RESET_FLT, ID_FIND = 200, ID_LIST = 300 };

LRESULT CALLBACK wndProc(HWND hw, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_CREATE: {
            gFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            gBrHdr = CreateSolidBrush(RGB(232, 237, 245));
            gBrEven = CreateSolidBrush(RGB(255, 255, 255));
            gBrOdd = CreateSolidBrush(RGB(246, 248, 252));
            gBrSel = CreateSolidBrush(RGB(51, 122, 183));
            gBrOff = CreateSolidBrush(RGB(255, 232, 232));
            gBrOn = CreateSolidBrush(RGB(232, 250, 236));

            auto mkBtn = [&](const wchar_t* t, int id, int x, int y, int wBtn) {
                HWND h = CreateWindowW(L"BUTTON", t, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, x, y, wBtn, 26, hw, (HMENU)(INT_PTR)id, 0, 0);
                SendMessageW(h, WM_SETFONT, (WPARAM)gFont, TRUE); return h;
            };
            int x = 8, y = 6;
            auto rowBtn = [&](const wchar_t* t, int id, int wBtn) {
                mkBtn(t, id, x, y, wBtn);
                x += wBtn + 6;
            };
            rowBtn(L"+ ПК", ID_ADD, 64);
            rowBtn(L"Карточка", ID_EDIT, 86);
            rowBtn(L"Удалить", ID_DEL, 76);
            rowBtn(L"Разобрать репорты", ID_SCAN, 142);
            rowBtn(L"Папка...", ID_SCAN_DIR, 76);
            rowBtn(L"Запуск скрипта", ID_RUN_SCR, 124);
            rowBtn(L"Ping всех", ID_PING, 92);
            rowBtn(L"Время работы", ID_UPTIME, 118);

            x = 8; y = 36;
            rowBtn(L"Синхр. AD", ID_AD_SYNC, 98);
            rowBtn(L"Обн. сокеты", ID_SOCK_UPD, 108);
            rowBtn(L"Обн. HDD/SSD", ID_DRV_UPD, 116);
            rowBtn(L"В Excel", ID_EXP, 82);
            rowBtn(L"Сброс фильтров", ID_RESET_FLT, 126);
            rowBtn(L"Настройки", ID_CFG, 96);

            HWND hFl = CreateWindowW(L"STATIC", L"Поиск:", WS_CHILD | WS_VISIBLE, x + 4, y + 4, 48, 20, hw, 0, 0, 0);
            SendMessageW(hFl, WM_SETFONT, (WPARAM)gFont, TRUE);
            gFind = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, x + 54, y + 1, 220, 24, hw, (HMENU)ID_FIND, 0, 0);
            SendMessageW(gFind, WM_SETFONT, (WPARAM)gFont, TRUE);

            gList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                   WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS,
                                   0, 68, 800, 400, hw, (HMENU)ID_LIST, 0, 0);
            SendMessageW(gList, WM_SETFONT, (WPARAM)gFont, TRUE);
            ListView_SetExtendedListViewStyle(gList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_HEADERDRAGDROP | LVS_EX_DOUBLEBUFFER);
            for (int i = 0; i < NF; i++) {
                LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
                col.fmt = LVCFMT_LEFT; col.cx = COLW[i]; col.pszText = (LPWSTR)LBL[i];
                ListView_InsertColumnW(gList, i, &col);
            }

            gStatus = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, 0, 0, 200, 22, hw, 0, 0, 0);
            SendMessageW(gStatus, WM_SETFONT, (WPARAM)gFont, TRUE);
            gProg = CreateWindowW(PROGRESS_CLASSW, L"", WS_CHILD | WS_VISIBLE, 0, 0, 200, 22, hw, 0, 0, 0);

            migrateOldTsv();
            loadDb();
            refreshList();
            return 0;
        }
        case WM_SIZE: {
            RECT r{}; GetClientRect(hw, &r);
            int sbH = 22, topH = 68;
            int listH = max<long>(60, (long)r.bottom - topH - sbH);
            MoveWindow(gList, 0, topH, r.right, listH, TRUE);
            int pw = min<long>(220, (long)r.right / 4);
            MoveWindow(gStatus, 6, r.bottom - sbH, max<long>(40, (long)r.right - pw - 12), sbH, TRUE);
            MoveWindow(gProg, r.right - pw, r.bottom - sbH + 3, pw - 4, sbH - 6, TRUE);
            return 0;
        }
        case WM_TIMER: {
            if (wParam == ID_TIMER_PERIODIC_PING && periodicPingEnabled && !busy.load())
                startPingAll(hw, true);
            return 0;
        }
        case WM_NOTIFY: {
            auto* nm = (NMHDR*)l;
            if (nm->hwndFrom == gList && nm->code == LVN_GETDISPINFOW) {
                auto* di = (NMLVDISPINFOW*)nm;
                int r = di->item.iItem, c = di->item.iSubItem;
                if (r >= 0 && r < (int)shown.size() && c >= 0 && c < NF) {
                    lock_guard<mutex> lk(dbMtx);
                    di->item.pszText = (LPWSTR)db[shown[r]][c].c_str();
                }
                return 0;
            }
            if (nm->hwndFrom == gList && nm->code == NM_CUSTOMDRAW) {
                auto* cd = (NMLVCUSTOMDRAW*)nm;
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
                if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                    int row = (int)cd->nmcd.dwItemSpec, col = cd->iSubItem;
                    bool sel = (ListView_GetItemState(gList, row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
                    S pingV;
                    {
                        lock_guard<mutex> lk(dbMtx);
                        if (row >= 0 && row < (int)shown.size()) pingV = db[shown[row]][F_PING];
                    }
                    if (sel) {
                        cd->clrText = RGB(255, 255, 255);
                        cd->clrTextBk = RGB(51, 122, 183);
                    } else if (col == F_PING && !pingV.empty()) {
                        bool on = pingV.rfind(L"в сети", 0) == 0;
                        cd->clrText = on ? RGB(15, 110, 45) : RGB(165, 25, 25);
                        cd->clrTextBk = on ? RGB(232, 250, 236) : RGB(255, 232, 232);
                    } else {
                        cd->clrText = RGB(25, 25, 25);
                        cd->clrTextBk = (row % 2 == 0) ? RGB(255, 255, 255) : RGB(246, 248, 252);
                    }
                    return CDRF_NEWFONT;
                }
            }
            if (nm->hwndFrom == gList && nm->code == LVN_COLUMNCLICK) {
                int col = ((NMLISTVIEW*)nm)->iSubItem;
                if (col >= 0 && col < NF) {
                    if (sortCol == col) sortAsc = !sortAsc;
                    else { sortCol = col; sortAsc = true; }
                    refreshList();
                }
                return 0;
            }
            HWND hHdr = ListView_GetHeader(gList);
            if (nm->hwndFrom == hHdr && nm->code == NM_RCLICK) {
                int col = ((NMHEADERW*)nm)->iItem;
                if (col < 0) {
                    POINT pt{}; GetCursorPos(&pt);
                    POINT hpt = pt; ScreenToClient(hHdr, &hpt);
                    HDHITTESTINFO ht{}; ht.pt = hpt;
                    col = (int)SendMessageW(hHdr, HDM_HITTEST, 0, (LPARAM)&ht);
                }
                if (col >= 0 && col < NF) {
                    POINT pt{}; GetCursorPos(&pt);
                    openColumnFilterPopup(hw, col, pt);
                }
                return 0;
            }
            if (nm->hwndFrom == gList && nm->code == NM_DBLCLK) {
                auto* ia = (NMITEMACTIVATE*)nm;
                if (ia->iItem >= 0) editCell(ia->iItem, ia->iSubItem);
                return 0;
            }
            if (nm->hwndFrom == gList && nm->code == NM_RCLICK) {
                auto* ia = (NMITEMACTIVATE*)nm;
                POINT pt; GetCursorPos(&pt);
                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING, ID_EDIT, L"Открыть карточку");
                AppendMenuW(menu, MF_STRING, ID_PING, L"Ping всех");
                AppendMenuW(menu, MF_STRING, ID_UPTIME, L"Время работы ПК");
                AppendMenuW(menu, MF_STRING, ID_AD_SYNC, L"Синхронизировать с AD");
                if (ia->iItem >= 0 && ia->iSubItem >= 0 && ia->iSubItem < NF) {
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, 900 + ia->iSubItem, (S(L"Фильтр по столбцу «") + LBL[ia->iSubItem] + L"»...").c_str());
                }
                if (anyFilterActive()) {
                    AppendMenuW(menu, MF_STRING, ID_RESET_FLT, L"Сбросить все фильтры");
                }
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, ID_DEL, L"Удалить");
                int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hw, 0);
                DestroyMenu(menu);
                if (cmd >= 900 && cmd < 900 + NF) {
                    openColumnFilterPopup(hw, cmd - 900, pt);
                } else if (cmd) {
                    SendMessageW(hw, WM_COMMAND, cmd, 0);
                }
                return 0;
            }
            break;
        }
        case WM_COMMAND: {
            int id = LOWORD(w), code = HIWORD(w);
            if (id == ID_FIND && code == EN_CHANGE) { refreshList(); return 0; }
            if (id == ID_RESET_FLT) { resetAllFilters(); refreshList(); return 0; }
            if (id == ID_ADD) {
                Pc p(NF);
                if (showCard(hw, p, true) == 1) {
                    lock_guard<mutex> lk(dbMtx);
                    int ex = findByName(p[F_NAME]);
                    if (ex >= 0) db[ex] = p; else db.push_back(p);
                    sortDbByName(); saveDb();
                    refreshList(p[F_NAME]);
                }
                return 0;
            }
            if (id == ID_EDIT) {
                int sel = ListView_GetNextItem(gList, -1, LVNI_SELECTED);
                if (sel < 0 || sel >= (int)shown.size()) return 0;
                int idx = shown[sel];
                Pc copy;
                { lock_guard<mutex> lk(dbMtx); copy = db[idx]; }
                int res = showCard(hw, copy, false);
                if (res == 1) {
                    { lock_guard<mutex> lk(dbMtx); db[idx] = copy; sortDbByName(); saveDb(); }
                    refreshList(copy[F_NAME]);
                } else if (res == 2) {
                    { lock_guard<mutex> lk(dbMtx); db.erase(db.begin() + idx); saveDb(); }
                    refreshList();
                }
                return 0;
            }
            if (id == ID_DEL) {
                int sel = ListView_GetNextItem(gList, -1, LVNI_SELECTED);
                if (sel < 0 || sel >= (int)shown.size()) return 0;
                int idx = shown[sel];
                S nm; { lock_guard<mutex> lk(dbMtx); nm = db[idx][F_NAME]; }
                if (MessageBoxW(hw, (L"Удалить " + nm + L" из базы?").c_str(), L"pcbase", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                    { lock_guard<mutex> lk(dbMtx); db.erase(db.begin() + idx); saveDb(); }
                    refreshList();
                }
                return 0;
            }
            if (id == ID_SCAN) { runScan(hw, cfg.reports); return 0; }
            if (id == ID_SCAN_DIR) {
                BROWSEINFOW bi{}; bi.hwndOwner = hw; bi.lpszTitle = L"Папка с репортами AIDA64"; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
                if (PIDLIST_ABSOLUTE p = SHBrowseForFolderW(&bi)) {
                    wchar_t b[MAX_PATH]{}; SHGetPathFromIDListW(p, b); CoTaskMemFree(p);
                    if (*b) runScan(hw, b);
                }
                return 0;
            }
            if (id == ID_RUN_SCR) {
                if (cfg.script.empty()) { MessageBoxW(hw, L"Не указан скрипт в настройках", L"pcbase", MB_ICONWARNING); return 0; }
                fs::path sp(cfg.script);
                S cmd = sp.extension() == L".ps1" ? L"powershell.exe -ExecutionPolicy Bypass -File \"" + sp.wstring() + L"\""
                                                   : L"cmd.exe /c \"" + sp.wstring() + L"\"";
                S dir = sp.has_parent_path() ? sp.parent_path().wstring() : S();
                thread([hw, cmd, dir]() {
                    RunRes r = runScript(cmd, dir, 600000, true, nullptr);
                    S msg = !r.started ? L"Не удалось запустить скрипт"
                                       : r.timeout ? L"Скрипт остановлен по таймауту"
                                       : L"Скрипт завершён (код " + to_wstring(r.code) + L")";
                    PostMessageW(hw, WM_STATUS, 0, (LPARAM)new S(msg));
                }).detach();
                return 0;
            }
            if (id == ID_PING) { startPingAll(hw, false); return 0; }
            if (id == ID_UPTIME) { startUptimeAll(hw); return 0; }
            if (id == ID_AD_SYNC) { startAdSyncAll(hw); return 0; }
            if (id == ID_SOCK_UPD) { startSocketWebUpdate(hw); return 0; }
            if (id == ID_DRV_UPD) { startDrvDbUpdate(hw); return 0; }
            if (id == ID_EXP) { doExport(hw); return 0; }
            if (id == ID_CFG) { doCfg(hw); return 0; }
            break;
        }
        case WM_PING_PROGRESS:
        case WM_REPORT_PROGRESS:
        case WM_UPTIME_PROGRESS:
            SendMessageW(gProg, PBM_SETRANGE, 0, MAKELPARAM(0, (int)l));
            SendMessageW(gProg, PBM_SETPOS, (WPARAM)w, 0);
            return 0;
        case WM_PING_DONE:
        case WM_REPORT_DONE:
        case WM_UPTIME_DONE:
        case WM_SOCKETS_DONE:
        case WM_DRVDB_DONE: {
            SendMessageW(gProg, PBM_SETPOS, 0, 0);
            refreshList();
            auto* ps = (S*)l;
            if (ps) { setStatus(*ps); delete ps; }
            return 0;
        }
        case WM_AD_DONE: {
            SendMessageW(gProg, PBM_SETPOS, 0, 0);
            refreshList();
            auto* ps = (S*)l;
            if (ps) {
                setStatus(*ps);
                if (w == 0) MessageBoxW(hw, ps->c_str(), L"Active Directory", MB_ICONWARNING);
                delete ps;
            }
            return 0;
        }
        case WM_STATUS: {
            auto* ps = (S*)l;
            if (ps) { setStatus(*ps); delete ps; }
            return 0;
        }
        case WM_CLOSE: {
            cancelOp = true;
            KillTimer(hw, ID_TIMER_PERIODIC_PING);
            WINDOWPLACEMENT wp{}; wp.length = sizeof wp;
            if (GetWindowPlacement(hw, &wp)) {
                cfg.winMax = (wp.showCmd == SW_MAXIMIZE);
                cfg.winX = wp.rcNormalPosition.left; cfg.winY = wp.rcNormalPosition.top;
                cfg.winW = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
                cfg.winH = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
                saveCfg();
            }
            DestroyWindow(hw);
            return 0;
        }
        case WM_DESTROY: {
            {
                lock_guard<mutex> g(gDrvMtx);
                gDrv.exact.clear();
                gDrv.base.clear();
                gDrv.prefixes.clear();
                gDrv.vendors.clear();
                gDrv.patterns.clear();
                gDrv.loaded = false;
            }
            if (gdb) { sqlite3_close(gdb); gdb = nullptr; }
            if (gsdb) { sqlite3_close(gsdb); gsdb = nullptr; }
            if (gmdb) { sqlite3_close(gmdb); gmdb = nullptr; }
            DeleteObject(gFont);
            DeleteObject(gBrHdr); DeleteObject(gBrEven); DeleteObject(gBrOdd);
            DeleteObject(gBrSel); DeleteObject(gBrOff); DeleteObject(gBrOn);
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hw, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&icc);
    WSADATA wsa{}; WSAStartup(MAKEWORD(2, 2), &wsa);

    loadCfg();
    if (!openDb()) {
        MessageBoxW(nullptr, L"Не удалось открыть базы pcbase.sqlite3 и users.sqlite3", L"pcbase", MB_ICONERROR);
        WSACleanup();
        return 1;
    }
    openSocketDb();
    openMonitorDb();

    WNDCLASSW wc{};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"PcBaseMainWnd";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);

    int x = cfg.winW > 0 ? cfg.winX : CW_USEDEFAULT;
    int y = cfg.winH > 0 ? cfg.winY : CW_USEDEFAULT;
    int w = cfg.winW > 0 ? cfg.winW : 1280;
    int h = cfg.winH > 0 ? cfg.winH : 760;

    gMain = CreateWindowExW(0, L"PcBaseMainWnd", L"pcbase — база компьютеров",
                          WS_OVERLAPPEDWINDOW, x, y, w, h, nullptr, nullptr, hInst, nullptr);
    ShowWindow(gMain, cfg.winMax ? SW_MAXIMIZE : nCmdShow);
    UpdateWindow(gMain);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    WSACleanup();
    return (int)msg.wParam;
}
