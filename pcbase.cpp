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

static bool drvHttpGet(const string& url, string& body, string& err) {
    S wurl(url.begin(), url.end());
    S ps = PS_TLS +
           L"$u='" + escapePsSingleQuote(wurl) + L"'; "
           L"try { "
           L"  $hdr=@{ 'User-Agent'='pcbase-hddssd/1.0' }; "
           L"  $r = Invoke-WebRequest -Uri $u -UseBasicParsing -TimeoutSec 30 -Headers $hdr; "
           L"  [Console]::Out.Write([string]$r.Content); "
           L"} catch { "
           L"  [Console]::Error.Write($_.Exception.Message); exit 1 "
           L"}";
    S out;
    if (!runPs(ps, 45000, out)) {
        err = out.empty() ? "ошибка загрузки по HTTP" : toUtf8(out);
        return false;
    }
    body = toUtf8(out);
    if (body.empty()) { err = "пустой ответ сервера"; return false; }
    return true;
}

static bool drvEnsureSeeded(sqlite3* db, string& status) {
    if (drvCacheLoad(db) && drvCacheModels() > 0) return true;
    static const DrvRec kSeed[] = {
        {"Samsung", "SSD 970 EVO Plus", "SSD", "NVMe", "seed", 50, false},
        {"Samsung", "SSD 980 PRO", "SSD", "NVMe", "seed", 50, false},
        {"Samsung", "SSD 990 PRO", "SSD", "NVMe", "seed", 50, false},
        {"Samsung", "SSD 860 EVO", "SSD", "SATA", "seed", 50, false},
        {"Samsung", "SSD 870 EVO", "SSD", "SATA", "seed", 50, false},
        {"Kingston", "SA400S37", "SSD", "SATA", "seed", 50, false},
        {"Kingston", "SNV2S", "SSD", "NVMe", "seed", 50, false},
        {"Kingston", "SKC3000", "SSD", "NVMe", "seed", 50, false},
        {"Crucial", "CT500MX500SSD1", "SSD", "SATA", "seed", 50, false},
        {"Crucial", "CT1000P3SSD8", "SSD", "NVMe", "seed", 50, false},
        {"WD", "WDS500G2B0C", "SSD", "NVMe", "seed", 50, false},
        {"WD", "WD10EZEX", "HDD", "SATA", "seed", 50, false},
        {"WD", "WD20EZBX", "HDD", "SATA", "seed", 50, false},
        {"Seagate", "ST1000DM010", "HDD", "SATA", "seed", 50, false},
        {"Seagate", "ST2000DM008", "HDD", "SATA", "seed", 50, false},
        {"Toshiba", "HDWD110", "HDD", "SATA", "seed", 50, false},
        {"Toshiba", "HDWD120", "HDD", "SATA", "seed", 50, false},
    };
    vector<DrvRec> v(begin(kSeed), end(kSeed));
    string err;
    drvDbReplaceModels(db, "seed", "builtin", v, drvTodayStamp(), err);
    drvCacheLoad(db);
    status = "hddssd: встроенная база (" + to_string(v.size()) + " моделей)";
    return true;
}

static void drvEnsureReady() {
    if (drvCacheModels() > 0) return;
    sqlite3* db = nullptr;
    string err, st;
    if (drvOpenDb(&db, err)) {
        drvEnsureSeeded(db, st);
        sqlite3_close(db);
    }
}

static S lookupDriveTypeInHddSsdDb(const S& model) {
    drvEnsureReady();
    DrvHit h = drvLookup(toUtf8(model));
    if (h.type == "SSD") return L"SSD";
    if (h.type == "HDD") return L"HDD";
    return L"";
}

static bool drvUpdateFromWeb(sqlite3* db, HWND hw, string& report) {
    string stamp = drvTodayStamp();
    size_t totM = 0, totP = 0;
    vector<string> notes;
    struct Src { const char* name; const char* url; const char* type; const char* iface; int prio; };
    const Src srcs[] = {
        {"linuxhw-nvme", DRV_URL_NVME, "SSD", "NVMe", 300},
        {"linuxhw-ssd", DRV_URL_SSD, "SSD", "SATA", 200},
        {"linuxhw-hdd", DRV_URL_HDD, "HDD", "SATA", 100},
    };
    for (int idx = 0; idx < 4; idx++) {
        if (hw) {
            PostMessageW(hw, WM_STATUS, 0, (LPARAM)new S(L"Обновление hddssd.sqlite3: шаг " + to_wstring(idx + 1) + L" / 4..."));
            PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)idx, (LPARAM)4);
        }
        if (idx < 3) {
            const auto& s = srcs[idx];
            appendLog(DRVLOGFILE, L"Загрузка " + decode(s.name) + L" из " + decode(s.url));
            string body, err;
            if (!drvHttpGet(s.url, body, err)) {
                notes.push_back(string(s.name) + ": " + err);
                appendLog(DRVLOGFILE, L"Ошибка " + decode(s.name) + L": " + decode(err));
                continue;
            }
            vector<DrvRec> recs;
            drvParseLinuxhw(body, s.type, s.iface, s.name, s.prio, recs);
            if (recs.empty()) {
                notes.push_back(string(s.name) + ": таблица пуста");
                appendLog(DRVLOGFILE, L"Таблица пуста: " + decode(s.name));
                continue;
            }
            if (!drvDbReplaceModels(db, s.name, s.url, recs, stamp, err)) {
                notes.push_back(string(s.name) + ": " + err);
                appendLog(DRVLOGFILE, L"Ошибка БД для " + decode(s.name) + L": " + decode(err));
                continue;
            }
            totM += recs.size();
            appendLog(DRVLOGFILE, L"ОК " + decode(s.name) + L": " + to_wstring(recs.size()) + L" моделей");
        } else {
            appendLog(DRVLOGFILE, L"Загрузка smartmontools-drivedb из " + decode(DRV_URL_SMART));
            string body, err;
            if (!drvHttpGet(DRV_URL_SMART, body, err)) {
                notes.push_back(string("smartmontools: ") + err);
                appendLog(DRVLOGFILE, L"Ошибка smartmontools: " + decode(err));
                continue;
            }
            vector<DrvPat> pats;
            drvParseSmartDrivedb(body, pats);
            if (pats.empty()) {
                notes.push_back("smartmontools: записей не найдено");
                appendLog(DRVLOGFILE, L"smartmontools: записей не найдено");
                continue;
            }
            if (!drvDbReplacePatterns(db, "smartmontools-drivedb", DRV_URL_SMART, pats, stamp, err)) {
                notes.push_back(string("smartmontools: ") + err);
                appendLog(DRVLOGFILE, L"Ошибка БД smartmontools: " + decode(err));
                continue;
            }
            totP += pats.size();
            appendLog(DRVLOGFILE, L"ОК smartmontools: " + to_wstring(pats.size()) + L" правил");
        }
    }
    if (hw) PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)4, (LPARAM)4);
    drvCacheLoad(db);
    if (totM == 0 && totP == 0) {
        report = "Ошибка обновления hddssd.sqlite3: ";
        for (size_t i = 0; i < notes.size(); i++) report += (i ? "; " : "") + notes[i];
        return false;
    }
    report = "База hddssd.sqlite3 обновлена: моделей " + to_string(totM) + ", правил " + to_string(totP);
    if (!notes.empty()) {
        report += " (с предупреждениями: ";
        for (size_t i = 0; i < notes.size(); i++) report += (i ? "; " : "") + notes[i];
        report += ")";
    }
    return true;
}

S detectDriveTypeFromModelAndInfo(const S& model, const S& extraInfo) {
    S byDb = lookupDriveTypeInHddSsdDb(model);
    if (!byDb.empty()) return byDb;

    S t1 = classifyHddOrSsd(model);
    if (!t1.empty()) return t1;

    S t2 = classifyHddOrSsd(extraInfo);
    if (!t2.empty()) return t2;

    S gi = lower(guessIface(model));
    if (gi.find(L"nvme") != S::npos || gi.find(L"m.2") != S::npos) return L"SSD";
    return L"";
}

S joinDriveTypesSummary(const vector<S>& types) {
    vector<S> cleanTypes;
    for (const auto& t : types) {
        S x = trim(t);
        if (!x.empty()) cleanTypes.push_back(x);
    }
    if (cleanTypes.empty()) return L"";
    bool allSame = true;
    for (size_t i = 1; i < cleanTypes.size(); i++) {
        if (lower(cleanTypes[i]) != lower(cleanTypes[0])) { allSame = false; break; }
    }
    if (allSame) return cleanTypes[0];
    return joinList(cleanTypes);
}

Pc parseReport(const fs::path& file) {
    Pc p(NF);
    p[F_FILE] = file.filename().wstring();
    p[F_DATE] = fileDate(file);

    wistringstream ss(decode(readFile(file)));
    S line, sec, curMon;
    vector<S> ramMods, ramSlots, diskModel, diskSize, diskIf, gpus, vram, ips, osAll, osFullAll;
    S osProductHint;
    vector<Mon> mons;
    map<S, S> ata;
    map<S, S> driveDetailsByNorm;
    S curAtaModel, curAtaIface, curAtaRot;
    vector<S> aspiNvme;
    bool inMon = false, inAspi = false, inAta = false;
    int ramUsed = 0, ramTotal = 0;

    auto flushAta = [&]() {
        if (curAtaModel.empty()) return;
        S key = normKey(curAtaModel);
        if (!curAtaIface.empty()) ata[key] = curAtaIface;
        S det;
        if (!curAtaIface.empty()) det += curAtaIface;
        if (!curAtaRot.empty()) det += (det.empty() ? L"" : L" ") + curAtaRot;
        if (!det.empty()) driveDetailsByNorm[key] = det;
        curAtaModel.clear(); curAtaIface.clear(); curAtaRot.clear();
    };
    auto flushMon = [&]() {
        if (!curMon.empty()) {
            Mon m; m.model = curMon;
            mons.push_back(m);
            curMon.clear();
        }
    };
    auto addMonSn = [&](const S& sn) {
        S s = trim(sn);
        if (s.empty() || lower(s) == L"нет" || lower(s) == L"none" || lower(s) == L"n/a") return;
        for (auto& m : mons) if (m.sn.empty()) { m.sn = s; return; }
        Mon m; m.sn = s; mons.push_back(m);
    };

    while (getline(ss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (trim(line).empty()) continue;

        if (line[0] != L' ') {
            if (line.find(L"  ") == S::npos && line.find(L'\t') == S::npos) {
                sec = trim(line);
                if (inMon && !has(sec, L"Монитор")) { flushMon(); inMon = false; }
                if (inAspi) inAspi = false;
                if (inAta) { flushAta(); inAta = false; }
            }
            continue;
        }
        auto cols = splitGaps(trim(line));
        if (cols.empty()) continue;

        if (has(sec, L"Суммарная информация") && cols.size() >= 2) {
            S k = lower(cols[0]), v = cols[1];
            if (k == L"имя компьютера") p[F_NAME] = v;
            else if (k == L"операционная система") osAll.push_back(v);
            else if (k == L"тип цп") p[F_CPU] = v;
            else if (k == L"системная плата") p[F_MB] = v;
            else if (k == L"системная память") {
                S sz, det; splitParen(v, sz, det);
                p[F_RAMSIZE] = ramGb(sz);
                collectDdrTokens(det, ramMods);
            }
            else if (k == L"видеоадаптер") {
                S nm, mem; splitParen(v, nm, mem);
                if (find(gpus.begin(), gpus.end(), nm) == gpus.end()) {
                    gpus.push_back(nm);
                    vram.push_back(mem);
                }
            }
            else if (k == L"монитор") {
                S nm, det; splitParen(v, nm, det);
                Mon m; m.model = nm;
                for (auto& x : splitBy(det, L','))
                    if (x.find(L'"') != S::npos || has(x, L"дюйм") || has(x, L"inch")) m.diag = x;
                mons.push_back(m);
            }
            else if (k == L"дисковый накопитель") {
                S nm, det; splitParen(v, nm, det);
                auto pts = splitBy(det, L',');
                S sz = pts.empty() ? L"" : pts[0];
                S iface = pts.size() >= 2 ? diskIface(pts[1]) : L"";
                bool ok = !has(det, L"usb") && !has(nm, L"usb") && !has(nm, L"card") && !has(nm, L"reader") && !has(nm, L"flash") && !has(nm, L"virtual") && !has(nm, L"vmware") && !has(nm, L"vbox") && !has(nm, L"msft") && !has(nm, L"storage space");
                for (auto& x : sz) if (x == L'?' || x == 0xFFFD) x = L' ';
                size_t sp = sz.find(L' ');
                double num = wcstod(sz.c_str(), nullptr);
                if (sp != S::npos) {
                    S u = lower(trim(sz.substr(sp)));
                    if ((u == L"гб" || u == L"gb") && num > 0 && num < 70) ok = false;
                    if (u == L"мб" || u == L"mb" || u == L"кб" || u == L"kb") ok = false;
                }
                if (ok) {
                    diskModel.push_back(nm);
                    diskSize.push_back(trim(sz));
                    diskIf.push_back(iface);
                }
            }
            else if (k == L"первичный адрес ip" && v != L"127.0.0.1") {
                if (find(ips.begin(), ips.end(), v) == ips.end()) ips.push_back(v);
            }
        }
        else if (has(sec, L"Операционная система") && cols.size() >= 2) {
            S k = lower(cols[0]), v = cols[1];
            if (k == L"название ос" || k == L"os name") { osAll.push_back(v); osProductHint = v; }
            else if (k == L"версия ос" || k == L"os version") osFullAll.push_back(v);
            else if (k == L"тип ядра ос" || k == L"os kernel type") {
                if (has(v, L"64")) p[F_OSBIT] = L"64-bit";
                else if (has(v, L"86") || has(v, L"32")) p[F_OSBIT] = L"32-bit";
            }
        }
        else if (has(sec, L"ЦП") && cols.size() >= 2) {
            S k = lower(cols[0]);
            if (k == L"тип цп" && p[F_CPU].empty()) p[F_CPU] = cols[1];
            else if (k == L"разъёмы цп" || k == L"разъемы цп" || k == L"тип корпуса") {
                if (p[F_SOCKET].empty() && !has(cols[1], L"contact")) p[F_SOCKET] = cols[1];
            }
        }
        else if (has(sec, L"Системная плата") && cols.size() >= 2) {
            S k = lower(cols[0]);
            if (k == L"системная плата" && p[F_MB].empty()) p[F_MB] = cols[1];
            else if (k == L"разъёмы озу" || k == L"разъемы озу") {
                S d;
                for (wchar_t c : cols[1]) if (iswdigit(c)) d += c;
                if (!d.empty()) ramTotal = _wtoi(d.c_str());
                collectDdrTokens(cols[1], ramMods);
            }
        }
        else if (has(sec, L"Свойства модулей памяти") || has(sec, L"Модули памяти") || has(sec, L"Memory Device")) {
            if (cols.size() == 1) {
                S c = lower(cols[0]);
                if (c.rfind(L"dimm", 0) == 0 || c.rfind(L"slot", 0) == 0 || c.rfind(L"bank", 0) == 0 || c.rfind(L"channel", 0) == 0) {
                    ramUsed++;
                    ramSlots.push_back(cols[0]);
                }
            }
            else if (cols.size() >= 2 && lower(cols[0]) == L"тип памяти") {
                collectDdrTokens(cols[1], ramMods);
            }
            else if (cols.size() >= 2 && lower(cols[0]) == L"скорость памяти") {
                S s, det; splitParen(cols[1], s, det);
                if (p[F_RAMFREQ].empty()) p[F_RAMFREQ] = s;
                collectDdrTokens(s, ramMods);
            }
        }
        else if (has(sec, L"Монитор")) {
            inMon = true;
            if (cols.size() == 1) { flushMon(); curMon = cols[0]; }
            else if (cols.size() >= 2) {
                S k = lower(cols[0]);
                if (k == L"имя монитора") {
                    for (auto& m : mons) if (m.name.empty()) { m.name = cols[1]; break; }
                }
                else if (k == L"серийный номер") addMonSn(cols[1]);
                else if (k == L"макс. видимая область экрана" || k == L"видимая область экрана") {
                    S nm, det; splitParen(cols[1], nm, det);
                    if (!det.empty()) for (auto& m : mons) if (m.diag.empty()) { m.diag = det; break; }
                }
            }
        }
        else if (has(sec, L"Физические диски") && cols.size() >= 2) {
            S nm, det; splitParen(cols[1], nm, det);
            if (!det.empty() && !nm.empty())
                driveDetailsByNorm[normKey(nm)] = det;
        }
        else if (has(sec, L"ATA") && !has(sec, L"SMART")) {
            if (!inAta) { flushAta(); inAta = true; }
            if (cols.size() == 1) { flushAta(); curAtaModel = cols[0]; }
            else if (cols.size() >= 2) {
                S k = lower(cols[0]);
                if (k == L"id модели" || k == L"model id") curAtaModel = cols[1];
                else if (k == L"тип устройства" || k == L"device type") curAtaIface = ataIface(cols[1]);
                else if (k == L"скорость вращения" || k == L"rotation rate" || k == L"скорость шпинделя") curAtaRot = cols[1];
            }
        }
        else if (has(sec, L"ASPI") && cols.size() >= 3) {
            inAspi = true;
            if (lower(cols[0]) == L"nvme") aspiNvme.push_back(normKey(cols[2]));
        }
        else if (has(sec, L"Сеть Windows") && cols.size() >= 2 && lower(cols[0]) == L"адрес ip / маски") {
            S ip = trim(cols[1].substr(0, cols[1].find(L'/')));
            if (!ip.empty() && ip != L"0.0.0.0" && ip != L"127.0.0.1" && find(ips.begin(), ips.end(), ip) == ips.end())
                ips.push_back(ip);
        }
    }
    flushMon();
    flushAta();

    for (auto& m : mons) {
        MonInfo mi;
        if (lookupMonitor(m.model, mi) || lookupMonitor(m.name, mi)) {
            if (!mi.name.empty()) m.name = mi.name;
            if (m.diag.empty() && !mi.diag.empty()) m.diag = mi.diag + L"\"";
        }
    }

    p[F_IP] = joinList(ips);
    p[F_OS] = joinUniqueList(osAll);
    for (auto& f : osFullAll) if (p[F_OSBUILD].empty()) p[F_OSBUILD] = osVersionBuild(f, osProductHint);
    if (p[F_OSBUILD].empty())
        for (auto& f : osAll) if (p[F_OSBUILD].empty()) p[F_OSBUILD] = osVersionBuild(f, osProductHint);
    if (p[F_OSBIT].empty() && !p[F_OS].empty()) {
        if (has(p[F_OS], L"64")) p[F_OSBIT] = L"64-bit";
        else if (has(p[F_OS], L"86") || has(p[F_OS], L"32")) p[F_OSBIT] = L"32-bit";
    }
    S sockFromDb = lookupSocketInDb(p[F_CPU]);
    if (!sockFromDb.empty()) p[F_SOCKET] = sockFromDb;
    else if (p[F_SOCKET].empty()) p[F_SOCKET] = fallbackSocketFromCpu(p[F_CPU]);

    p[F_RAMTYPE] = joinList(ramMods);
    if (ramUsed > 0)
        p[F_RAMSLOTS] = (ramTotal > 0 ? to_wstring(ramUsed) + L" / " + to_wstring(ramTotal) : to_wstring(ramUsed)) +
                        L" (" + joinList(ramSlots) + L")";
    p[F_DISKCNT] = diskModel.empty() ? L"" : to_wstring(diskModel.size());
    p[F_DISKMODEL] = joinList(diskModel);
    p[F_DISKSIZE] = joinList(diskSize);
    for (size_t i = 0; i < diskModel.size(); i++)
        diskIf[i] = resolveIface(diskIf[i], diskModel[i], ata, aspiNvme);
    p[F_DISKIF] = joinList(diskIf);

    vector<S> diskTypes;
    for (size_t i = 0; i < diskModel.size(); i++) {
        S extra = diskIf[i];
        S nk = normKey(diskModel[i]);
        auto it = driveDetailsByNorm.find(nk);
        if (it != driveDetailsByNorm.end()) extra += L" " + it->second;
        diskTypes.push_back(detectDriveTypeFromModelAndInfo(diskModel[i], extra));
    }
    p[F_DISKTYPE] = joinDriveTypesSummary(diskTypes);

    p[F_GPU] = joinList(gpus);
    p[F_VRAM] = joinList(vram);
    vector<S> mm, md, ms;
    for (auto& m : mons) {
        S lbl = !m.name.empty() ? m.name : m.model;
        if (lbl.empty() && m.sn.empty()) continue;
        mm.push_back(lbl);
        md.push_back(m.diag);
        ms.push_back(m.sn);
    }
    p[F_MONMODEL] = joinList(mm);
    p[F_MONDIAG] = joinList(md);
    p[F_MONSN] = joinList(ms);
    if (p[F_NAME].empty()) p[F_NAME] = file.stem().wstring();
    return p;
}

// ---------- опрос времени работы ПК (uptime) по сети (WMI / WinRM) ----------
bool isOnlinePingValue(const S& pingVal) {
    S lo = lower(trim(pingVal));
    if (lo.empty()) return false;
    return lo.rfind(L"онлайн", 0) == 0 || lo.rfind(L"online", 0) == 0;
}

S formatDurationRu(long long totalSec) {
    if (totalSec < 0) totalSec = 0;
    long long days = totalSec / 86400;
    long long hours = (totalSec % 86400) / 3600;
    long long mins = (totalSec % 3600) / 60;
    S r;
    if (days > 0) r += to_wstring(days) + L" д ";
    if (hours > 0 || days > 0) r += to_wstring(hours) + L" ч ";
    r += to_wstring(mins) + L" мин";
    return trim(r);
}

S queryRemoteUptime(const S& host, const S& ipField) {
    vector<S> targets;
    S h = trim(host);
    if (validHost(h)) targets.push_back(h);
    for (auto& part : splitBy(ipField, L';')) {
        S ip = trim(part);
        if (validHost(ip) && find(targets.begin(), targets.end(), ip) == targets.end())
            targets.push_back(ip);
    }
    if (targets.empty()) return L"";

    for (const auto& target : targets) {
        S ps =
            L"$t='" + escapePsSingleQuote(target) + L"'; "
            L"$sec=$null; "
            L"try { "
            L"  $os = Get-CimInstance -ClassName Win32_OperatingSystem -ComputerName $t -OperationTimeoutSec 5 -ErrorAction Stop; "
            L"  if ($os -and $os.LastBootUpTime) { $sec = [int64]((Get-Date) - $os.LastBootUpTime).TotalSeconds } "
            L"} catch { "
            L"  try { "
            L"    $opt = New-CimSessionOption -Protocol Dcom; "
            L"    $cs = New-CimSession -ComputerName $t -SessionOption $opt -OperationTimeoutSec 5 -ErrorAction Stop; "
            L"    $os = Get-CimInstance -CimSession $cs -ClassName Win32_OperatingSystem -ErrorAction Stop; "
            L"    if ($os -and $os.LastBootUpTime) { $sec = [int64]((Get-Date) - $os.LastBootUpTime).TotalSeconds }; "
            L"    Remove-CimSession $cs -ErrorAction SilentlyContinue "
            L"  } catch { "
            L"    try { "
            L"      $w = Get-WmiObject -Class Win32_OperatingSystem -ComputerName $t -ErrorAction Stop; "
            L"      if ($w -and $w.LastBootUpTime) { "
            L"        $dt = [Management.ManagementDateTimeConverter]::ToDateTime($w.LastBootUpTime); "
            L"        $sec = [int64]((Get-Date) - $dt).TotalSeconds "
            L"      } "
            L"    } catch {} "
            L"  } "
            L"} "
            L"if ($sec -ne $null -and $sec -ge 0) { Write-Output ('OK:' + $sec) }";
        S out;
        if (runPs(ps, 12000, out)) {
            wistringstream ss(out);
            S line;
            while (getline(ss, line)) {
                line = trim(line);
                if (line.rfind(L"OK:", 0) == 0) {
                    long long sec = _wtoll(line.substr(3).c_str());
                    if (sec >= 0) return formatDurationRu(sec);
                }
            }
        }
    }
    return L"";
}

// ---------- поиск ФИО, подразделения и должности в Active Directory (PowerShell-скрипт) ----------
struct AdLookupItem {
    size_t idx = 0;
    S fio;
    S dept;
    S pos;
    bool found = false;
};

struct AdLookupResult {
    vector<AdLookupItem> items;
    S error;
};

static S getAdScriptPath() {
    S p = trim(cfg.adScript);
    if (p.empty()) p = L"ad_lookup.ps1";
    return p;
}

static bool ensureAdLookupScriptExists(const fs::path& scriptPath, S& errOut) {
    error_code ec;
    if (fs::exists(scriptPath, ec) && !fs::is_directory(scriptPath, ec)) return true;

    const char* tpl =
        "param(\r\n"
        "    [Parameter(Mandatory=$true)][string]$InputFile,\r\n"
        "    [Parameter(Mandatory=$true)][string]$OutputFile\r\n"
        ")\r\n"
        "\r\n"
        "$ErrorActionPreference = 'SilentlyContinue'\r\n"
        "[Console]::OutputEncoding = [System.Text.Encoding]::UTF8\r\n"
        "\r\n"
        "function Clean-Field([string]$s) {\r\n"
        "    if ([string]::IsNullOrWhiteSpace($s)) { return '' }\r\n"
        "    return (($s -replace '[\\r\\n\\t]+', ' ') -replace '\\s{2,}', ' ').Trim()\r\n"
        "}\r\n"
        "\r\n"
        "function Get-FirstProp($props, [string[]]$names) {\r\n"
        "    if (-not $props) { return '' }\r\n"
        "    foreach ($n in $names) {\r\n"
        "        if ($props.Contains($n) -and $props[$n].Count -gt 0) {\r\n"
        "            $v = Clean-Field([string]$props[$n][0])\r\n"
        "            if ($v) { return $v }\r\n"
        "        }\r\n"
        "    }\r\n"
        "    return ''\r\n"
        "}\r\n"
        "\r\n"
        "function Search-AdOne([string]$filter) {\r\n"
        "    $ds = New-Object System.DirectoryServices.DirectorySearcher\r\n"
        "    $ds.PageSize = 50\r\n"
        "    $ds.Filter = $filter\r\n"
        "    foreach ($p in @('displayname','cn','name','sn','givenname','middlename','department','title','description','distinguishedname','managedby','samaccountname')) {\r\n"
        "        [void]$ds.PropertiesToLoad.Add($p)\r\n"
        "    }\r\n"
        "    return $ds.FindOne()\r\n"
        "}\r\n"
        "\r\n"
        "$lines = Get-Content -LiteralPath $InputFile -Encoding UTF8\r\n"
        "$out = New-Object System.Collections.Generic.List[string]\r\n"
        "\r\n"
        "foreach ($line in $lines) {\r\n"
        "    if ([string]::IsNullOrWhiteSpace($line)) { continue }\r\n"
        "    $parts = $line -split \"`t\", 3\r\n"
        "    $idx = $parts[0].Trim()\r\n"
        "    $pc = if ($parts.Count -ge 2) { $parts[1].Trim() } else { '' }\r\n"
        "    $curFio = if ($parts.Count -ge 3) { Clean-Field $parts[2] } else { '' }\r\n"
        "\r\n"
        "    $fio = ''\r\n"
        "    $dept = ''\r\n"
        "    $pos = ''\r\n"
        "\r\n"
        "    # 1) Если ФИО уже есть в строке — ищем пользователя в AD по ФИО, чтобы подтянуть подразделение и должность\r\n"
        "    if ($curFio) {\r\n"
        "        $escFio = $curFio.Replace('\\','\\5c').Replace('*','\\2a').Replace('(','\\28').Replace(')','\\29')\r\n"
        "        $uRes = Search-AdOne \"(&(objectCategory=person)(objectClass=user)(|(displayName=$escFio)(cn=$escFio)(name=$escFio)(sAMAccountName=$escFio)))\"\r\n"
        "        if (-not $uRes) {\r\n"
        "            $uRes = Search-AdOne \"(&(objectCategory=person)(objectClass=user)(|(displayName=*$escFio*)(cn=*$escFio*)))\"\r\n"
        "        }\r\n"
        "        if ($uRes) {\r\n"
        "            $up = $uRes.Properties\r\n"
        "            $fio = Get-FirstProp $up @('displayname','cn','name')\r\n"
        "            $dept = Get-FirstProp $up @('department')\r\n"
        "            $pos = Get-FirstProp $up @('title')\r\n"
        "        }\r\n"
        "    }\r\n"
        "\r\n"
        "    # 2) Ищем объект компьютера в AD по имени ПК (managedBy, description, OU)\r\n"
        "    if ($pc -and (-not $fio -or -not $dept -or -not $pos)) {\r\n"
        "        $shortPc = ($pc -split '\\.')[0]\r\n"
        "        $escPc = $shortPc.Replace('\\','\\5c').Replace('*','\\2a').Replace('(','\\28').Replace(')','\\29')\r\n"
        "        $cRes = Search-AdOne \"(&(objectCategory=computer)(|(cn=$escPc)(name=$escPc)(sAMAccountName=$escPc`$)))\"\r\n"
        "        if ($cRes) {\r\n"
        "            $cp = $cRes.Properties\r\n"
        "            $managedBy = Get-FirstProp $cp @('managedby')\r\n"
        "            if ($managedBy) {\r\n"
        "                $escDn = $managedBy.Replace('\\','\\5c').Replace('*','\\2a').Replace('(','\\28').Replace(')','\\29')\r\n"
        "                $mRes = Search-AdOne \"(&(objectCategory=person)(objectClass=user)(distinguishedName=$escDn))\"\r\n"
        "                if ($mRes) {\r\n"
        "                    $mp = $mRes.Properties\r\n"
        "                    if (-not $fio) { $fio = Get-FirstProp $mp @('displayname','cn','name') }\r\n"
        "                    if (-not $dept) { $dept = Get-FirstProp $mp @('department') }\r\n"
        "                    if (-not $pos) { $pos = Get-FirstProp $mp @('title') }\r\n"
        "                }\r\n"
        "            }\r\n"
        "            $desc = Get-FirstProp $cp @('description')\r\n"
        "            if ($desc -and -not $fio) {\r\n"
        "                $escDesc = $desc.Replace('\\','\\5c').Replace('*','\\2a').Replace('(','\\28').Replace(')','\\29')\r\n"
        "                $dRes = Search-AdOne \"(&(objectCategory=person)(objectClass=user)(|(displayName=$escDesc)(cn=$escDesc)(sAMAccountName=$escDesc)))\"\r\n"
        "                if ($dRes) {\r\n"
        "                    $dp = $dRes.Properties\r\n"
        "                    $fio = Get-FirstProp $dp @('displayname','cn','name')\r\n"
        "                    if (-not $dept) { $dept = Get-FirstProp $dp @('department') }\r\n"
        "                    if (-not $pos) { $pos = Get-FirstProp $dp @('title') }\r\n"
        "                } else {\r\n"
        "                    $fio = $desc\r\n"
        "                }\r\n"
        "            }\r\n"
        "            if (-not $dept) {\r\n"
        "                $dn = Get-FirstProp $cp @('distinguishedname')\r\n"
        "                if ($dn -match 'OU=([^,]+)') {\r\n"
        "                    $dept = Clean-Field $matches[1]\r\n"
        "                }\r\n"
        "            }\r\n"
        "        }\r\n"
        "    }\r\n"
        "\r\n"
        "    $out.Add(\"$idx`t$fio`t$dept`t$pos\")\r\n"
        "}\r\n"
        "\r\n"
        "$utf8NoBom = New-Object System.Text.UTF8Encoding($false)\r\n"
        "[System.IO.File]::WriteAllLines($OutputFile, $out, $utf8NoBom)\r\n";

    if (scriptPath.has_parent_path())
        fs::create_directories(scriptPath.parent_path(), ec);
    ofstream f(scriptPath, ios::binary);
    if (!f) {
        errOut = L"Не удалось создать скрипт поиска в AD: " + scriptPath.wstring();
        return false;
    }
    f << tpl;
    return true;
}

AdLookupResult lookupActiveDirectoryViaScript(const vector<tuple<size_t, S, S>>& targets) {
    AdLookupResult res;
    if (targets.empty()) return res;

    error_code ec;
    fs::path scriptPath = fs::absolute(fs::path(getAdScriptPath()), ec);
    if (!ensureAdLookupScriptExists(scriptPath, res.error)) return res;

    wchar_t tmpDir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmpDir);
    DWORD pid = GetCurrentProcessId();
    ULONGLONG tick = GetTickCount64();
    fs::path inFile = fs::path(tmpDir) / (L"pcbase_ad_in_" + to_wstring(pid) + L"_" + to_wstring(tick) + L".tsv");
    fs::path outFile = fs::path(tmpDir) / (L"pcbase_ad_out_" + to_wstring(pid) + L"_" + to_wstring(tick) + L".tsv");

    {
        ofstream f(inFile, ios::binary);
        if (!f) {
            res.error = L"Не удалось создать временный файл для AD-запроса.";
            return res;
        }
        for (const auto& t : targets) {
            S line = to_wstring(get<0>(t)) + L"\t" + clean(get<1>(t)) + L"\t" + clean(get<2>(t)) + L"\r\n";
            f << toUtf8(line);
        }
    }

    S cmd = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"" +
            scriptPath.wstring() + L"\" -InputFile \"" + inFile.wstring() + L"\" -OutputFile \"" + outFile.wstring() + L"\"";
    S psOut;
    bool ok = runHiddenCapture(cmd, 120000, CP_UTF8, psOut);

    if (!fs::exists(outFile, ec)) {
        fs::remove(inFile, ec);
        res.error = L"Скрипт поиска в Active Directory завершился без выходного файла." +
                    (trim(psOut).empty() ? L"" : L"\n" + trim(psOut));
        return res;
    }

    wistringstream ss(decode(readFile(outFile)));
    S line;
    while (getline(ss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (trim(line).empty()) continue;
        vector<S> cols;
        size_t a = 0;
        while (true) {
            size_t b = line.find(L'\t', a);
            cols.push_back(clean(line.substr(a, b == S::npos ? S::npos : b - a)));
            if (b == S::npos) break;
            a = b + 1;
        }
        if (cols.empty()) continue;
        AdLookupItem it;
        it.idx = (size_t)_wcstoui64(cols[0].c_str(), nullptr, 10);
        if (cols.size() >= 2) it.fio = cols[1];
        if (cols.size() >= 3) it.dept = cols[2];
        if (cols.size() >= 4) it.pos = cols[3];
        it.found = !it.fio.empty() || !it.dept.empty() || !it.pos.empty();
        res.items.push_back(std::move(it));
    }

    fs::remove(inFile, ec);
    fs::remove(outFile, ec);

    if (!ok && res.items.empty()) {
        res.error = L"Ошибка выполнения PowerShell-скрипта AD." +
                    (trim(psOut).empty() ? L"" : L"\n" + trim(psOut));
    }
    return res;
}

// ---------- ping ----------
S pingOne(const S& host, const S& ipField) {
    S target = trim(host);
    if (target.empty() || !validHost(target)) target = trim(ipField.substr(0, ipField.find(L';')));
    if (target.empty()) return L"";
    ADDRINFOW hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    if (GetAddrInfoW(target.c_str(), nullptr, &hints, &res) != 0 || !res) return L"офлайн (" + nowStr() + L")";
    ULONG ip = ((sockaddr_in*)res->ai_addr)->sin_addr.S_un.S_addr;
    FreeAddrInfoW(res);
    HANDLE h = IcmpCreateFile();
    if (h == INVALID_HANDLE_VALUE) return L"ошибка";
    char data[8] = "pcbase", rep[sizeof(ICMP_ECHO_REPLY) + 64];
    DWORD n = IcmpSendEcho(h, ip, data, sizeof data, nullptr, rep, sizeof rep, 700);
    S out;
    if (n > 0) {
        auto* r = (ICMP_ECHO_REPLY*)rep;
        out = r->Status == 0 ? L"онлайн " + to_wstring(r->RoundTripTime) + L" мс (" + nowStr() + L")"
                             : L"офлайн (" + nowStr() + L")";
    } else out = L"офлайн (" + nowStr() + L")";
    IcmpCloseHandle(h);
    return out;
}

// ---------- экспорт в Excel: настоящий XLSX + CSV ----------
S csvCell(const S& s) {
    S r = L"\"";
    for (wchar_t c : s) { if (c == L'"') r += L"\"\""; else r += c; }
    return r + L"\"";
}
bool exportCsv(const fs::path& path, const vector<int>& cols, const vector<size_t>& rows) {
    ofstream f(path, ios::binary);
    if (!f) return false;
    f << "\xEF\xBB\xBF";
    for (size_t k = 0; k < cols.size(); k++) {
        if (k) f << ";";
        f << toUtf8(csvCell(LBL[cols[k]]));
    }
    f << "\r\n";
    for (size_t r : rows) {
        for (size_t k = 0; k < cols.size(); k++) {
            if (k) f << ";";
            f << toUtf8(csvCell(db[r][cols[k]]));
        }
        f << "\r\n";
    }
    return true;
}

S xmlEscape(const S& s) {
    S r; r.reserve(s.size() + 8);
    for (wchar_t c : s) {
        switch (c) {
            case L'&': r += L"&amp;"; break;
            case L'<': r += L"&lt;"; break;
            case L'>': r += L"&gt;"; break;
            case L'"': r += L"&quot;"; break;
            case L'\'': r += L"&apos;"; break;
            default:
                if (c == L'\t' || c == L'\n' || c == L'\r' || c >= 0x20) r += c;
                break;
        }
    }
    return r;
}

S xlsxColName(size_t idx1Based) {
    S s;
    while (idx1Based > 0) {
        size_t rem = (idx1Based - 1) % 26;
        s.insert(s.begin(), wchar_t(L'A' + rem));
        idx1Based = (idx1Based - 1) / 26;
    }
    return s;
}

bool exportXlsx(const fs::path& path, const vector<int>& cols, const vector<size_t>& rows) {
    if (cols.empty()) return false;

    error_code ec;
    wchar_t tmpDirBuf[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmpDirBuf);
    fs::path workDir = fs::path(tmpDirBuf) / (L"pcbase_xlsx_" + to_wstring(GetCurrentProcessId()) + L"_" + to_wstring(GetTickCount64()));
    fs::create_directories(workDir / L"_rels", ec);
    fs::create_directories(workDir / L"xl" / L"_rels", ec);
    fs::create_directories(workDir / L"xl" / L"worksheets", ec);

    auto writeText = [](const fs::path& p, const S& content) -> bool {
        ofstream f(p, ios::binary);
        if (!f) return false;
        f << toUtf8(content);
        return true;
    };

    const S contentTypes =
        L"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        L"<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        L"<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        L"<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        L"<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        L"<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
        L"<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
        L"</Types>";

    const S rootRels =
        L"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        L"<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        L"<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
        L"</Relationships>";

    const S workbookXml =
        L"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        L"<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
        L"xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
        L"<sheets><sheet name=\"Компьютеры\" sheetId=\"1\" r:id=\"rId1\"/></sheets>"
        L"</workbook>";

    const S wbRels =
        L"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        L"<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        L"<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
        L"<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
        L"</Relationships>";

    const S stylesXml =
        L"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        L"<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        L"<fonts count=\"2\">"
        L"<font><sz val=\"10\"/><name val=\"Calibri\"/></font>"
        L"<font><b/><sz val=\"10\"/><color rgb=\"FFFFFFFF\"/><name val=\"Calibri\"/></font>"
        L"</fonts>"
        L"<fills count=\"3\">"
        L"<fill><patternFill patternType=\"none\"/></fill>"
        L"<fill><patternFill patternType=\"gray125\"/></fill>"
        L"<fill><patternFill patternType=\"solid\"><fgColor rgb=\"FF2F5597\"/><bgColor indexed=\"64\"/></patternFill></fill>"
        L"</fills>"
        L"<borders count=\"2\">"
        L"<border><left/><right/><top/><bottom/><diagonal/></border>"
        L"<border><left style=\"thin\"><color rgb=\"FFD9D9D9\"/></left><right style=\"thin\"><color rgb=\"FFD9D9D9\"/></right>"
        L"<top style=\"thin\"><color rgb=\"FFD9D9D9\"/></top><bottom style=\"thin\"><color rgb=\"FFD9D9D9\"/></bottom><diagonal/></border>"
        L"</borders>"
        L"<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
        L"<cellXfs count=\"3\">"
        L"<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
        L"<xf numFmtId=\"0\" fontId=\"1\" fillId=\"2\" borderId=\"1\" xfId=\"0\" applyFont=\"1\" applyFill=\"1\" applyBorder=\"1\" applyAlignment=\"1\"><alignment horizontal=\"center\" vertical=\"center\" wrapText=\"1\"/></xf>"
        L"<xf numFmtId=\"49\" fontId=\"0\" fillId=\"0\" borderId=\"1\" xfId=\"0\" applyNumberFormat=\"1\" applyBorder=\"1\" applyAlignment=\"1\"><alignment vertical=\"top\" wrapText=\"1\"/></xf>"
        L"</cellXfs>"
        L"</styleSheet>";

    vector<size_t> maxLens(cols.size(), 10);
    for (size_t k = 0; k < cols.size(); k++) maxLens[k] = max(maxLens[k], wcslen(LBL[cols[k]]) + 3);
    for (size_t r : rows) {
        for (size_t k = 0; k < cols.size(); k++)
            maxLens[k] = min<size_t>(65, max(maxLens[k], db[r][cols[k]].size() + 2));
    }

    S sheet;
    sheet.reserve(4096 + rows.size() * cols.size() * 48);
    S lastCol = xlsxColName(cols.size());
    size_t lastRow = rows.size() + 1;
    sheet += L"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
             L"<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
             L"<dimension ref=\"A1:" + lastCol + to_wstring(lastRow) + L"\"/>"
             L"<sheetViews><sheetView workbookViewId=\"0\"><pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/></sheetView></sheetViews>"
             L"<sheetFormatPr defaultRowHeight=\"19\"/>"
             L"<cols>";
    for (size_t k = 0; k < cols.size(); k++) {
        sheet += L"<col min=\"" + to_wstring(k + 1) + L"\" max=\"" + to_wstring(k + 1) + L"\" width=\"" +
                 to_wstring(maxLens[k]) + L"\" customWidth=\"1\"/>";
    }
    sheet += L"</cols><sheetData>";

    sheet += L"<row r=\"1\" ht=\"24\" customHeight=\"1\">";
    for (size_t k = 0; k < cols.size(); k++) {
        S ref = xlsxColName(k + 1) + L"1";
        sheet += L"<c r=\"" + ref + L"\" s=\"1\" t=\"inlineStr\"><is><t xml:space=\"preserve\">" +
                 xmlEscape(LBL[cols[k]]) + L"</t></is></c>";
    }
    sheet += L"</row>";

    for (size_t i = 0; i < rows.size(); i++) {
        size_t r = rows[i];
        size_t rowNum = i + 2;
        sheet += L"<row r=\"" + to_wstring(rowNum) + L"\">";
        for (size_t k = 0; k < cols.size(); k++) {
            S ref = xlsxColName(k + 1) + to_wstring(rowNum);
            sheet += L"<c r=\"" + ref + L"\" s=\"2\" t=\"inlineStr\"><is><t xml:space=\"preserve\">" +
                     xmlEscape(db[r][cols[k]]) + L"</t></is></c>";
        }
        sheet += L"</row>";
    }

    sheet += L"</sheetData><autoFilter ref=\"A1:" + lastCol + to_wstring(lastRow) + L"\"/></worksheet>";

    bool ok = writeText(workDir / L"[Content_Types].xml", contentTypes) &&
              writeText(workDir / L"_rels" / L".rels", rootRels) &&
              writeText(workDir / L"xl" / L"workbook.xml", workbookXml) &&
              writeText(workDir / L"xl" / L"_rels" / L"workbook.xml.rels", wbRels) &&
              writeText(workDir / L"xl" / L"styles.xml", stylesXml) &&
              writeText(workDir / L"xl" / L"worksheets" / L"sheet1.xml", sheet);

    if (ok) {
        fs::path absOut = fs::absolute(path, ec);
        if (fs::exists(absOut, ec)) fs::remove(absOut, ec);
        fs::path zipTemp = workDir / L"export.zip";
        S ps = L"Add-Type -AssemblyName System.IO.Compression.FileSystem; "
               L"$src='" + escapePsSingleQuote(workDir.wstring()) + L"'; "
               L"$zip='" + escapePsSingleQuote(zipTemp.wstring()) + L"'; "
               L"$dst='" + escapePsSingleQuote(absOut.wstring()) + L"'; "
               L"$zf=[System.IO.Compression.ZipFile]::Open($zip,[System.IO.Compression.ZipArchiveMode]::Create); "
               L"Get-ChildItem -LiteralPath $src -Recurse -File | Where-Object { $_.FullName -ne $zip } | ForEach-Object { "
               L"  $rel=$_.FullName.Substring($src.Length+1).Replace('\\','/'); "
               L"  [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zf,$_.FullName,$rel,[System.IO.Compression.CompressionLevel]::Optimal) | Out-Null "
               L"}; "
               L"$zf.Dispose(); "
               L"Move-Item -LiteralPath $zip -Destination $dst -Force";
        S psOut;
        ok = runPs(ps, 30000, psOut) && fs::exists(absOut, ec);
    }

    fs::remove_all(workDir, ec);
    return ok;
}

bool exportXls(const fs::path& path, const vector<int>& cols, const vector<size_t>& rows) {
    if (cols.empty()) return false;
    ofstream f(path, ios::binary);
    if (!f) return false;
    f << "\xEF\xBB\xBF";
    S html =
        L"<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
        L"<style>"
        L"table{border-collapse:collapse;font-family:Calibri,Arial,sans-serif;font-size:10pt;}"
        L"th{background:#2F5597;color:#FFFFFF;font-weight:bold;border:1px solid #BFBFBF;padding:5px 8px;}"
        L"td{border:1px solid #D9D9D9;padding:4px 7px;mso-number-format:\"\\@\";}"
        L"</style></head><body><table><thead><tr>";
    for (int c : cols) html += L"<th>" + xmlEscape(LBL[c]) + L"</th>";
    html += L"</tr></thead><tbody>";
    for (size_t r : rows) {
        html += L"<tr>";
        for (int c : cols) html += L"<td>" + xmlEscape(db[r][c]) + L"</td>";
        html += L"</tr>";
    }
    html += L"</tbody></table></body></html>";
    f << toUtf8(html);
    return true;
}

// ---------- импорт из XLS / XLSX / CSV / TXT ----------
static S normHeaderKey(const S& raw) {
    S s = lower(trim(raw));
    for (auto& c : s) if (c == 0x0451) c = 0x0435;
    S out;
    for (wchar_t c : s) {
        if (iswalnum(c)) out += c;
    }
    return out;
}

static int mapImportedHeaderToField(const S& rawHeader) {
    S h = normHeaderKey(rawHeader);
    if (h.empty()) return -1;
    for (int i = 0; i < NF; i++) {
        if (h == normHeaderKey(LBL[i])) return i;
        S colAscii(COLN[i], COLN[i] + strlen(COLN[i]));
        if (h == normHeaderKey(colAscii)) return i;
    }
    if (h == L"имяпк" || h == L"компьютер" || h == L"имякомпьютера" || h == L"хост" || h == L"hostname" || h == L"pcname" || h == L"computer") return F_NAME;
    if (h == L"подразделение" || h == L"отдел" || h == L"кодподразделения" || h == L"department" || h == L"dept") return F_DEPT;
    if (h == L"фио" || h == L"пользователь" || h == L"владелец" || h == L"сотрудник" || h == L"user" || h == L"username") return F_FIO;
    if (h == L"должность" || h == L"title" || h == L"position") return F_POS;
    if (h == L"местоположение" || h == L"кабинет" || h == L"офис" || h == L"адрес" || h == L"location") return F_LOC;
    if (h == L"телефон" || h == L"тел" || h == L"внутреннийтелефон" || h == L"phone") return F_PHONE;
    if (h == L"инв" || h == L"инвентарный" || h == L"инвентарныйномер" || h == L"inventory") return F_INV;
    if (h == L"серийный" || h == L"серийныйномер" || h == L"sn" || h == L"serialnumber") return F_SERIAL;
    if (h == L"примечание" || h == L"комментарий" || h == L"описание" || h == L"note" || h == L"notes") return F_NOTE;
    if (h == L"ip" || h == L"ipадрес" || h == L"ipaddress") return F_IP;
    if (h == L"процессор" || h == L"цп" || h == L"cpu") return F_CPU;
    if (h == L"сокет" || h == L"socket") return F_SOCKET;
    if (h == L"материнскаяплата" || h == L"системнаяплата" || h == L"motherboard" || h == L"mb") return F_MB;
    if (h == L"типдиска" || h == L"дисктип" || h == L"накопительтип" || h == L"disktype" || h == L"drivetype") return F_DISKTYPE;
    if (h == L"ос" || h == L"операционнаясистема" || h == L"os") return F_OS;
    return -1;
}

static vector<vector<S>> parseDelimitedRows(const S& text, wchar_t delim) {
    vector<vector<S>> rows;
    vector<S> row;
    S cell;
    bool inQuotes = false;
    for (size_t i = 0; i < text.size(); i++) {
        wchar_t c = text[i];
        if (inQuotes) {
            if (c == L'"') {
                if (i + 1 < text.size() && text[i + 1] == L'"') { cell += L'"'; i++; }
                else inQuotes = false;
            } else cell += c;
        } else {
            if (c == L'"') inQuotes = true;
            else if (c == delim) { row.push_back(trim(cell)); cell.clear(); }
            else if (c == L'\r') continue;
            else if (c == L'\n') {
                row.push_back(trim(cell));
                cell.clear();
                bool anyNonEmpty = any_of(row.begin(), row.end(), [](const S& x) { return !x.empty(); });
                if (anyNonEmpty) rows.push_back(std::move(row));
                row.clear();
            } else cell += c;
        }
    }
    if (!cell.empty() || !row.empty()) {
        row.push_back(trim(cell));
        bool anyNonEmpty = any_of(row.begin(), row.end(), [](const S& x) { return !x.empty(); });
        if (anyNonEmpty) rows.push_back(std::move(row));
    }
    return rows;
}

static bool loadTabularFileRows(const fs::path& path, vector<vector<S>>& outRows, S& errOut) {
    outRows.clear();
    S ext = lower(path.extension().wstring());
    if (ext == L".csv" || ext == L".tsv" || ext == L".txt") {
        S txt = decode(readFile(path));
        if (trim(txt).empty()) { errOut = L"Файл пуст."; return false; }
        wchar_t delim = L';';
        size_t nl = txt.find(L'\n');
        S firstLine = (nl == S::npos) ? txt : txt.substr(0, nl);
        size_t cTab = count(firstLine.begin(), firstLine.end(), L'\t');
        size_t cSemi = count(firstLine.begin(), firstLine.end(), L';');
        size_t cComma = count(firstLine.begin(), firstLine.end(), L',');
        if (cTab >= cSemi && cTab >= cComma && cTab > 0) delim = L'\t';
        else if (cSemi >= cComma && cSemi > 0) delim = L';';
        else if (cComma > 0) delim = L',';
        outRows = parseDelimitedRows(txt, delim);
        return !outRows.empty();
    }

    error_code ec;
    fs::path absPath = fs::absolute(path, ec);
    wchar_t tmpDir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmpDir);
    fs::path tsvOut = fs::path(tmpDir) / (L"pcbase_imp_" + to_wstring(GetCurrentProcessId()) + L"_" + to_wstring(GetTickCount64()) + L".tsv");

    S ps =
        L"$src='" + escapePsSingleQuote(absPath.wstring()) + L"'; "
        L"$dst='" + escapePsSingleQuote(tsvOut.wstring()) + L"'; "
        L"$rows = New-Object System.Collections.Generic.List[string]; "
        L"$done = $false; "
        L"try { "
        L"  $xl = New-Object -ComObject Excel.Application; "
        L"  $xl.Visible = $false; $xl.DisplayAlerts = $false; "
        L"  $wb = $xl.Workbooks.Open($src, 0, $true); "
        L"  $ws = $wb.Worksheets.Item(1); "
        L"  $ur = $ws.UsedRange; "
        L"  $rCnt = $ur.Rows.Count; $cCnt = $ur.Columns.Count; "
        L"  $vals = $ur.Value2; "
        L"  for ($r=1; $r -le $rCnt; $r++) { "
        L"    $line = New-Object System.Collections.Generic.List[string]; "
        L"    for ($c=1; $c -le $cCnt; $c++) { "
        L"      $v = if ($rCnt -eq 1 -and $cCnt -eq 1) { $vals } else { $vals[$r,$c] }; "
        L"      $s = if ($null -eq $v) { '' } else { [string]$v }; "
        L"      $s = ($s -replace '[\\r\\n\\t]+', ' ').Trim(); "
        L"      $line.Add($s) "
        L"    }; "
        L"    $rows.Add(($line -join \"`t\")) "
        L"  }; "
        L"  $wb.Close($false); $xl.Quit(); "
        L"  [System.Runtime.Interopservices.Marshal]::ReleaseComObject($ws) | Out-Null; "
        L"  [System.Runtime.Interopservices.Marshal]::ReleaseComObject($wb) | Out-Null; "
        L"  [System.Runtime.Interopservices.Marshal]::ReleaseComObject($xl) | Out-Null; "
        L"  $done = $true "
        L"} catch {} "
        L"if (-not $done) { "
        L"  $ext = [System.IO.Path]::GetExtension($src).ToLowerInvariant(); "
        L"  if ($ext -eq '.xlsx') { "
        L"    Add-Type -AssemblyName System.IO.Compression.FileSystem; "
        L"    $zip = [System.IO.Compression.ZipFile]::OpenRead($src); "
        L"    $sst = @(); "
        L"    $ssEntry = $zip.GetEntry('xl/sharedStrings.xml'); "
        L"    if ($ssEntry) { "
        L"      $sr = New-Object System.IO.StreamReader($ssEntry.Open()); "
        L"      [xml]$ssXml = $sr.ReadToEnd(); $sr.Close(); "
        L"      foreach ($si in $ssXml.sst.si) { "
        L"        $txt = ($si.SelectNodes('.//*[local-name()=\"t\"]') | ForEach-Object { $_.'#text' }) -join ''; "
        L"        $sst += $txt "
        L"      } "
        L"    }; "
        L"    $shEntry = $zip.Entries | Where-Object { $_.FullName -like 'xl/worksheets/sheet*.xml' } | Sort-Object FullName | Select-Object -First 1; "
        L"    if (-not $shEntry) { $zip.Dispose(); throw 'Не найден лист в XLSX' }; "
        L"    $sr2 = New-Object System.IO.StreamReader($shEntry.Open()); "
        L"    [xml]$shXml = $sr2.ReadToEnd(); $sr2.Close(); $zip.Dispose(); "
        L"    foreach ($row in $shXml.worksheet.sheetData.row) { "
        L"      $map = @{}; $maxIdx = -1; "
        L"      foreach ($c in $row.c) { "
        L"        $ref = [string]$c.r; $letters = ($ref -replace '[^A-Z]', ''); "
        L"        $colIdx = 0; foreach ($ch in $letters.ToCharArray()) { $colIdx = $colIdx * 26 + ([int][char]$ch - 64) }; $colIdx--; "
        L"        if ($colIdx -gt $maxIdx) { $maxIdx = $colIdx }; "
        L"        $val = ''; $t = [string]$c.t; "
        L"        if ($t -eq 's') { $idx = [int]$c.v; if ($idx -ge 0 -and $idx -lt $sst.Count) { $val = $sst[$idx] } } "
        L"        elseif ($t -eq 'inlineStr') { $val = ($c.SelectNodes('.//*[local-name()=\"t\"]') | ForEach-Object { $_.'#text' }) -join '' } "
        L"        else { $val = [string]$c.v }; "
        L"        $map[$colIdx] = ($val -replace '[\\r\\n\\t]+', ' ').Trim() "
        L"      }; "
        L"      if ($maxIdx -ge 0) { "
        L"        $arr = for ($k=0; $k -le $maxIdx; $k++) { if ($map.ContainsKey($k)) { $map[$k] } else { '' } }; "
        L"        $rows.Add(($arr -join \"`t\")) "
        L"      } "
        L"    }; "
        L"    $done = $true "
        L"  } "
        L"}; "
        L"if (-not $done) { "
        L"  $raw = [System.IO.File]::ReadAllText($src, [System.Text.Encoding]::UTF8); "
        L"  if ($raw -match '<tr\\b') { "
        L"    $trMatches = [regex]::Matches($raw, '(?is)<tr[^>]*>(.*?)</tr>'); "
        L"    foreach ($tr in $trMatches) { "
        L"      $tdMatches = [regex]::Matches($tr.Groups[1].Value, '(?is)<t[dh][^>]*>(.*?)</t[dh]>'); "
        L"      if ($tdMatches.Count -gt 0) { "
        L"        $vals = foreach ($td in $tdMatches) { "
        L"          $tx = [regex]::Replace($td.Groups[1].Value, '(?is)<[^>]+>', ' '); "
        L"          ([System.Net.WebUtility]::HtmlDecode($tx) -replace '[\\r\\n\\t]+', ' ').Trim() "
        L"        }; "
        L"        $rows.Add(($vals -join \"`t\")) "
        L"      } "
        L"    }; "
        L"    $done = ($rows.Count -gt 0) "
        L"  } "
        L"}; "
        L"if (-not $done) { throw 'Не удалось прочитать Excel-файл (нужен установленный Excel или формат XLSX/HTML-XLS).' }; "
        L"$utf8 = New-Object System.Text.UTF8Encoding($false); "
        L"[System.IO.File]::WriteAllLines($dst, $rows, $utf8)";

    S psOut;
    bool ok = runPs(ps, 45000, psOut);
    if (!ok || !fs::exists(tsvOut, ec)) {
        fs::remove(tsvOut, ec);
        errOut = trim(psOut).empty() ? L"Не удалось прочитать файл Excel." : trim(psOut);
        return false;
    }

    S tsvText = decode(readFile(tsvOut));
    fs::remove(tsvOut, ec);
    outRows = parseDelimitedRows(tsvText, L'\t');
    if (outRows.empty()) {
        errOut = L"В файле не найдено ни одной непустой строки.";
        return false;
    }
    return true;
}

struct ExcelImportStats {
    int updated = 0;
    int added = 0;
    int skippedNoName = 0;
    int mappedCols = 0;
};

static bool importFromExcelFile(const fs::path& path, ExcelImportStats& stats, S& errOut) {
    vector<vector<S>> rows;
    if (!loadTabularFileRows(path, rows, errOut)) return false;
    if (rows.size() < 2) {
        errOut = L"Файл должен содержать строку заголовков и хотя бы одну строку данных.";
        return false;
    }

    vector<int> colMap(rows[0].size(), -1);
    int nameCol = -1;
    for (size_t c = 0; c < rows[0].size(); c++) {
        int f = mapImportedHeaderToField(rows[0][c]);
        colMap[c] = f;
        if (f >= 0) stats.mappedCols++;
        if (f == F_NAME) nameCol = (int)c;
    }
    if (nameCol < 0) {
        errOut = L"Не найдена обязательная колонка «Имя ПК» (или «name» / «hostname» / «компьютер»).";
        return false;
    }

    for (size_t r = 1; r < rows.size(); r++) {
        const auto& row = rows[r];
        S pcName = (size_t)nameCol < row.size() ? clean(row[nameCol]) : L"";
        if (pcName.empty()) {
            stats.skippedNoName++;
            continue;
        }
        int idx = findByName(pcName);
        if (idx >= 0) {
            for (size_t c = 0; c < row.size() && c < colMap.size(); c++) {
                int f = colMap[c];
                if (f < 0 || f == F_NAME) continue;
                S val = (f == F_NOTE) ? cleanNote(row[c]) : clean(row[c]);
                if (!val.empty()) db[idx][f] = val;
            }
            if (db[idx][F_DISKTYPE].empty() && !db[idx][F_DISKMODEL].empty()) {
                vector<S> dtypes;
                for (auto& m : splitBy(db[idx][F_DISKMODEL], L';'))
                    dtypes.push_back(detectDriveTypeFromModelAndInfo(m, db[idx][F_DISKIF]));
                db[idx][F_DISKTYPE] = joinDriveTypesSummary(dtypes);
            }
            stats.updated++;
        } else {
            Pc np(NF);
            np[F_NAME] = pcName;
            for (size_t c = 0; c < row.size() && c < colMap.size(); c++) {
                int f = colMap[c];
                if (f < 0 || f == F_NAME) continue;
                np[f] = (f == F_NOTE) ? cleanNote(row[c]) : clean(row[c]);
            }
            if (np[F_DISKTYPE].empty() && !np[F_DISKMODEL].empty()) {
                vector<S> dtypes;
                for (auto& m : splitBy(np[F_DISKMODEL], L';'))
                    dtypes.push_back(detectDriveTypeFromModelAndInfo(m, np[F_DISKIF]));
                np[F_DISKTYPE] = joinDriveTypesSummary(dtypes);
            }
            db.push_back(std::move(np));
            stats.added++;
        }
    }

    sortDbByName();
    if (!saveDb()) {
        errOut = L"Ошибка сохранения базы после импорта.";
        return false;
    }
    return true;
}

// ---------- интерфейс ----------
HWND hMain, hList, hSearch, hStat, hProg, hBarHost, hTip, hBtnClear;
HFONT hFont, hFontBold;
vector<size_t> shown;
vector<int> visCols;
int sortCol = F_NAME;
bool sortAsc = true;
atomic<bool> busy(false);
atomic<bool> gCancelRequested(false);
vector<set<S>> colFilters(NF);
HWND hFilterDrop = nullptr;
int filterDropCol = -1;
vector<S> filterDropItems;
WNDPROC origListProc = nullptr;
int gTipRow = -1, gTipCol = -1;
bool gTipTracking = false;
wstring gTipText;

// Поиск следующего/предыдущего совпадения в таблице
S gLastFindQuery;
int gLastFindRow = -1;
int gLastFindCol = -1;

// Предвычисленные цвета и кеш парсинга строк пинга для быстрой отрисовки списка
COLORREF gColOnlineBg = RGB(223, 246, 226);
COLORREF gColOnlineFg = RGB(14, 110, 32);
COLORREF gColOfflineBg = RGB(253, 224, 224);
COLORREF gColOfflineFg = RGB(170, 20, 20);
COLORREF gColAltRowBg = RGB(248, 250, 252);
COLORREF gColWarnBg = RGB(255, 243, 205);
COLORREF gColWarnFg = RGB(133, 100, 4);
COLORREF gColSsdBg = RGB(224, 242, 254);
COLORREF gColSsdFg = RGB(7, 89, 133);
COLORREF gColHddBg = RGB(241, 245, 249);
COLORREF gColHddFg = RGB(51, 65, 85);

enum {
    ID_ADD = 101, ID_DEL, ID_SCAN, ID_PING, ID_ONE, ID_ALL, ID_CFG, ID_EDIT, ID_CLEAR, ID_EXPORT,
    ID_IMPORT_XLS, ID_UPTIME, ID_COLS, ID_SOCKETS_WEB, ID_HDDSSD_WEB, ID_AD_LOOKUP, ID_CANCEL_OP,
    ID_FIND_NEXT, ID_FIND_PREV, ID_OPEN_TC, ID_COPY_CELL = 200
};

int colField(int sub) { return (sub >= 0 && sub < (int)visCols.size()) ? visCols[sub] : -1; }
int fieldSub(int f) {
    for (size_t i = 0; i < visCols.size(); i++) if (visCols[i] == f) return (int)i;
    return -1;
}

void buildColumns(bool keepSavedWidths) {
    vector<int> saved(NF, 0);
    if (keepSavedWidths) {
        for (size_t i = 0; i < visCols.size(); i++)
            saved[visCols[i]] = ListView_GetColumnWidth(hList, (int)i);
    }
    while (ListView_DeleteColumn(hList, 0)) {}
    visCols.clear();
    for (int f = 0; f < NF; f++) {
        bool any = (f == F_NAME || f == F_FIO || f == F_IP || f == F_PING);
        if (!any) {
            for (auto& p : db) if (!p[f].empty()) { any = true; break; }
        }
        if (any) visCols.push_back(f);
    }
    LVCOLUMNW c{}; c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    for (size_t i = 0; i < visCols.size(); i++) {
        int f = visCols[i];
        S hdr = S(LBL[f]) + (colFilters[f].empty() ? L"" : L" [▼]");
        c.pszText = (LPWSTR)hdr.c_str();
        c.cx = saved[f] > 0 ? saved[f] : COLW[f];
        c.iSubItem = (int)i;
        ListView_InsertColumn(hList, (int)i, &c);
    }
}

void status(const S& s) { SetWindowTextW(hStat, s.c_str()); }

void setBusy(bool b) {
    busy = b;
    if (!b) gCancelRequested = false;
    EnableWindow(GetDlgItem(hMain, ID_SCAN), !b);
    EnableWindow(GetDlgItem(hMain, ID_PING), !b);
    EnableWindow(GetDlgItem(hMain, ID_UPTIME), !b);
    EnableWindow(GetDlgItem(hMain, ID_AD_LOOKUP), !b);
    EnableWindow(GetDlgItem(hMain, ID_ONE), !b);
    EnableWindow(GetDlgItem(hMain, ID_ALL), !b);
    EnableWindow(GetDlgItem(hMain, ID_SOCKETS_WEB), !b);
    EnableWindow(GetDlgItem(hMain, ID_HDDSSD_WEB), !b);
    EnableWindow(GetDlgItem(hMain, ID_IMPORT_XLS), !b);
    EnableWindow(GetDlgItem(hMain, ID_ADD), !b);
    EnableWindow(GetDlgItem(hMain, ID_DEL), !b);
    ShowWindow(GetDlgItem(hMain, ID_CANCEL_OP), b ? SW_SHOW : SW_HIDE);
    EnableWindow(GetDlgItem(hMain, ID_CANCEL_OP), b);
    ShowWindow(hProg, b ? SW_SHOW : SW_HIDE);
    if (!b) SendMessageW(hProg, PBM_SETPOS, 0, 0);
    RECT rc; GetClientRect(hMain, &rc);
    SendMessageW(hMain, WM_SIZE, 0, MAKELPARAM(rc.right, rc.bottom));
}

void updateColumnHeaders() {
    for (size_t i = 0; i < visCols.size(); i++) {
        int f = visCols[i];
        S hdr = S(LBL[f]) + (colFilters[f].empty() ? L"" : L" [▼]");
        if (f == sortCol) hdr += sortAsc ? L" ▲" : L" ▼";
        LVCOLUMNW c{}; c.mask = LVCF_TEXT; c.pszText = (LPWSTR)hdr.c_str();
        ListView_SetColumn(hList, (int)i, &c);
    }
}

bool matchFilter(const Pc& p, const S& q) {
    if (q.empty()) return true;
    for (auto& x : p) if (lower(x).find(q) != S::npos) return true;
    return false;
}

bool matchColumnFilters(const Pc& p) {
    for (int f = 0; f < NF; f++) {
        if (colFilters[f].empty()) continue;
        if (colFilters[f].find(p[f]) == colFilters[f].end()) return false;
    }
    return true;
}

bool hasAnyColumnFilter() {
    for (int f = 0; f < NF; f++) if (!colFilters[f].empty()) return true;
    return false;
}

void refresh() {
    wchar_t buf[256]; GetWindowTextW(hSearch, buf, 256);
    S q = lower(trim(buf));
    if (hBtnClear) EnableWindow(hBtnClear, !q.empty() || hasAnyColumnFilter());

    set<S> prevSelected;
    int sel = -1;
    while ((sel = ListView_GetNextItem(hList, sel, LVNI_SELECTED)) >= 0) {
        if ((size_t)sel < shown.size()) prevSelected.insert(db[shown[sel]][F_NAME]);
    }

    shown.clear();
    for (size_t i = 0; i < db.size(); i++)
        if (matchFilter(db[i], q) && matchColumnFilters(db[i])) shown.push_back(i);

    sort(shown.begin(), shown.end(), [](size_t a, size_t b) {
        S sa = lower(db[a][sortCol]), sb = lower(db[b][sortCol]);
        return sortAsc ? sa < sb : sa > sb;
    });

    SendMessageW(hList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(hList);
    LVITEMW it{}; it.mask = LVIF_TEXT;
    for (size_t row = 0; row < shown.size(); row++) {
        size_t i = shown[row];
        it.iItem = (int)row;
        it.iSubItem = 0;
        it.pszText = (LPWSTR)db[i][visCols[0]].c_str();
        ListView_InsertItem(hList, &it);
        for (size_t col = 1; col < visCols.size(); col++)
            ListView_SetItemText(hList, (int)row, (int)col, (LPWSTR)db[i][visCols[col]].c_str());
        if (prevSelected.count(db[i][F_NAME]))
            ListView_SetItemState(hList, (int)row, LVIS_SELECTED, LVIS_SELECTED);
    }
    SendMessageW(hList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hList, nullptr, TRUE);

    updateColumnHeaders();

    int onlineCnt = 0;
    for (size_t i : shown) if (isOnlinePingValue(db[i][F_PING])) onlineCnt++;
    S st = L"Показано: " + to_wstring(shown.size()) + L" из " + to_wstring(db.size()) +
           L"   |   Онлайн: " + to_wstring(onlineCnt);
    if (hasAnyColumnFilter()) st += L"   |   Фильтры по колонкам активны";
    status(st);
}

void reloadAndRefresh(bool keepWidths = true) {
    buildColumns(keepWidths);
    refresh();
}

// ---------- поиск по таблице (F3 / Shift+F3) ----------
void findInTable(bool forward) {
    wchar_t buf[256]; GetWindowTextW(hSearch, buf, 256);
    S q = lower(trim(buf));
    if (q.empty()) {
        SetFocus(hSearch);
        status(L"Введите текст для поиска в поле поиска.");
        return;
    }
    if (shown.empty() || visCols.empty()) {
        status(L"Нет строк для поиска.");
        return;
    }

    int nRows = (int)shown.size();
    int nCols = (int)visCols.size();

    if (q != gLastFindQuery) {
        gLastFindQuery = q;
        gLastFindRow = -1;
        gLastFindCol = -1;
    }

    int startRow = ListView_GetNextItem(hList, -1, LVNI_SELECTED);
    int startCol = 0;
    if (startRow >= 0 && startRow == gLastFindRow && gLastFindCol >= 0) {
        startCol = gLastFindCol;
    } else if (startRow < 0) {
        startRow = forward ? 0 : nRows - 1;
        startCol = forward ? -1 : nCols;
    } else {
        startCol = forward ? -1 : nCols;
    }

    int totalCells = nRows * nCols;
    int curLinear = startRow * nCols + startCol;

    for (int step = 1; step <= totalCells; step++) {
        int nextLinear = forward
            ? (curLinear + step + totalCells) % totalCells
            : (curLinear - step + totalCells * 2) % totalCells;
        int r = nextLinear / nCols;
        int c = nextLinear % nCols;
        int f = visCols[c];
        if (lower(db[shown[r]][f]).find(q) != S::npos) {
            ListView_SetItemState(hList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_SetItemState(hList, r, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(hList, r, FALSE);
            gLastFindRow = r;
            gLastFindCol = c;
            status(L"Найдено: строка " + to_wstring(r + 1) + L", колонка «" + S(LBL[f]) + L"» (" + db[shown[r]][F_NAME] + L")");
            return;
        }
    }
    status(L"Совпадений не найдено.");
}

// ---------- поиск и открытие репорта в Total Commander ----------
S findTotalCommanderExe() {
    const wchar_t* candidates[] = {
        L"C:\\totalcmd\\TOTALCMD64.EXE",
        L"C:\\totalcmd\\TOTALCMD.EXE",
        L"C:\\Program Files\\totalcmd\\TOTALCMD64.EXE",
        L"C:\\Program Files\\totalcmd\\TOTALCMD.EXE",
        L"C:\\Program Files (x86)\\totalcmd\\TOTALCMD.EXE",
        L"D:\\totalcmd\\TOTALCMD64.EXE",
        L"D:\\totalcmd\\TOTALCMD.EXE"
    };
    error_code ec;
    for (const wchar_t* c : candidates) {
        if (fs::exists(c, ec)) return c;
    }

    HKEY roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
    const wchar_t* subKeys[] = {
        L"Software\\Ghisler\\Total Commander",
        L"SOFTWARE\\WOW6432Node\\Ghisler\\Total Commander"
    };
    for (HKEY root : roots) {
        for (const wchar_t* sk : subKeys) {
            HKEY hk = nullptr;
            if (RegOpenKeyExW(root, sk, 0, KEY_READ, &hk) == ERROR_SUCCESS) {
                wchar_t dir[MAX_PATH]{};
                DWORD sz = sizeof(dir);
                if (RegQueryValueExW(hk, L"InstallDir", nullptr, nullptr, (LPBYTE)dir, &sz) == ERROR_SUCCESS && dir[0]) {
                    fs::path d(dir);
                    if (fs::exists(d / L"TOTALCMD64.EXE", ec)) { RegCloseKey(hk); return (d / L"TOTALCMD64.EXE").wstring(); }
                    if (fs::exists(d / L"TOTALCMD.EXE", ec)) { RegCloseKey(hk); return (d / L"TOTALCMD.EXE").wstring(); }
                }
                RegCloseKey(hk);
            }
        }
    }

    for (const wchar_t* exeName : { L"TOTALCMD64.EXE", L"TOTALCMD.EXE" }) {
        wchar_t found[MAX_PATH]{};
        if (SearchPathW(nullptr, exeName, nullptr, MAX_PATH, found, nullptr) > 0)
            return found;
    }
    return L"";
}

void showSelectedReportInTotalCommander() {
    int sel = ListView_GetNextItem(hList, -1, LVNI_SELECTED);
    if (sel < 0 || (size_t)sel >= shown.size()) {
        MessageBoxW(hMain, L"Выберите компьютер в таблице.", L"pcbase", MB_ICONINFORMATION);
        return;
    }
    size_t dbIdx = shown[sel];
    if (db[dbIdx][F_FILE].empty()) {
        MessageBoxW(hMain, L"У выбранного ПК не указан файл репорта.", L"pcbase", MB_ICONINFORMATION);
        return;
    }

    error_code ec;
    fs::path fullReport = fs::absolute(fs::path(cfg.reports) / db[dbIdx][F_FILE], ec);
    if (!fs::exists(fullReport, ec)) {
        MessageBoxW(hMain, (L"Файл репорта не найден:\n" + fullReport.wstring()).c_str(), L"pcbase", MB_ICONWARNING);
        return;
    }

    S tcExe = findTotalCommanderExe();
    if (tcExe.empty()) {
        MessageBoxW(hMain,
            L"Total Commander не найден на компьютере.\n"
            L"Проверьте стандартные пути (C:\\totalcmd\\, Program Files\\totalcmd\\) или переменную PATH.",
            L"pcbase", MB_ICONWARNING);
        return;
    }

    S args = L"/O /T /A /L=\"" + fullReport.wstring() + L"\"";
    HINSTANCE res = ShellExecuteW(hMain, L"open", tcExe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
    if ((INT_PTR)res <= 32) {
        MessageBoxW(hMain, L"Не удалось запустить Total Commander.", L"pcbase", MB_ICONERROR);
    } else {
        status(L"Открыто в Total Commander: " + fullReport.filename().wstring());
    }
}

// ---------- фильтр по колонке (выпадающий список с чекбоксами) ----------
void closeFilterDrop() {
    if (hFilterDrop) {
        DestroyWindow(hFilterDrop);
        hFilterDrop = nullptr;
    }
    filterDropCol = -1;
}

LRESULT CALLBACK filterDropProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_COMMAND: {
            int id = LOWORD(wp);
            if (id == 1001) { // Применить
                HWND hLv = GetDlgItem(hw, 1004);
                int cnt = ListView_GetItemCount(hLv);
                set<S> chosen;
                bool allChecked = true;
                for (int i = 0; i < cnt; i++) {
                    if (ListView_GetCheckState(hLv, i)) chosen.insert(filterDropItems[i]);
                    else allChecked = false;
                }
                if (filterDropCol >= 0 && filterDropCol < NF) {
                    if (allChecked || chosen.empty()) colFilters[filterDropCol].clear();
                    else colFilters[filterDropCol] = chosen;
                }
                closeFilterDrop();
                refresh();
                return 0;
            }
            if (id == 1002) { // Сбросить
                if (filterDropCol >= 0 && filterDropCol < NF) colFilters[filterDropCol].clear();
                closeFilterDrop();
                refresh();
                return 0;
            }
            if (id == 1003) { // Выделить все / Снять все
                HWND hLv = GetDlgItem(hw, 1004);
                int cnt = ListView_GetItemCount(hLv);
                bool anyUnchecked = false;
                for (int i = 0; i < cnt; i++) if (!ListView_GetCheckState(hLv, i)) { anyUnchecked = true; break; }
                for (int i = 0; i < cnt; i++) ListView_SetCheckState(hLv, i, anyUnchecked ? TRUE : FALSE);
                return 0;
            }
            if (id == IDCANCEL) {
                closeFilterDrop();
                return 0;
            }
            break;
        }
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                closeFilterDrop();
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                closeFilterDrop();
                return 0;
            }
            break;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

void showColumnFilterPopup(int subCol) {
    int f = colField(subCol);
    if (f < 0) return;

    if (hFilterDrop && filterDropCol == f) {
        closeFilterDrop();
        return;
    }
    closeFilterDrop();

    set<S> uniq;
    for (const auto& p : db) uniq.insert(p[f]);
    filterDropItems.assign(uniq.begin(), uniq.end());
    sort(filterDropItems.begin(), filterDropItems.end(), [](const S& a, const S& b) {
        if (a.empty() != b.empty()) return a.empty();
        return lower(a) < lower(b);
    });

    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = filterDropProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = L"PcbaseFilterPopup";
        RegisterClassW(&wc);
        reg = true;
    }

    HWND hHdr = ListView_GetHeader(hList);
    RECT hrc{};
    Header_GetItemRect(hHdr, subCol, &hrc);
    POINT pt{ hrc.left, hrc.bottom };
    ClientToScreen(hHdr, &pt);

    int w = 270, h = 320;
    RECT wa{}; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    if (pt.x + w > wa.right) pt.x = max<LONG>(wa.left, wa.right - w);
    if (pt.y + h > wa.bottom) pt.y = max<LONG>(wa.top, pt.y - h - (hrc.bottom - hrc.top));

    filterDropCol = f;
    hFilterDrop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"PcbaseFilterPopup", L"",
                                  WS_POPUP | WS_BORDER, pt.x, pt.y, w, h, hMain, nullptr, GetModuleHandleW(nullptr), nullptr);

    HWND hToggleAll = CreateWindowW(L"BUTTON", L"Выделить / снять все", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                    8, 8, w - 16, 24, hFilterDrop, (HMENU)1003, nullptr, nullptr);
    HWND hLv = CreateWindowW(WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL,
                             8, 38, w - 16, h - 82, hFilterDrop, (HMENU)1004, nullptr, nullptr);
    ListView_SetExtendedListViewStyle(hLv, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
    LVCOLUMNW col{}; col.mask = LVCF_WIDTH; col.cx = w - 42;
    ListView_InsertColumn(hLv, 0, &col);

    HWND hOk = CreateWindowW(L"BUTTON", L"Применить", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                             8, h - 36, (w - 22) / 2, 28, hFilterDrop, (HMENU)1001, nullptr, nullptr);
    HWND hClr = CreateWindowW(L"BUTTON", L"Сбросить", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                              14 + (w - 22) / 2, h - 36, (w - 22) / 2, 28, hFilterDrop, (HMENU)1002, nullptr, nullptr);

    SendMessageW(hToggleAll, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(hLv, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(hOk, WM_SETFONT, (WPARAM)hFontBold, TRUE);
    SendMessageW(hClr, WM_SETFONT, (WPARAM)hFont, TRUE);

    bool noFilterYet = colFilters[f].empty();
    for (size_t i = 0; i < filterDropItems.size(); i++) {
        S disp = filterDropItems[i].empty() ? L"(Пусто)" : filterDropItems[i];
        LVITEMW it{}; it.mask = LVIF_TEXT; it.iItem = (int)i; it.pszText = (LPWSTR)disp.c_str();
        ListView_InsertItem(hLv, &it);
        bool chk = noFilterYet || (colFilters[f].find(filterDropItems[i]) != colFilters[f].end());
        ListView_SetCheckState(hLv, (int)i, chk ? TRUE : FALSE);
    }

    ShowWindow(hFilterDrop, SW_SHOW);
    SetForegroundWindow(hFilterDrop);
    SetFocus(hLv);
}

// ---------- редактор строки (окно с прокруткой) ----------
struct EditDlg {
    Pc p;
    bool ok = false;
    vector<HWND> ed;
    HWND scroll = nullptr;
    int maxScroll = 0;
};

void scrollEdit(HWND hw, EditDlg* d, int pos) {
    int old = GetScrollPos(hw, SB_VERT);
    pos = max(0, min(d->maxScroll, pos));
    SetScrollPos(hw, SB_VERT, pos, TRUE);
    ScrollWindowEx(d->scroll, 0, old - pos, nullptr, nullptr, nullptr, nullptr, SW_SCROLLCHILDREN | SW_INVALIDATE);
}

LRESULT CALLBACK scrollHostProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COMMAND) return SendMessageW(GetParent(hw), msg, wp, lp);
    if (msg == WM_CTLCOLORSTATIC) {
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

LRESULT CALLBACK editProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    EditDlg* d = (EditDlg*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            d = (EditDlg*)((CREATESTRUCTW*)lp)->lpCreateParams;
            SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)d);
            d->ed.resize(NF);
            RECT cr; GetClientRect(hw, &cr);
            int barH = 44;
            d->scroll = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                                      0, 0, cr.right, cr.bottom - barH, hw, nullptr, nullptr, nullptr);
            SetWindowLongPtrW(d->scroll, GWLP_WNDPROC, (LONG_PTR)scrollHostProc);
            int y = 12, contentH = 12;
            for (int i = 0; i < NF; i++) {
                bool isNote = (i == F_NOTE);
                int h = isNote ? 60 : 24;
                HWND st = CreateWindowW(L"STATIC", LBL[i], WS_CHILD | WS_VISIBLE,
                                        14, y + 3, 185, 20, d->scroll, nullptr, nullptr, nullptr);
                DWORD style = WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP |
                              (isNote ? (ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL) : ES_AUTOHSCROLL);
                S val = d->p[i];
                if (isNote) {
                    S ml;
                    for (size_t k = 0; k < val.size(); k++) {
                        if (val.compare(k, 3, L" / ") == 0) { ml += L"\r\n"; k += 2; }
                        else ml += val[k];
                    }
                    val = ml;
                }
                d->ed[i] = CreateWindowW(L"EDIT", val.c_str(), style,
                                         205, y, 420, h, d->scroll, (HMENU)(INT_PTR)(500 + i), nullptr, nullptr);
                SendMessageW(st, WM_SETFONT, (WPARAM)hFont, TRUE);
                SendMessageW(d->ed[i], WM_SETFONT, (WPARAM)hFont, TRUE);
                y += h + 6;
                contentH = y + 8;
            }
            d->maxScroll = max(0, contentH - (cr.bottom - barH));
            SCROLLINFO si{sizeof si, SIF_RANGE | SIF_PAGE, 0, contentH, (UINT)(cr.bottom - barH), 0, 0};
            SetScrollInfo(hw, SB_VERT, &si, TRUE);

            HWND ok = CreateWindowW(L"BUTTON", L"Сохранить", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                    390, cr.bottom - 36, 115, 28, hw, (HMENU)IDOK, nullptr, nullptr);
            HWND ca = CreateWindowW(L"BUTTON", L"Отмена", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                    515, cr.bottom - 36, 110, 28, hw, (HMENU)IDCANCEL, nullptr, nullptr);
            SendMessageW(ok, WM_SETFONT, (WPARAM)hFontBold, TRUE);
            SendMessageW(ca, WM_SETFONT, (WPARAM)hFont, TRUE);
            SetFocus(d->ed[0]);
            return 0;
        }
        case WM_VSCROLL: {
            int pos = GetScrollPos(hw, SB_VERT);
            switch (LOWORD(wp)) {
                case SB_LINEUP: pos -= 30; break;
                case SB_LINEDOWN: pos += 30; break;
                case SB_PAGEUP: pos -= 240; break;
                case SB_PAGEDOWN: pos += 240; break;
                case SB_THUMBTRACK: pos = HIWORD(wp); break;
            }
            scrollEdit(hw, d, pos);
            return 0;
        }
        case WM_MOUSEWHEEL:
            scrollEdit(hw, d, GetScrollPos(hw, SB_VERT) - GET_WHEEL_DELTA_WPARAM(wp) / 2);
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK) {
                for (int i = 0; i < NF; i++) {
                    int n = GetWindowTextLengthW(d->ed[i]);
                    S b(n, 0);
                    if (n > 0) GetWindowTextW(d->ed[i], &b[0], n + 1);
                    d->p[i] = (i == F_NOTE) ? cleanNote(b) : clean(b);
                }
                if (d->p[F_NAME].empty()) {
                    MessageBoxW(hw, L"Укажите имя компьютера.", L"pcbase", MB_ICONWARNING);
                    return 0;
                }
                d->ok = true;
                DestroyWindow(hw);
                return 0;
            }
            if (LOWORD(wp) == IDCANCEL) { DestroyWindow(hw); return 0; }
            break;
        case WM_CTLCOLORSTATIC:
            SetBkMode((HDC)wp, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        case WM_CLOSE: DestroyWindow(hw); return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

bool editDialog(Pc& p, const wchar_t* title) {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{}; wc.lpfnWndProc = editProc; wc.hInstance = GetModuleHandleW(nullptr);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = L"PcbaseEdit"; RegisterClassW(&wc); reg = true;
    }
    EditDlg d{p};
    RECT r; GetWindowRect(hMain, &r);
    int w = 665, h = 620;
    HWND hw = CreateWindowExW(WS_EX_DLGMODALFRAME, L"PcbaseEdit", title,
                              WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VSCROLL | WS_VISIBLE,
                              r.left + (r.right - r.left - w) / 2, r.top + (r.bottom - r.top - h) / 2,
                              w, h, hMain, nullptr, GetModuleHandleW(nullptr), &d);
    EnableWindow(hMain, FALSE);
    MSG m;
    while (IsWindow(hw) && GetMessageW(&m, nullptr, 0, 0)) {
        if (!IsDialogMessageW(hw, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
    EnableWindow(hMain, TRUE);
    SetForegroundWindow(hMain);
    if (d.ok) p = d.p;
    return d.ok;
}

// ---------- диалог настроек ----------
struct CfgDlg { HWND r, s, ad; bool ok = false; };
LRESULT CALLBACK cfgProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    CfgDlg* d = (CfgDlg*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            d = (CfgDlg*)((CREATESTRUCTW*)lp)->lpCreateParams;
            SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)d);
            HWND l1 = CreateWindowW(L"STATIC", L"Папка репортов:", WS_CHILD | WS_VISIBLE, 14, 16, 135, 20, hw, nullptr, nullptr, nullptr);
            d->r = CreateWindowW(L"EDIT", cfg.reports.c_str(), WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 155, 13, 270, 24, hw, nullptr, nullptr, nullptr);
            HWND b1 = CreateWindowW(L"BUTTON", L"...", WS_CHILD | WS_VISIBLE, 430, 13, 32, 24, hw, (HMENU)10, nullptr, nullptr);

            HWND l2 = CreateWindowW(L"STATIC", L"Скрипт репорта:", WS_CHILD | WS_VISIBLE, 14, 48, 135, 20, hw, nullptr, nullptr, nullptr);
            d->s = CreateWindowW(L"EDIT", cfg.script.c_str(), WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 155, 45, 270, 24, hw, nullptr, nullptr, nullptr);
            HWND b2 = CreateWindowW(L"BUTTON", L"...", WS_CHILD | WS_VISIBLE, 430, 45, 32, 24, hw, (HMENU)11, nullptr, nullptr);

            HWND l3 = CreateWindowW(L"STATIC", L"Скрипт поиска AD:", WS_CHILD | WS_VISIBLE, 14, 80, 135, 20, hw, nullptr, nullptr, nullptr);
            d->ad = CreateWindowW(L"EDIT", cfg.adScript.c_str(), WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 155, 77, 270, 24, hw, nullptr, nullptr, nullptr);
            HWND b3 = CreateWindowW(L"BUTTON", L"...", WS_CHILD | WS_VISIBLE, 430, 77, 32, 24, hw, (HMENU)12, nullptr, nullptr);

            HWND ok = CreateWindowW(L"BUTTON", L"Сохранить", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 250, 118, 100, 28, hw, (HMENU)IDOK, nullptr, nullptr);
            HWND ca = CreateWindowW(L"BUTTON", L"Отмена", WS_CHILD | WS_VISIBLE, 360, 118, 102, 28, hw, (HMENU)IDCANCEL, nullptr, nullptr);
            for (HWND h : {l1, d->r, b1, l2, d->s, b2, l3, d->ad, b3, ok, ca}) SendMessageW(h, WM_SETFONT, (WPARAM)hFont, TRUE);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == 10) {
                BROWSEINFOW bi{hw, nullptr, nullptr, L"Выберите папку с репортами AIDA64", BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE};
                if (PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&bi)) {
                    wchar_t p[MAX_PATH];
                    if (SHGetPathFromIDListW(id, p)) SetWindowTextW(d->r, p);
                    CoTaskMemFree(id);
                }
            } else if (LOWORD(wp) == 11) {
                wchar_t p[MAX_PATH] = {}; GetWindowTextW(d->s, p, MAX_PATH);
                OPENFILENAMEW of{sizeof of, hw}; of.lpstrFile = p; of.nMaxFile = MAX_PATH;
                of.lpstrFilter = L"Скрипты (*.cmd;*.bat;*.ps1)\0*.cmd;*.bat;*.ps1\0Все файлы\0*.*\0";
                of.Flags = OFN_FILEMUSTEXIST;
                if (GetOpenFileNameW(&of)) SetWindowTextW(d->s, p);
            } else if (LOWORD(wp) == 12) {
                wchar_t p[MAX_PATH] = {}; GetWindowTextW(d->ad, p, MAX_PATH);
                OPENFILENAMEW of{sizeof of, hw}; of.lpstrFile = p; of.nMaxFile = MAX_PATH;
                of.lpstrFilter = L"Скрипт PowerShell (*.ps1)\0*.ps1\0Все файлы\0*.*\0";
                if (GetSaveFileNameW(&of)) SetWindowTextW(d->ad, p);
            } else if (LOWORD(wp) == IDOK) {
                wchar_t a[MAX_PATH], b[MAX_PATH], c[MAX_PATH];
                GetWindowTextW(d->r, a, MAX_PATH);
                GetWindowTextW(d->s, b, MAX_PATH);
                GetWindowTextW(d->ad, c, MAX_PATH);
                cfg.reports = trim(a);
                cfg.script = trim(b);
                cfg.adScript = trim(c).empty() ? L"ad_lookup.ps1" : trim(c);
                saveCfg(); d->ok = true; DestroyWindow(hw);
            } else if (LOWORD(wp) == IDCANCEL) DestroyWindow(hw);
            return 0;
        case WM_CTLCOLORSTATIC:
            SetBkMode((HDC)wp, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        case WM_CLOSE: DestroyWindow(hw); return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

void configDialog() {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{}; wc.lpfnWndProc = cfgProc; wc.hInstance = GetModuleHandleW(nullptr);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = L"PcbaseCfg"; RegisterClassW(&wc); reg = true;
    }
    CfgDlg d;
    RECT r; GetWindowRect(hMain, &r);
    int w = 485, h = 195;
    HWND hw = CreateWindowExW(WS_EX_DLGMODALFRAME, L"PcbaseCfg", L"Настройки", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                              r.left + (r.right - r.left - w) / 2, r.top + (r.bottom - r.top - h) / 2, w, h, hMain, nullptr, GetModuleHandleW(nullptr), &d);
    EnableWindow(hMain, FALSE);
    MSG m;
    while (IsWindow(hw) && GetMessageW(&m, nullptr, 0, 0)) {
        if (!IsDialogMessageW(hw, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
    EnableWindow(hMain, TRUE);
    SetForegroundWindow(hMain);
}

// ---------- выбор колонок для экспорта ----------
struct ExportDlg { HWND lv; vector<int> chosen; bool ok = false, allRows = true; };
LRESULT CALLBACK expProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    ExportDlg* d = (ExportDlg*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            d = (ExportDlg*)((CREATESTRUCTW*)lp)->lpCreateParams;
            SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)d);
            HWND cap = CreateWindowW(L"STATIC", L"Выберите колонки для выгрузки:", WS_CHILD | WS_VISIBLE, 14, 12, 340, 20, hw, nullptr, nullptr, nullptr);
            d->lv = CreateWindowW(WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL,
                                  14, 36, 360, 320, hw, nullptr, nullptr, nullptr);
            ListView_SetExtendedListViewStyle(d->lv, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
            LVCOLUMNW c{}; c.mask = LVCF_WIDTH; c.cx = 330;
            ListView_InsertColumn(d->lv, 0, &c);
            LVITEMW it{}; it.mask = LVIF_TEXT;
            for (int f = 0; f < NF; f++) {
                it.iItem = f; it.pszText = (LPWSTR)LBL[f];
                ListView_InsertItem(d->lv, &it);
                ListView_SetCheckState(d->lv, f, fieldSub(f) >= 0 ? TRUE : FALSE);
            }
            HWND ba = CreateWindowW(L"BUTTON", L"Все", WS_CHILD | WS_VISIBLE, 14, 366, 75, 25, hw, (HMENU)20, nullptr, nullptr);
            HWND bn = CreateWindowW(L"BUTTON", L"Ни одного", WS_CHILD | WS_VISIBLE, 96, 366, 95, 25, hw, (HMENU)21, nullptr, nullptr);
            HWND bv = CreateWindowW(L"BUTTON", L"Видимые", WS_CHILD | WS_VISIBLE, 198, 366, 85, 25, hw, (HMENU)22, nullptr, nullptr);
            HWND r1 = CreateWindowW(L"BUTTON", L"Выгружать все компьютеры (" + to_wstring(db.size()) + L")",
                                    WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP, 14, 402, 360, 22, hw, (HMENU)30, nullptr, nullptr);
            HWND r2 = CreateWindowW(L"BUTTON", L"Только отфильтрованные (" + to_wstring(shown.size()) + L")",
                                    WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON, 14, 426, 360, 22, hw, (HMENU)31, nullptr, nullptr);
            SendMessageW(r1, BM_SETCHECK, BST_CHECKED, 0);
            HWND ok = CreateWindowW(L"BUTTON", L"Экспортировать", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 145, 462, 125, 28, hw, (HMENU)IDOK, nullptr, nullptr);
            HWND ca = CreateWindowW(L"BUTTON", L"Отмена", WS_CHILD | WS_VISIBLE, 278, 462, 96, 28, hw, (HMENU)IDCANCEL, nullptr, nullptr);
            for (HWND h : {cap, d->lv, ba, bn, bv, r1, r2, ok, ca}) SendMessageW(h, WM_SETFONT, (WPARAM)hFont, TRUE);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp) >= 20 && LOWORD(wp) <= 22) {
                int m = LOWORD(wp);
                for (int f = 0; f < NF; f++)
                    ListView_SetCheckState(d->lv, f, m == 20 ? TRUE : m == 21 ? FALSE : (fieldSub(f) >= 0 ? TRUE : FALSE));
            } else if (LOWORD(wp) == IDOK) {
                d->chosen.clear();
                for (int f = 0; f < NF; f++)
                    if (ListView_GetCheckState(d->lv, f)) d->chosen.push_back(f);
                if (d->chosen.empty()) {
                    MessageBoxW(hw, L"Отметьте хотя бы одну колонку.", L"pcbase", MB_ICONWARNING);
                    return 0;
                }
                d->allRows = SendMessageW(GetDlgItem(hw, 30), BM_GETCHECK, 0, 0) == BST_CHECKED;
                d->ok = true;
                DestroyWindow(hw);
            } else if (LOWORD(wp) == IDCANCEL) DestroyWindow(hw);
            return 0;
        case WM_CTLCOLORSTATIC:
            SetBkMode((HDC)wp, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        case WM_CLOSE: DestroyWindow(hw); return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

void exportDialog() {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{}; wc.lpfnWndProc = expProc; wc.hInstance = GetModuleHandleW(nullptr);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = L"PcbaseExp"; RegisterClassW(&wc); reg = true;
    }
    ExportDlg d;
    RECT r; GetWindowRect(hMain, &r);
    int w = 400, h = 535;
    HWND hw = CreateWindowExW(WS_EX_DLGMODALFRAME, L"PcbaseExp", L"Экспорт в Excel", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                              r.left + (r.right - r.left - w) / 2, r.top + (r.bottom - r.top - h) / 2, w, h, hMain, nullptr, GetModuleHandleW(nullptr), &d);
    EnableWindow(hMain, FALSE);
    MSG m;
    while (IsWindow(hw) && GetMessageW(&m, nullptr, 0, 0)) {
        if (!IsDialogMessageW(hw, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
    EnableWindow(hMain, TRUE);
    SetForegroundWindow(hMain);
    if (!d.ok) return;

    wchar_t fn[MAX_PATH] = L"pcbase.xlsx";
    OPENFILENAMEW of{sizeof of, hMain}; of.lpstrFile = fn; of.nMaxFile = MAX_PATH;
    of.lpstrFilter = L"Книга Excel (*.xlsx)\0*.xlsx\0Таблица Excel (*.xls)\0*.xls\0CSV для Excel (*.csv)\0*.csv\0";
    of.nFilterIndex = 1;
    of.lpstrDefExt = L"xlsx";
    of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&of)) return;

    vector<size_t> rows;
    if (d.allRows) { for (size_t i = 0; i < db.size(); i++) rows.push_back(i); }
    else rows = shown;

    fs::path outPath(fn);
    S ext = lower(outPath.extension().wstring());
    bool ok = false;
    if (ext == L".xls") ok = exportXls(outPath, d.chosen, rows);
    else if (ext == L".csv") ok = exportCsv(outPath, d.chosen, rows);
    else ok = exportXlsx(outPath, d.chosen, rows);

    if (ok)
        status(L"Выгружено строк: " + to_wstring(rows.size()) + L", колонок: " + to_wstring(d.chosen.size()) + L" -> " + fn);
    else
        MessageBoxW(hMain, L"Не удалось записать файл. Возможно, он открыт в Excel.", L"pcbase", MB_ICONERROR);
}

void importExcelDialog() {
    if (busy) return;
    wchar_t fn[MAX_PATH] = L"";
    OPENFILENAMEW of{sizeof of, hMain};
    of.lpstrFile = fn;
    of.nMaxFile = MAX_PATH;
    of.lpstrFilter = L"Файлы Excel и таблиц (*.xlsx;*.xls;*.csv;*.tsv;*.txt)\0*.xlsx;*.xls;*.csv;*.tsv;*.txt\0Все файлы (*.*)\0*.*\0";
    of.nFilterIndex = 1;
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&of)) return;

    status(L"Импорт данных из файла: " + fs::path(fn).filename().wstring() + L"...");
    UpdateWindow(hMain);

    ExcelImportStats st{};
    S err;
    if (!importFromExcelFile(fs::path(fn), st, err)) {
        MessageBoxW(hMain, (L"Не удалось импортировать файл:\n" + err).c_str(), L"Импорт из Excel", MB_ICONERROR);
        status(L"Ошибка импорта из файла.");
        return;
    }

    reloadAndRefresh(true);
    S msg = L"Импорт завершён: обновлено ПК — " + to_wstring(st.updated) +
            L", добавлено новых ПК — " + to_wstring(st.added) +
            L" (распознано колонок: " + to_wstring(st.mappedCols) + L").";
    if (st.skippedNoName > 0)
        msg += L"\nПропущено строк без имени ПК: " + to_wstring(st.skippedNoName) + L".";
    status(msg);
    MessageBoxW(hMain, msg.c_str(), L"Импорт из Excel", MB_ICONINFORMATION);
}

// ---------- ввод имени ПК для одиночного репорта ----------
struct HostDlg { HWND ed; S host; bool ok = false; };
LRESULT CALLBACK hostProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    HostDlg* d = (HostDlg*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            d = (HostDlg*)((CREATESTRUCTW*)lp)->lpCreateParams;
            SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)d);
            HWND l = CreateWindowW(L"STATIC", L"Имя ПК или IP-адрес:", WS_CHILD | WS_VISIBLE, 14, 15, 290, 20, hw, nullptr, nullptr, nullptr);
            d->ed = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, 14, 40, 290, 24, hw, nullptr, nullptr, nullptr);
            HWND ok = CreateWindowW(L"BUTTON", L"Запустить", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 100, 76, 100, 28, hw, (HMENU)IDOK, nullptr, nullptr);
            HWND ca = CreateWindowW(L"BUTTON", L"Отмена", WS_CHILD | WS_VISIBLE, 206, 76, 98, 28, hw, (HMENU)IDCANCEL, nullptr, nullptr);
            for (HWND h : {l, d->ed, ok, ca}) SendMessageW(h, WM_SETFONT, (WPARAM)hFont, TRUE);
            SetFocus(d->ed);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK) {
                wchar_t b[128]; GetWindowTextW(d->ed, b, 128);
                d->host = trim(b);
                if (!validHost(d->host)) { MessageBoxW(hw, L"Введите корректное имя ПК или IP.", L"pcbase", MB_ICONWARNING); return 0; }
                d->ok = true; DestroyWindow(hw);
            } else if (LOWORD(wp) == IDCANCEL) DestroyWindow(hw);
            return 0;
        case WM_CTLCOLORSTATIC:
            SetBkMode((HDC)wp, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        case WM_CLOSE: DestroyWindow(hw); return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

S askHost() {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{}; wc.lpfnWndProc = hostProc; wc.hInstance = GetModuleHandleW(nullptr);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = L"PcbaseHost"; RegisterClassW(&wc); reg = true;
    }
    HostDlg d;
    RECT r; GetWindowRect(hMain, &r);
    int w = 328, h = 152;
    HWND hw = CreateWindowExW(WS_EX_DLGMODALFRAME, L"PcbaseHost", L"Снять репорт с ПК", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                              r.left + (r.right - r.left - w) / 2, r.top + (r.bottom - r.top - h) / 2, w, h, hMain, nullptr, GetModuleHandleW(nullptr), &d);
    EnableWindow(hMain, FALSE);
    MSG m;
    while (IsWindow(hw) && GetMessageW(&m, nullptr, 0, 0)) {
        if (!IsDialogMessageW(hw, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
    EnableWindow(hMain, TRUE);
    SetForegroundWindow(hMain);
    return d.ok ? d.host : L"";
}

// ---------- фоновые задачи ----------
void startScanReports() {
    if (busy) return;
    setBusy(true);
    gCancelRequested = false;
    status(L"Сканирование папки репортов...");
    thread([] {
        error_code ec;
        vector<fs::path> files;
        for (auto& e : fs::directory_iterator(cfg.reports, ec)) {
            if (!e.is_regular_file()) continue;
            S ext = lower(e.path().extension().wstring());
            if (ext == L".txt" || ext == L".rep") files.push_back(e.path());
        }
        PostMessageW(hMain, WM_REPORT_PROGRESS, 0, (LPARAM)files.size());
        auto* list = new vector<Pc>();
        list->reserve(files.size());
        bool cancelled = false;
        for (size_t i = 0; i < files.size(); i++) {
            if (gCancelRequested.load()) {
                cancelled = true;
                break;
            }
            list->push_back(parseReport(files[i]));
            PostMessageW(hMain, WM_REPORT_PROGRESS, (WPARAM)(i + 1), (LPARAM)files.size());
        }
        if (cancelled) {
            delete list;
            PostMessageW(hMain, WM_REPORT_DONE, (WPARAM)-1, 0);
        } else {
            PostMessageW(hMain, WM_REPORT_DONE, 0, (LPARAM)list);
        }
    }).detach();
}

void startPing(vector<size_t> targets, bool silentMode = false) {
    if (busy || targets.empty()) return;
    setBusy(true);
    gCancelRequested = false;
    if (!silentMode) status(L"Пинг ПК...");
    auto* jobs = new vector<tuple<size_t, S, S>>();
    for (size_t i : targets) jobs->emplace_back(i, db[i][F_NAME], db[i][F_IP]);
    thread([jobs, silentMode] {
        auto* out = new vector<pair<size_t, S>>(jobs->size());
        atomic<size_t> next(0), done(0);
        size_t total = jobs->size();
        PostMessageW(hMain, WM_PING_PROGRESS, 0, (LPARAM)total);
        int workers = (int)min<size_t>(24, total);
        vector<thread> pool;
        for (int w = 0; w < workers; w++) pool.emplace_back([&] {
            for (;;) {
                if (gCancelRequested.load()) break;
                size_t k = next.fetch_add(1);
                if (k >= total) break;
                if (gCancelRequested.load()) break;
                (*out)[k] = {get<0>((*jobs)[k]), pingOne(get<1>((*jobs)[k]), get<2>((*jobs)[k]))};
                size_t d = done.fetch_add(1) + 1;
                PostMessageW(hMain, WM_PING_PROGRESS, (WPARAM)d, (LPARAM)total);
            }
        });
        for (auto& t : pool) t.join();
        bool cancelled = gCancelRequested.load();
        delete jobs;
        if (cancelled) {
            delete out;
            PostMessageW(hMain, WM_PING_DONE, (WPARAM)(silentMode ? 3 : 1), 0);
        } else {
            PostMessageW(hMain, WM_PING_DONE, (WPARAM)(silentMode ? 2 : 0), (LPARAM)out);
        }
    }).detach();
}

void startUptimeQuery(vector<size_t> targets) {
    if (busy || targets.empty()) return;
    setBusy(true);
    gCancelRequested = false;
    status(L"Опрос времени работы онлайн-ПК...");
    auto* jobs = new vector<tuple<size_t, S, S>>();
    for (size_t i : targets) jobs->emplace_back(i, db[i][F_NAME], db[i][F_IP]);
    thread([jobs] {
        auto* out = new vector<pair<size_t, S>>(jobs->size());
        atomic<size_t> next(0), done(0);
        size_t total = jobs->size();
        PostMessageW(hMain, WM_UPTIME_PROGRESS, 0, (LPARAM)total);
        int workers = (int)min<size_t>(12, total);
        vector<thread> pool;
        for (int w = 0; w < workers; w++) pool.emplace_back([&] {
            for (;;) {
                if (gCancelRequested.load()) break;
                size_t k = next.fetch_add(1);
                if (k >= total) break;
                if (gCancelRequested.load()) break;
                (*out)[k] = {get<0>((*jobs)[k]), queryRemoteUptime(get<1>((*jobs)[k]), get<2>((*jobs)[k]))};
                size_t d = done.fetch_add(1) + 1;
                PostMessageW(hMain, WM_UPTIME_PROGRESS, (WPARAM)d, (LPARAM)total);
            }
        });
        for (auto& t : pool) t.join();
        bool cancelled = gCancelRequested.load();
        delete jobs;
        if (cancelled) {
            delete out;
            PostMessageW(hMain, WM_UPTIME_DONE, (WPARAM)1, 0);
        } else {
            PostMessageW(hMain, WM_UPTIME_DONE, 0, (LPARAM)out);
        }
    }).detach();
}

void startUpdateSocketsWeb() {
    if (busy) return;
    setBusy(true);
    status(L"Обновление базы сокетов sockets.sqlite3 из интернета...");
    thread([] {
        SocketWebUpdateResult res = updateSocketsFromWeb(hMain);
        auto* msg = new S(res.summary);
        PostMessageW(hMain, WM_SOCKETS_DONE, (WPARAM)res.upserted, (LPARAM)msg);
    }).detach();
}

void startUpdateHddSsdWeb() {
    if (busy) return;
    setBusy(true);
    status(L"Обновление базы моделей HDD/SSD (hddssd.sqlite3) из интернета...");
    thread([] {
        sqlite3* db = nullptr;
        string err, rep;
        bool ok = false;
        if (drvOpenDb(&db, err)) {
            ok = drvUpdateFromWeb(db, hMain, rep);
            sqlite3_close(db);
        } else {
            rep = "Не удалось открыть hddssd.sqlite3: " + err;
        }
        auto* msg = new S(decode(rep));
        PostMessageW(hMain, WM_DRVDB_DONE, (WPARAM)(ok ? 1 : 0), (LPARAM)msg);
    }).detach();
}

void startAdLookup(vector<size_t> targets) {
    if (busy || targets.empty()) return;
    setBusy(true);
    gCancelRequested = false;
    status(L"Поиск Ф.И.О., подразделения и должности в Active Directory (" + to_wstring(targets.size()) + L" ПК)...");
    auto* jobs = new vector<tuple<size_t, S, S>>();
    jobs->reserve(targets.size());
    for (size_t i : targets) jobs->emplace_back(i, db[i][F_NAME], db[i][F_FIO]);

    thread([jobs] {
        AdLookupResult res = lookupActiveDirectoryViaScript(*jobs);
        delete jobs;
        if (gCancelRequested.load()) {
            PostMessageW(hMain, WM_AD_DONE, (WPARAM)1, 0);
            return;
        }
        auto* payload = new AdLookupResult(std::move(res));
        PostMessageW(hMain, WM_AD_DONE, 0, (LPARAM)payload);
    }).detach();
}

S findReportFile(const S& host, time_t since) {
    error_code ec;
    S lh = lower(host);
    fs::path best; time_t bestT = 0;
    for (auto& e : fs::directory_iterator(cfg.reports, ec)) {
        if (!e.is_regular_file()) continue;
        S stem = lower(e.path().stem().wstring());
        if (stem != lh && stem.rfind(lh + L"_", 0) != 0 && stem.rfind(lh + L"-", 0) != 0) continue;
        struct _stat64 st;
        if (_wstat64(e.path().c_str(), &st) == 0 && st.st_mtime >= since - 5 && st.st_mtime >= bestT) {
            bestT = st.st_mtime; best = e.path();
        }
    }
    return best.wstring();
}

void startRunReport(const S& host) {
    if (busy) return;
    setBusy(true);
    status(host.empty() ? L"Снятие репортов со всех ПК (открыто окно скрипта)..." : L"Снятие репорта с " + host + L"...");
    thread([host] {
        error_code ec;
        fs::path sp = fs::absolute(cfg.script, ec);
        if (!fs::exists(sp, ec)) {
            PostMessageW(hMain, WM_STATUS, 0, (LPARAM)new S(L"Не найден скрипт: " + sp.wstring()));
            PostMessageW(hMain, WM_REPORT_DONE, 1, 0);
            return;
        }
        fs::path dir = sp.parent_path();
        fs::path repDir = fs::path(cfg.reports).is_absolute() ? fs::path(cfg.reports) : dir / cfg.reports;
        fs::create_directories(repDir, ec);
        S cmd = L"cmd.exe /c \"\"" + sp.wstring() + L"\"";
        if (!host.empty()) cmd += L" " + host;
        cmd += L"\"";
        time_t t0 = time(0);
        if (host.empty()) {
            RunRes rr = runScript(cmd, dir.wstring(), 3600000, true, nullptr);
            if (!rr.started) {
                PostMessageW(hMain, WM_STATUS, 0, (LPARAM)new S(L"Не удалось запустить скрипт: " + sp.wstring()));
                PostMessageW(hMain, WM_REPORT_DONE, 1, 0);
                return;
            }
            PostMessageW(hMain, WM_REPORT_DONE, 2, 0);
            return;
        }
        string tail;
        auto onOut = [&](const string& chunk) {
            for (char ch : chunk) {
                if (ch == '\r' || ch == '\n') {
                    S line = trim(decode(tail));
                    tail.clear();
                    if (!line.empty()) PostMessageW(hMain, WM_STATUS, 0, (LPARAM)new S(host + L": " + line));
                } else if (tail.size() < 300) tail += ch;
            }
        };
        RunRes rr = runScript(cmd, dir.wstring(), 180000, false, onOut);
        if (!rr.started) {
            PostMessageW(hMain, WM_STATUS, 0, (LPARAM)new S(L"Не удалось запустить скрипт: " + sp.wstring()));
            PostMessageW(hMain, WM_REPORT_DONE, 1, 0);
            return;
        }
        if (rr.timeout) {
            PostMessageW(hMain, WM_STATUS, 0, (LPARAM)new S(L"Таймаут (3 мин) при снятии репорта с " + host + L" — процесс остановлен"));
            PostMessageW(hMain, WM_REPORT_DONE, 1, 0);
            return;
        }
        S rf = findReportFile(host, t0);
        if (rf.empty()) {
            PostMessageW(hMain, WM_STATUS, 0, (LPARAM)new S(L"Репорт для " + host + L" не появился (код завершения " + to_wstring(rr.code) + L")"));
            PostMessageW(hMain, WM_REPORT_DONE, 1, 0);
            return;
        }
        auto* list = new vector<Pc>{parseReport(rf)};
        PostMessageW(hMain, WM_REPORT_DONE, 0, (LPARAM)list);
    }).detach();
}

// ---------- редактор ячейки по двойному клику ----------
LRESULT CALLBACK cellEditProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN) {
        if (wp == VK_RETURN) { SendMessageW(GetParent(hw), WM_COMMAND, MAKEWPARAM(999, EN_KILLFOCUS), (LPARAM)hw); return 0; }
        if (wp == VK_ESCAPE) { SetWindowLongPtrW(hw, GWLP_USERDATA, 1); DestroyWindow(hw); return 0; }
    }
    return DefSubclassProc(hw, msg, wp, lp);
}

void editCell(int item, int sub) {
    int f = colField(sub);
    if (item < 0 || (size_t)item >= shown.size() || f < 0) return;
    RECT rc; ListView_GetSubItemRect(hList, item, sub, LVIR_BOUNDS, &rc);
    if (sub == 0) {
        RECT r1;
        if (ListView_GetSubItemRect(hList, item, 1, LVIR_BOUNDS, &r1)) rc.right = r1.left;
    }
    size_t idx = shown[item];
    HWND ed = CreateWindowW(L"EDIT", db[idx][f].c_str(), WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                            rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, hList, (HMENU)999, nullptr, nullptr);
    SetPropW(ed, L"idx", (HANDLE)(INT_PTR)idx);
    SetPropW(ed, L"col", (HANDLE)(INT_PTR)f);
    SendMessageW(ed, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(ed, EM_SETSEL, 0, -1);
    SetWindowSubclass(ed, cellEditProc, 0, 0);
    SetFocus(ed);
}

// ---------- цвета и стили интерфейса ----------
COLORREF C_BG = RGB(243, 245, 248);
COLORREF C_BAR = RGB(255, 255, 255);
COLORREF C_BORDER = RGB(214, 219, 226);
COLORREF C_TEXT = RGB(30, 35, 42);
COLORREF C_MUTED = RGB(105, 115, 128);
COLORREF C_PRIM = RGB(37, 99, 235);
COLORREF C_PRIM_H = RGB(29, 78, 216);
COLORREF C_PRIM_P = RGB(30, 64, 175);
COLORREF C_BTN = RGB(248, 250, 252);
COLORREF C_BTN_H = RGB(238, 242, 247);
COLORREF C_BTN_P = RGB(226, 232, 240);
COLORREF C_DANG = RGB(220, 38, 38);
COLORREF C_DANG_H = RGB(185, 28, 28);
HBRUSH brBg, brBar, brBorder;
int gHotBtn = 0;

void updateTooltip(int row, int col) {
    if (!hTip) return;
    if (row == gTipRow && col == gTipCol) return;
    gTipRow = row; gTipCol = col;
    int f = colField(col);
    S want;
    if (row >= 0 && (size_t)row < shown.size() && f >= 0) {
        const S& txt = db[shown[row]][f];
        if (!txt.empty()) {
            HDC dc = GetDC(hList);
            HGDIOBJ old = SelectObject(dc, hFont);
            SIZE sz{}; GetTextExtentPoint32W(dc, txt.c_str(), (int)txt.size(), &sz);
            SelectObject(dc, old); ReleaseDC(hList, dc);
            int cw = ListView_GetColumnWidth(hList, col);
            if (sz.cx + 14 > cw || txt.find(L'\n') != S::npos) want = txt;
        }
    }
    if (want == gTipText) return;
    gTipText = want;
    TTTOOLINFOW ti{sizeof ti, TTF_SUBCLASS | TTF_TRANSPARENT, hList, 1};
    SendMessageW(hTip, TTM_DELTOOLW, 0, (LPARAM)&ti);
    if (!gTipText.empty()) {
        GetClientRect(hList, &ti.rect);
        ti.lpszText = (LPWSTR)gTipText.c_str();
        SendMessageW(hTip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
        SendMessageW(hTip, TTM_POPUP, 0, 0);
    }
}

LRESULT CALLBACK listSubProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEMOVE) {
        if (!gTipTracking) {
            TRACKMOUSEEVENT tme{sizeof tme, TME_LEAVE, hw, 0};
            TrackMouseEvent(&tme); gTipTracking = true;
        }
        LVHITTESTINFO ht{{(short)LOWORD(lp), (short)HIWORD(lp)}};
        ListView_SubItemHitTest(hw, &ht);
        updateTooltip(ht.iItem, ht.iSubItem);
    } else if (msg == WM_MOUSELEAVE) {
        gTipTracking = false; updateTooltip(-1, -1);
    }
    return CallWindowProcW(origListProc, hw, msg, wp, lp);
}

void roundRect(HDC dc, RECT r, int rad, COLORREF fill, COLORREF pen) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, pen);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(b); DeleteObject(p);
}

void drawButton(DRAWITEMSTRUCT* ds) {
    int id = (int)ds->CtlID;
    bool dis = (ds->itemState & ODS_DISABLED) != 0;
    bool prs = (ds->itemState & ODS_SELECTED) != 0;
    bool hot = (gHotBtn == id) && !dis;
    bool prim = (id == ID_ALL || id == ID_PING || id == ID_SCAN);
    bool dang = (id == ID_DEL || id == ID_CANCEL_OP);
    COLORREF fill, border, text;
    if (dis) { fill = RGB(241, 245, 249); border = RGB(226, 232, 240); text = RGB(160, 170, 182); }
    else if (prim) { fill = prs ? C_PRIM_P : hot ? C_PRIM_H : C_PRIM; border = fill; text = RGB(255, 255, 255); }
    else if (dang) { fill = prs ? C_DANG_H : hot ? RGB(254, 226, 226) : RGB(255, 245, 245); border = RGB(252, 165, 165); text = prs ? RGB(255, 255, 255) : C_DANG; }
    else { fill = prs ? C_BTN_P : hot ? C_BTN_H : C_BTN; border = hot ? RGB(148, 163, 184) : C_BORDER; text = C_TEXT; }

    HDC dc = ds->hDC; RECT r = ds->rcItem;
    FillRect(dc, &r, brBar);
    roundRect(dc, r, 6, fill, border);
    wchar_t buf[64]; GetWindowTextW(ds->hwndItem, buf, 64);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, text);
    HGDIOBJ of = SelectObject(dc, prim ? hFontBold : hFont);
    DrawTextW(dc, buf, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, of);
}

LRESULT CALLBACK btnSubProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    int id = GetDlgCtrlID(hw);
    if (msg == WM_MOUSEMOVE && gHotBtn != id) {
        gHotBtn = id; InvalidateRect(hw, nullptr, FALSE);
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, hw, 0}; TrackMouseEvent(&t);
    } else if (msg == WM_MOUSELEAVE && gHotBtn == id) {
        gHotBtn = 0; InvalidateRect(hw, nullptr, FALSE);
    }
    return DefSubclassProc(hw, msg, wp, lp);
}

LRESULT CALLBACK barHostProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) {
        RECT r; GetClientRect(hw, &r);
        FillRect((HDC)wp, &r, brBar);
        RECT ln{0, r.bottom - 1, r.right, r.bottom};
        FillRect((HDC)wp, &ln, brBorder);
        return 1;
    }
    if (msg == WM_DRAWITEM) { drawButton((DRAWITEMSTRUCT*)lp); return TRUE; }
    if (msg == WM_CTLCOLORSTATIC) {
        SetBkMode((HDC)wp, TRANSPARENT);
        SetTextColor((HDC)wp, C_MUTED);
        return (LRESULT)brBar;
    }
    if (msg == WM_COMMAND) return SendMessageW(hMain, msg, wp, lp);
    return DefWindowProcW(hw, msg, wp, lp);
}

// ---------- главное окно ----------
void layout(int w, int h) {
    int barH = 74, statH = 26, pad = 10;
    MoveWindow(hBarHost, 0, 0, w, barH, TRUE);
    MoveWindow(hList, pad, barH + 8, max(100, w - pad * 2), max(80, h - barH - statH - 16), TRUE);
    int y = h - statH + 4;
    int pw = busy ? 180 : 0;
    int cancelW = busy ? 92 : 0;
    int rightUsed = (pw ? pw + 8 : 0) + (cancelW ? cancelW + 8 : 0);
    MoveWindow(hStat, pad, y, max(100, w - pad * 2 - rightUsed), 20, TRUE);
    int rx = w - pad;
    if (busy) {
        rx -= cancelW;
        MoveWindow(GetDlgItem(hMain, ID_CANCEL_OP), rx, y - 2, cancelW, 22, TRUE);
        rx -= (pw + 8);
        MoveWindow(hProg, rx, y, pw, 18, TRUE);
    }
}

void saveWinPlacement(HWND hw) {
    WINDOWPLACEMENT wp{sizeof wp};
    if (!GetWindowPlacement(hw, &wp)) return;
    cfg.winMax = (wp.showCmd == SW_SHOWMAXIMIZED);
    RECT r = wp.rcNormalPosition;
    cfg.winX = r.left; cfg.winY = r.top;
    cfg.winW = r.right - r.left; cfg.winH = r.bottom - r.top;
    saveCfg();
}

LRESULT CALLBACK mainProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            hMain = hw;
            brBg = CreateSolidBrush(C_BG);
            brBar = CreateSolidBrush(C_BAR);
            brBorder = CreateSolidBrush(C_BORDER);

            hBarHost = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 100, 74, hw, nullptr, nullptr, nullptr);
            SetWindowLongPtrW(hBarHost, GWLP_WNDPROC, (LONG_PTR)barHostProc);

            struct Btn { int id; const wchar_t* t; int w; };
            Btn row1[] = {
                {ID_SCAN, L"Обновить из репортов", 155},
                {ID_PING, L"Пинг всех", 92},
                {ID_UPTIME, L"Время работы ПК", 132},
                {ID_AD_LOOKUP, L"Найти в AD", 98},
                {ID_ONE, L"Репорт ПК...", 105},
                {ID_ALL, L"Репорт всех ПК", 122},
                {ID_SOCKETS_WEB, L"Сокеты (веб)", 106},
                {ID_HDDSSD_WEB, L"HDD/SSD (веб)", 114},
                {ID_IMPORT_XLS, L"Импорт Excel...", 116},
                {ID_EXPORT, L"Экспорт в Excel...", 130},
                {ID_CFG, L"Настройки", 90}
            };
            int x = 10;
            for (auto& b : row1) {
                HWND hb = CreateWindowW(L"BUTTON", b.t, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, x, 8, b.w, 27, hBarHost, (HMENU)(INT_PTR)b.id, nullptr, nullptr);
                SendMessageW(hb, WM_SETFONT, (WPARAM)hFont, TRUE);
                SetWindowSubclass(hb, btnSubProc, 0, 0);
                x += b.w + 6;
            }

            Btn row2[] = {
                {ID_ADD, L"+ Добавить ПК", 112},
                {ID_EDIT, L"Изменить", 84},
                {ID_DEL, L"Удалить", 78}
            };
            x = 10;
            for (auto& b : row2) {
                HWND hb = CreateWindowW(L"BUTTON", b.t, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, x, 41, b.w, 26, hBarHost, (HMENU)(INT_PTR)b.id, nullptr, nullptr);
                SendMessageW(hb, WM_SETFONT, (WPARAM)hFont, TRUE);
                SetWindowSubclass(hb, btnSubProc, 0, 0);
                x += b.w + 6;
            }
            HWND lbl = CreateWindowW(L"STATIC", L"Поиск:", WS_CHILD | WS_VISIBLE, x + 12, 46, 46, 20, hBarHost, nullptr, nullptr, nullptr);
            SendMessageW(lbl, WM_SETFONT, (WPARAM)hFont, TRUE);
            hSearch = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, x + 60, 42, 240, 24, hBarHost, (HMENU)900, nullptr, nullptr);
            SendMessageW(hSearch, WM_SETFONT, (WPARAM)hFont, TRUE);

            HWND hbFindNext = CreateWindowW(L"BUTTON", L"Далее (F3)", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, x + 306, 41, 86, 26, hBarHost, (HMENU)ID_FIND_NEXT, nullptr, nullptr);
            HWND hbFindPrev = CreateWindowW(L"BUTTON", L"Назад", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, x + 398, 41, 66, 26, hBarHost, (HMENU)ID_FIND_PREV, nullptr, nullptr);
            hBtnClear = CreateWindowW(L"BUTTON", L"Сбросить фильтры", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, x + 470, 41, 134, 26, hBarHost, (HMENU)ID_CLEAR, nullptr, nullptr);
            HWND hbOpenTc = CreateWindowW(L"BUTTON", L"Репорт в TC", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, x + 610, 41, 102, 26, hBarHost, (HMENU)ID_OPEN_TC, nullptr, nullptr);

            for (HWND hb : {hbFindNext, hbFindPrev, hBtnClear, hbOpenTc}) {
                SendMessageW(hb, WM_SETFONT, (WPARAM)hFont, TRUE);
                SetWindowSubclass(hb, btnSubProc, 0, 0);
            }
            EnableWindow(hBtnClear, FALSE);

            hList = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_SHOWSELALWAYS,
                                    0, 0, 100, 100, hw, (HMENU)901, nullptr, nullptr);
            ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);
            SendMessageW(hList, WM_SETFONT, (WPARAM)hFont, TRUE);
            ListView_SetBkColor(hList, RGB(255, 255, 255));
            ListView_SetTextBkColor(hList, RGB(255, 255, 255));
            ListView_SetTextColor(hList, C_TEXT);
            HWND hHdr = ListView_GetHeader(hList);
            if (hHdr) SendMessageW(hHdr, WM_SETFONT, (WPARAM)hFontBold, TRUE);
            origListProc = (WNDPROC)SetWindowLongPtrW(hList, GWLP_WNDPROC, (LONG_PTR)listSubProc);

            hTip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                   0, 0, 0, 0, hw, nullptr, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(hTip, WM_SETFONT, (WPARAM)hFont, TRUE);
            SendMessageW(hTip, TTM_SETMAXTIPWIDTH, 0, 520);
            SendMessageW(hTip, TTM_SETDELAYTIME, TTDT_INITIAL, 300);

            hStat = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 100, 20, hw, nullptr, nullptr, nullptr);
            SendMessageW(hStat, WM_SETFONT, (WPARAM)hFont, TRUE);
            hProg = CreateWindowW(PROGRESS_CLASSW, nullptr, WS_CHILD | PBS_SMOOTH, 0, 0, 180, 18, hw, nullptr, nullptr, nullptr);
            HWND hbCancel = CreateWindowW(L"BUTTON", L"Отмена", WS_CHILD | BS_PUSHBUTTON, 0, 0, 92, 22, hw, (HMENU)ID_CANCEL_OP, nullptr, nullptr);
            SendMessageW(hbCancel, WM_SETFONT, (WPARAM)hFont, TRUE);

            reloadAndRefresh(false);
            SetTimer(hw, ID_TIMER_PERIODIC_PING, 600000, nullptr); // каждые 10 минут (600 000 мс)
            return 0;
        }
        case WM_TIMER:
            if (wp == ID_TIMER_PERIODIC_PING) {
                if (!busy && !db.empty()) {
                    vector<size_t> t;
                    t.reserve(db.size());
                    for (size_t i = 0; i < db.size(); i++) t.push_back(i);
                    startPing(std::move(t), true);
                }
                return 0;
            }
            break;
        case WM_SIZE: layout(LOWORD(lp), HIWORD(lp)); return 0;
        case WM_CTLCOLORSTATIC:
            SetBkMode((HDC)wp, TRANSPARENT);
            SetTextColor((HDC)wp, C_MUTED);
            return (LRESULT)brBg;
        case WM_COMMAND: {
            int id = LOWORD(wp), code = HIWORD(wp);
            if (id == 900 && code == EN_CHANGE) {
                gLastFindRow = -1;
                gLastFindCol = -1;
                refresh();
                return 0;
            }
            if (id == 999 && code == EN_KILLFOCUS) {
                HWND ed = (HWND)lp;
                if (!GetWindowLongPtrW(ed, GWLP_USERDATA)) {
                    size_t idx = (size_t)(INT_PTR)GetPropW(ed, L"idx");
                    int col = (int)(INT_PTR)GetPropW(ed, L"col");
                    wchar_t b[1024]; GetWindowTextW(ed, b, 1024);
                    if (idx < db.size() && col >= 0 && col < NF) {
                        db[idx][col] = clean(b);
                        if (col == F_DISKMODEL && db[idx][F_DISKTYPE].empty() && !db[idx][F_DISKMODEL].empty()) {
                            vector<S> dtypes;
                            for (auto& m : splitBy(db[idx][F_DISKMODEL], L';'))
                                dtypes.push_back(detectDriveTypeFromModelAndInfo(m, db[idx][F_DISKIF]));
                            db[idx][F_DISKTYPE] = joinDriveTypesSummary(dtypes);
                        }
                        saveDb(); refresh();
                    }
                }
                DestroyWindow(ed);
                return 0;
            }
            if (id == ID_FIND_NEXT) { findInTable(true); return 0; }
            if (id == ID_FIND_PREV) { findInTable(false); return 0; }
            if (id == ID_OPEN_TC) { showSelectedReportInTotalCommander(); return 0; }
            if (id == ID_CANCEL_OP) {
                if (busy && !gCancelRequested.load()) {
                    gCancelRequested = true;
                    EnableWindow(GetDlgItem(hMain, ID_CANCEL_OP), FALSE);
                    status(L"Отмена операции...");
                }
                return 0;
            }
            if (id == ID_CLEAR) {
                SetWindowTextW(hSearch, L"");
                for (int f = 0; f < NF; f++) colFilters[f].clear();
                gLastFindRow = -1;
                gLastFindCol = -1;
                refresh();
                return 0;
            }
            if (id == ID_SCAN) startScanReports();
            else if (id == ID_SOCKETS_WEB) startUpdateSocketsWeb();
            else if (id == ID_HDDSSD_WEB) startUpdateHddSsdWeb();
            else if (id == ID_IMPORT_XLS) importExcelDialog();
            else if (id == ID_PING) {
                vector<size_t> t;
                int sel = -1;
                while ((sel = ListView_GetNextItem(hList, sel, LVNI_SELECTED)) >= 0) t.push_back(shown[sel]);
                if (t.size() <= 1) { t.clear(); for (size_t i = 0; i < db.size(); i++) t.push_back(i); }
                startPing(t, false);
            } else if (id == ID_UPTIME) {
                vector<size_t> selected;
                int sel = -1;
                while ((sel = ListView_GetNextItem(hList, sel, LVNI_SELECTED)) >= 0)
                    selected.push_back(shown[sel]);

                vector<size_t> t;
                if (selected.size() > 1) {
                    for (size_t idx : selected)
                        if (isOnlinePingValue(db[idx][F_PING])) t.push_back(idx);
                } else {
                    for (size_t i = 0; i < db.size(); i++)
                        if (isOnlinePingValue(db[i][F_PING])) t.push_back(i);
                }

                if (t.empty()) {
                    MessageBoxW(hw,
                        L"Нет онлайн-компьютеров для опроса времени работы.\n"
                        L"Сначала выполните «Пинг всех», чтобы определить включённые ПК.",
                        L"pcbase", MB_ICONINFORMATION);
                } else {
                    startUptimeQuery(t);
                }
            } else if (id == ID_AD_LOOKUP) {
                vector<size_t> t;
                int sel = -1;
                while ((sel = ListView_GetNextItem(hList, sel, LVNI_SELECTED)) >= 0)
                    t.push_back(shown[sel]);
                if (t.empty()) {
                    for (size_t i = 0; i < db.size(); i++) t.push_back(i);
                }
                if (t.empty()) {
                    MessageBoxW(hw, L"База компьютеров пуста.", L"pcbase", MB_ICONINFORMATION);
                } else {
                    startAdLookup(std::move(t));
                }
            } else if (id == ID_ONE) {
                int sel = ListView_GetNextItem(hList, -1, LVNI_SELECTED);
                S h = sel >= 0 ? db[shown[sel]][F_NAME] : askHost();
                if (!h.empty()) startRunReport(h);
            } else if (id == ID_ALL) {
                if (MessageBoxW(hw, L"Запустить снятие репортов со всех ПК? Это может занять несколько минут.", L"pcbase", MB_YESNO | MB_ICONQUESTION) == IDYES)
                    startRunReport(L"");
            } else if (id == ID_ADD) {
                Pc p(NF);
                if (editDialog(p, L"Добавить компьютер")) {
                    if (p[F_DISKTYPE].empty() && !p[F_DISKMODEL].empty()) {
                        vector<S> dtypes;
                        for (auto& m : splitBy(p[F_DISKMODEL], L';'))
                            dtypes.push_back(detectDriveTypeFromModelAndInfo(m, p[F_DISKIF]));
                        p[F_DISKTYPE] = joinDriveTypesSummary(dtypes);
                    }
                    int idx = findByName(p[F_NAME]);
                    if (idx >= 0) db[idx] = p; else db.push_back(p);
                    sortDbByName(); saveDb(); reloadAndRefresh();
                }
            } else if (id == ID_EDIT) {
                int sel = ListView_GetNextItem(hList, -1, LVNI_SELECTED);
                if (sel < 0) return 0;
                size_t idx = shown[sel];
                Pc copy = db[idx];
                if (editDialog(copy, (L"Редактировать: " + copy[F_NAME]).c_str())) {
                    if (copy[F_DISKTYPE].empty() && !copy[F_DISKMODEL].empty()) {
                        vector<S> dtypes;
                        for (auto& m : splitBy(copy[F_DISKMODEL], L';'))
                            dtypes.push_back(detectDriveTypeFromModelAndInfo(m, copy[F_DISKIF]));
                        copy[F_DISKTYPE] = joinDriveTypesSummary(dtypes);
                    }
                    db[idx] = copy; sortDbByName(); saveDb(); reloadAndRefresh();
                }
            } else if (id == ID_DEL) {
                vector<size_t> del; int sel = -1;
                while ((sel = ListView_GetNextItem(hList, sel, LVNI_SELECTED)) >= 0) del.push_back(shown[sel]);
                if (del.empty()) return 0;
                if (MessageBoxW(hw, (L"Удалить выбранные записи (" + to_wstring(del.size()) + L" шт.)?").c_str(), L"pcbase", MB_YESNO | MB_ICONWARNING) == IDYES) {
                    sort(del.rbegin(), del.rend());
                    for (size_t i : del) db.erase(db.begin() + i);
                    saveDb(); reloadAndRefresh();
                }
            } else if (id == ID_EXPORT) exportDialog();
            else if (id == ID_CFG) configDialog();
            else if (id >= ID_COPY_CELL && id < ID_COPY_CELL + NF) {
                int sel = ListView_GetNextItem(hList, -1, LVNI_SELECTED);
                if (sel >= 0 && OpenClipboard(hw)) {
                    EmptyClipboard();
                    S s = db[shown[sel]][id - ID_COPY_CELL];
                    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t));
                    memcpy(GlobalLock(g), s.c_str(), (s.size() + 1) * sizeof(wchar_t));
                    GlobalUnlock(g);
                    SetClipboardData(CF_UNICODETEXT, g);
                    CloseClipboard();
                }
            }
            return 0;
        }
        case WM_NOTIFY: {
            NMHDR* nm = (NMHDR*)lp;
            if (nm->hwndFrom == hList) {
                if (nm->code == NM_CUSTOMDRAW) {
                    auto* cd = (NMLVCUSTOMDRAW*)lp;
                    if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                    if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
                    if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                        size_t row = cd->nmcd.dwItemSpec;
                        int f = colField(cd->iSubItem);
                        if (row < shown.size() && f == F_PING) {
                            const S& v = db[shown[row]][F_PING];
                            if (!v.empty()) {
                                bool online = (v[0] == L'о' || v[0] == L'О') && v.size() > 1 && v[1] == L'н';
                                cd->clrTextBk = online ? gColOnlineBg : gColOfflineBg;
                                cd->clrText = online ? gColOnlineFg : gColOfflineFg;
                                return CDRF_NEWFONT;
                            }
                        } else if (row < shown.size() && f == F_UPTIME) {
                            const S& v = db[shown[row]][F_UPTIME];
                            if (!v.empty()) {
                                size_t dp = v.find(L" д");
                                if (dp != S::npos) {
                                    int days = _wtoi(v.substr(0, dp).c_str());
                                    if (days >= 14) {
                                        cd->clrTextBk = gColWarnBg;
                                        cd->clrText = gColWarnFg;
                                        return CDRF_NEWFONT;
                                    }
                                }
                            }
                        } else if (row < shown.size() && f == F_DISKTYPE) {
                            const S& v = db[shown[row]][F_DISKTYPE];
                            if (!v.empty()) {
                                S lo = lower(v);
                                if (lo.find(L"ssd") != S::npos && lo.find(L"hdd") == S::npos) {
                                    cd->clrTextBk = gColSsdBg;
                                    cd->clrText = gColSsdFg;
                                    return CDRF_NEWFONT;
                                }
                                if (lo.find(L"hdd") != S::npos && lo.find(L"ssd") == S::npos) {
                                    cd->clrTextBk = gColHddBg;
                                    cd->clrText = gColHddFg;
                                    return CDRF_NEWFONT;
                                }
                            }
                        }
                        if (row % 2 == 1) { cd->clrTextBk = gColAltRowBg; return CDRF_NEWFONT; }
                    }
                } else if (nm->code == NM_DBLCLK) {
                    auto* ia = (NMITEMACTIVATE*)lp;
                    if (ia->iItem >= 0) editCell(ia->iItem, ia->iSubItem);
                } else if (nm->code == LVN_COLUMNCLICK) {
                    int f = colField(((NMLISTVIEW*)lp)->iSubItem);
                    if (f < 0) return 0;
                    if (sortCol == f) sortAsc = !sortAsc; else { sortCol = f; sortAsc = true; }
                    refresh();
                } else if (nm->code == NM_RCLICK) {
                    auto* ia = (NMITEMACTIVATE*)lp;
                    if (ia->iItem >= 0) {
                        HMENU m = CreatePopupMenu();
                        AppendMenuW(m, MF_STRING, ID_EDIT, L"Редактировать карточку...");
                        AppendMenuW(m, MF_STRING, ID_OPEN_TC, L"Показать файл репорта в Total Commander");
                        AppendMenuW(m, MF_STRING, ID_ONE, L"Обновить репорт этого ПК");
                        AppendMenuW(m, MF_STRING, ID_PING, L"Пинг выбранных");
                        AppendMenuW(m, MF_STRING, ID_UPTIME, L"Узнать время работы ПК");
                        AppendMenuW(m, MF_STRING, ID_AD_LOOKUP, L"Найти Ф.И.О., отдел и должность в AD");
                        int f = colField(ia->iSubItem);
                        if (f >= 0) {
                            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
                            AppendMenuW(m, MF_STRING, ID_COPY_CELL + f, (L"Копировать «" + S(LBL[f]) + L"»").c_str());
                        }
                        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
                        AppendMenuW(m, MF_STRING, ID_DEL, L"Удалить");
                        POINT pt; GetCursorPos(&pt);
                        TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hw, nullptr);
                        DestroyMenu(m);
                    }
                }
            } else if (nm->hwndFrom == ListView_GetHeader(hList)) {
                if (nm->code == NM_RCLICK) {
                    POINT pt; GetCursorPos(&pt);
                    POINT clientPt = pt;
                    HWND hHdr = ListView_GetHeader(hList);
                    ScreenToClient(hHdr, &clientPt);
                    HDHITTESTINFO hti{ clientPt };
                    int col = (int)SendMessageW(hHdr, HDM_HITTEST, 0, (LPARAM)&hti);
                    if (col >= 0) showColumnFilterPopup(col);
                }
            }
            return 0;
        }
        case WM_REPORT_PROGRESS:
            SendMessageW(hProg, PBM_SETRANGE32, 0, lp);
            SendMessageW(hProg, PBM_SETPOS, wp, 0);
            status(L"Разбор репортов: " + to_wstring(wp) + L" / " + to_wstring(lp));
            return 0;
        case WM_REPORT_DONE: {
            setBusy(false);
            if (wp == (WPARAM)-1) {
                status(L"Сканирование репортов отменено пользователем.");
                return 0;
            }
            if (wp == 2) {
                status(L"Скрипт репорта закрыт — обновляю базу из папки репортов...");
                startScanReports();
                return 0;
            }
            if (wp == 0 && lp) {
                auto* list = (vector<Pc>*)lp;
                int upd = 0, add = 0;
                for (auto& np : *list) {
                    int idx = findByName(np[F_NAME]);
                    if (idx >= 0) {
                        for (int f = F_NAME; f < NF; f++)
                            if (f != F_PING && f != F_UPTIME && !np[f].empty()) db[idx][f] = np[f];
                        upd++;
                    } else { db.push_back(np); add++; }
                }
                delete list;
                sortDbByName(); saveDb(); reloadAndRefresh();
                status(L"Готово: обновлено " + to_wstring(upd) + L", добавлено " + to_wstring(add));
            }
            return 0;
        }
        case WM_PING_PROGRESS:
            SendMessageW(hProg, PBM_SETRANGE32, 0, lp);
            SendMessageW(hProg, PBM_SETPOS, wp, 0);
            status(L"Пинг: " + to_wstring(wp) + L" / " + to_wstring(lp));
            return 0;
        case WM_PING_DONE: {
            setBusy(false);
            bool silentMode = (wp == 2 || wp == 3);
            if (wp == 1 || wp == 3) {
                status(silentMode ? L"Автопинг прерван." : L"Пинг отменён пользователем.");
                return 0;
            }
            auto* out = (vector<pair<size_t, S>>*)lp;
            int online = 0;
            for (auto& pr : *out) if (pr.first < db.size() && !pr.second.empty()) {
                db[pr.first][F_PING] = pr.second;
                if (isOnlinePingValue(pr.second)) online++;
                else db[pr.first][F_UPTIME].clear();
            }
            size_t total = out->size();
            delete out;
            saveDb(); reloadAndRefresh();
            if (silentMode)
                status(L"Автопинг (" + nowStr() + L"): онлайн " + to_wstring(online) + L" из " + to_wstring(total));
            else
                status(L"Пинг завершён: онлайн " + to_wstring(online) + L" из " + to_wstring(total));
            return 0;
        }
        case WM_UPTIME_PROGRESS:
            SendMessageW(hProg, PBM_SETRANGE32, 0, lp);
            SendMessageW(hProg, PBM_SETPOS, wp, 0);
            status(L"Опрос времени работы ПК: " + to_wstring(wp) + L" / " + to_wstring(lp));
            return 0;
        case WM_UPTIME_DONE: {
            setBusy(false);
            if (wp == 1) {
                status(L"Опрос времени работы ПК отменён пользователем.");
                return 0;
            }
            auto* out = (vector<pair<size_t, S>>*)lp;
            int okCnt = 0;
            for (auto& pr : *out) {
                if (pr.first < db.size() && !pr.second.empty()) {
                    db[pr.first][F_UPTIME] = pr.second;
                    okCnt++;
                }
            }
            size_t total = out->size();
            delete out;
            saveDb(); reloadAndRefresh();
            status(L"Время работы ПК обновлено: получено с " + to_wstring(okCnt) + L" из " + to_wstring(total) + L" онлайн-ПК");
            return 0;
        }
        case WM_AD_DONE: {
            setBusy(false);
            if (wp == 1) {
                status(L"Поиск в Active Directory отменён пользователем.");
                return 0;
            }
            auto* res = (AdLookupResult*)lp;
            if (!res) return 0;
            if (!res->error.empty()) {
                S err = res->error;
                delete res;
                status(L"Ошибка поиска в Active Directory.");
                MessageBoxW(hw, err.c_str(), L"Поиск в Active Directory", MB_ICONERROR);
                return 0;
            }
            int updatedPcs = 0, foundPcs = 0;
            for (const auto& it : res->items) {
                if (it.idx >= db.size() || !it.found) continue;
                foundPcs++;
                bool changed = false;
                if (!it.fio.empty() && db[it.idx][F_FIO] != it.fio) { db[it.idx][F_FIO] = it.fio; changed = true; }
                if (!it.dept.empty() && db[it.idx][F_DEPT] != it.dept) { db[it.idx][F_DEPT] = it.dept; changed = true; }
                if (!it.pos.empty() && db[it.idx][F_POS] != it.pos) { db[it.idx][F_POS] = it.pos; changed = true; }
                if (changed) updatedPcs++;
            }
            size_t totalChecked = res->items.size();
            delete res;
            if (updatedPcs > 0) saveDb();
            reloadAndRefresh();
            status(L"Поиск в AD завершён: найдено записей " + to_wstring(foundPcs) + L" из " + to_wstring(totalChecked) +
                   L", обновлено карточек ПК: " + to_wstring(updatedPcs));
            return 0;
        }
        case WM_SOCKETS_DONE: {
            setBusy(false);
            reloadSocketCache();
            S* msg = (S*)lp;
            if (msg) {
                status(*msg);
                if ((int)wp > 0) {
                    int reapplied = 0;
                    for (auto& p : db) {
                        if (!p[F_CPU].empty()) {
                            S s = lookupSocketInDb(p[F_CPU]);
                            if (!s.empty() && p[F_SOCKET] != s) { p[F_SOCKET] = s; reapplied++; }
                        }
                    }
                    if (reapplied > 0) { saveDb(); reloadAndRefresh(); }
                }
                delete msg;
            }
            return 0;
        }
        case WM_DRVDB_DONE: {
            setBusy(false);
            S* msg = (S*)lp;
            if (msg) {
                status(*msg);
                if (wp == 1) {
                    int reapplied = 0;
                    for (auto& p : db) {
                        if (!p[F_DISKMODEL].empty()) {
                            vector<S> dtypes;
                            for (auto& m : splitBy(p[F_DISKMODEL], L';'))
                                dtypes.push_back(detectDriveTypeFromModelAndInfo(m, p[F_DISKIF]));
                            S joined = joinDriveTypesSummary(dtypes);
                            if (!joined.empty() && p[F_DISKTYPE] != joined) { p[F_DISKTYPE] = joined; reapplied++; }
                        }
                    }
                    if (reapplied > 0) { saveDb(); reloadAndRefresh(); }
                }
                delete msg;
            }
            return 0;
        }
        case WM_STATUS: {
            S* s = (S*)lp; status(*s); delete s; return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_F3) {
                bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                findInTable(!shift);
                return 0;
            }
            if ((GetKeyState(VK_CONTROL) & 0x8000) && wp == 'F') {
                SetFocus(hSearch);
                SendMessageW(hSearch, EM_SETSEL, 0, -1);
                return 0;
            }
            if (wp == VK_F5) { startScanReports(); return 0; }
            if (wp == VK_DELETE && GetFocus() == hList) { SendMessageW(hw, WM_COMMAND, ID_DEL, 0); return 0; }
            break;
        case WM_CLOSE:
            if (busy) {
                if (MessageBoxW(hw, L"Выполняется операция. Прервать её и закрыть программу?", L"pcbase", MB_YESNO | MB_ICONQUESTION) == IDNO)
                    return 0;
                gCancelRequested = true;
            }
            KillTimer(hw, ID_TIMER_PERIODIC_PING);
            saveWinPlacement(hw);
            DestroyWindow(hw);
            return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int nShow) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&icc);

    NONCLIENTMETRICSW ncm{sizeof ncm};
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    hFont = CreateFontIndirectW(&ncm.lfMessageFont);
    ncm.lfMessageFont.lfWeight = FW_SEMIBOLD;
    hFontBold = CreateFontIndirectW(&ncm.lfMessageFont);

    loadCfg();
    if (!openSocketDb()) {
        MessageBoxW(nullptr, L"Не удалось открыть или создать базу сокетов sockets.sqlite3.", L"pcbase", MB_ICONWARNING);
    }
    if (!openMonitorDb()) {
        MessageBoxW(nullptr, L"Не удалось открыть или создать справочник мониторов monitors.sqlite3.", L"pcbase", MB_ICONWARNING);
    }
    drvEnsureReady();
    if (!openDb()) {
        MessageBoxW(nullptr, L"Не удалось открыть или создать базы данных pcbase.sqlite3 и users.sqlite3.", L"pcbase", MB_ICONERROR);
        return 1;
    }
    loadDb();
    migrateOldTsv();

    WNDCLASSW wc{}; wc.lpfnWndProc = mainProc; wc.hInstance = hi;
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));
    if (!wc.hIcon) wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PcbaseMain";
    RegisterClassW(&wc);

    int x = cfg.winW > 0 ? cfg.winX : CW_USEDEFAULT;
    int y = cfg.winW > 0 ? cfg.winY : CW_USEDEFAULT;
    int w = cfg.winW >= 640 ? cfg.winW : 1380;
    int h = cfg.winH >= 420 ? cfg.winH : 740;
    HWND hw = CreateWindowW(L"PcbaseMain", L"pcbase — база компьютеров", WS_OVERLAPPEDWINDOW,
                            x, y, w, h, nullptr, nullptr, hi, nullptr);
    ShowWindow(hw, cfg.winMax ? SW_SHOWMAXIMIZED : nShow);
    UpdateWindow(hw);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        if (m.message == WM_KEYDOWN) {
            if (m.wParam == VK_F3) {
                bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                findInTable(!shift);
                continue;
            }
            if ((GetKeyState(VK_CONTROL) & 0x8000) && m.wParam == 'F') {
                SetFocus(hSearch);
                SendMessageW(hSearch, EM_SETSEL, 0, -1);
                continue;
            }
            if (m.wParam == VK_RETURN && m.hwnd == hSearch) {
                findInTable(true);
                continue;
            }
        }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (gdb) sqlite3_close(gdb);
    if (gsdb) sqlite3_close(gsdb);
    if (gmdb) sqlite3_close(gmdb);
    WSACleanup(); CoUninitialize();
    return 0;
}
