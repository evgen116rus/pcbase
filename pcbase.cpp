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
static const wchar_t* SOCKURLS = L"sockets_urls.txt";
static const wchar_t* SOCKLOGFILE = L"sockets_update.log";
static const wchar_t* OLD_TSV = L"pcbase.tsv";
sqlite3* gdb = nullptr;
sqlite3* gsdb = nullptr;
vector<Pc> db;

struct CpuSocketEntry {
    const wchar_t* model;
    const wchar_t* socket;
    int year;
};
vector<pair<S, S>> gSocketList;

enum { ID_TIMER_PERIODIC_PING = 901 };
const UINT WM_PING_PROGRESS = WM_APP + 1, WM_PING_DONE = WM_APP + 2,
           WM_REPORT_PROGRESS = WM_APP + 3, WM_REPORT_DONE = WM_APP + 4, WM_STATUS = WM_APP + 6,
           WM_UPTIME_PROGRESS = WM_APP + 7, WM_UPTIME_DONE = WM_APP + 8;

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
    {L"Core 2 Duo E6300", L"LGA775", 2006}, {L"Core 2 Duo E6400", L"L"LGA775", 2006},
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

// ---------- база данных ПК (SQLite) ----------
bool dbExec(const char* sql) {
    char* err = nullptr;
    int rc = sqlite3_exec(gdb, sql, 0, 0, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}
bool openDb() {
    error_code ec;
    if (!fs::exists(DBFILE, ec) && fs::exists(L"pcbase.db", ec))
        fs::rename(L"pcbase.db", DBFILE, ec);
    if (sqlite3_open16(DBFILE, &gdb) != SQLITE_OK) return false;
    sqlite3_busy_timeout(gdb, 3000);
    string sql = "CREATE TABLE IF NOT EXISTS pc (";
    for (int i = 0; i < NF; i++) {
        sql += COLN[i];
        sql += " TEXT NOT NULL DEFAULT ''";
        if (i == F_NAME) sql += " PRIMARY KEY COLLATE NOCASE";
        sql += (i + 1 < NF) ? ", " : ")";
    }
    if (!dbExec(sql.c_str())) return false;
    set<string> have;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(gdb, "PRAGMA table_info(pc)", -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) { const unsigned char* n = sqlite3_column_text(st, 1); if (n) have.insert((const char*)n); }
        sqlite3_finalize(st);
    }
    for (int i = 0; i < NF; i++)
        if (!have.count(COLN[i])) dbExec((string("ALTER TABLE pc ADD COLUMN ") + COLN[i] + " TEXT NOT NULL DEFAULT ''").c_str());
    return true;
}
void loadDb() {
    db.clear();
    if (!gdb) return;
    string sql = "SELECT ";
    for (int i = 0; i < NF; i++) { sql += COLN[i]; sql += (i + 1 < NF) ? ", " : " "; }
    sql += "FROM pc ORDER BY name COLLATE NOCASE";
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
    bool ok = began && dbExec("DELETE FROM pc");
    string sql = "INSERT OR REPLACE INTO pc (";
    string ph;
    for (int i = 0; i < NF; i++) { sql += COLN[i]; sql += (i + 1 < NF) ? ", " : ") VALUES ("; ph += (i + 1 < NF) ? "?," : "?"; }
    sql += ph + ")";
    sqlite3_stmt* st = nullptr;
    if (ok && sqlite3_prepare_v2(gdb, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) ok = false;
    for (size_t r = 0; ok && r < db.size(); r++) {
        for (int i = 0; i < NF; i++) sqlite3_bind_text16(st, i + 1, db[r][i].c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) != SQLITE_DONE) ok = false;
        sqlite3_reset(st);
    }
    if (st) sqlite3_finalize(st);
    if (ok) ok = dbExec("COMMIT");
    if (!ok && began) dbExec("ROLLBACK");
    return ok;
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
        lo.find(L"non-rotational") != S::npos || lo.find(L"0 rpm") != S::npos ||
        lo.find(L"860 evo") != S::npos || lo.find(L"870 evo") != S::npos || lo.find(L"850 evo") != S::npos ||
        lo.find(L"860 pro") != S::npos || lo.find(L"870 pro") != S::npos)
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

static S parseOsArch(const S& text) {
    S lo = lower(text);
    if (lo.empty()) return L"";
    if (lo.find(L"64-bit") != S::npos || lo.find(L"64 бит") != S::npos ||
        lo.find(L"x64") != S::npos || lo.find(L"amd64") != S::npos || lo.find(L"ia64") != S::npos ||
        lo.find(L"win64") != S::npos)
        return L"x64";
    if (lo.find(L"32-bit") != S::npos || lo.find(L"32 бит") != S::npos ||
        lo.find(L"x86") != S::npos || lo.find(L"i386") != S::npos || lo.find(L"i686") != S::npos ||
        lo.find(L"win32") != S::npos)
        return L"x86";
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

static bool extractKeyVal(const S& l2, S& key, S& val) {
    size_t g = l2.find(L'\t'), g2 = l2.find(L"  ");
    size_t pos = S::npos;
    if (g != S::npos && g2 != S::npos) pos = min(g, g2);
    else if (g != S::npos) pos = g;
    else if (g2 != S::npos) pos = g2;
    if (pos != S::npos) {
        key = lower(trim(l2.substr(0, pos)));
        val = clean(l2.substr(pos));
        return !key.empty() && !val.empty();
    }
    static const wchar_t* knownKeys[] = {
        L"тип ос", L"архитектура ос", L"разрядность ос", L"тип ядра ос",
        L"операционная система", L"версия ос", L"версия windows",
        L"тип цп", L"системная плата", L"первичный адрес ip", L"системная память",
        L"видеоадаптер", L"дисковый накопитель", L"текущая частота", L"размер",
        L"модель", L"имя монитора", L"серийный номер", L"макс. видимая область экрана",
        L"тип устройства"
    };
    S lo = lower(l2);
    for (const wchar_t* k : knownKeys) {
        S ks(k);
        if (lo.rfind(ks, 0) == 0 && lo.size() > ks.size()) {
            size_t i = ks.size();
            if (lo[i] == L':' || lo[i] == L'=' || iswspace(lo[i])) {
                while (i < l2.size() && (l2[i] == L':' || l2[i] == L'=' || iswspace(l2[i]))) i++;
                key = ks;
                val = clean(l2.substr(i));
                return !val.empty();
            }
        }
    }
    return false;
}

Pc parseReport(const fs::path& path) {
    Pc r(NF);
    wistringstream ss(decode(readFile(path))); S line;
    S sect, sub;
    int ramSlots = 0;
    struct Dk { S model, size, iface, typeHint; };
    vector<Dk> disks;
    vector<S> gpuM, gpuV, aspiNvme, ddrFound;
    vector<Mon> mons;
    map<S, S> ataType, ataKind;
    S ataModel, osFull, osAlt, osArch, anyArch;
    while (getline(ss, line)) {
        S t = trim(line);
        if (t.empty()) continue;
        collectDdrTokens(t, ddrFound);
        if (t.rfind(L"--------[", 0) == 0) {
            size_t a = t.find(L"[ "), b = t.find(L" ]");
            sect = (a != S::npos && b != S::npos) ? t.substr(a + 2, b - a - 2) : L"";
            sub.clear();
            continue;
        }
        if (t[0] == L'[' && t.back() == L']') {
            sub = trim(t.substr(1, t.size() - 2));
            if (sect == L"Монитор") mons.push_back(Mon());
            ataModel.clear();
            if (sect == L"ATA") { S n, d; splitParen(sub, n, d); ataModel = normKey(n); }
            continue;
        }
        if (sect == L"ASPI") {
            auto f = splitGaps(t);
            for (size_t k = 0; k + 2 < f.size(); k++)
                if (f[k] == L"Дисковый накопитель") { if (lower(f[k + 1]) == L"nvme") aspiNvme.push_back(normKey(f[k + 2])); break; }
            continue;
        }
        size_t a = line.find_first_not_of(L" \t|");
        S l2 = trim(line.substr(a));
        S key, val;
        if (!extractKeyVal(l2, key, val)) continue;
        auto K = [&](const wchar_t* k) { return key == lower(k); };

        if (anyArch.empty() && (sect.rfind(L"Операционная система", 0) == 0 || sect.rfind(L"Суммарная информация", 0) == 0)) {
            S arch = parseOsArch(l2);
            if (!arch.empty()) anyArch = arch;
        }
        if (osArch.empty() && (K(L"Тип ОС") || K(L"Архитектура ОС") || K(L"Разрядность ОС") || K(L"Тип ядра ОС") || K(L"Операционная система"))) {
            S arch = parseOsArch(val);
            if (!arch.empty()) osArch = arch;
        }
        if (K(L"Операционная система") && osFull.empty() && !osVersionBuild(val).empty()) osFull = val;
        if (sect.rfind(L"Операционная система", 0) == 0 && osAlt.empty() && (K(L"Версия ОС") || K(L"Версия Windows") || K(L"Версия")) &&
            !osVersionBuild(val, L"x").empty()) osAlt = val;

        if (sect.rfind(L"Суммарная информация", 0) == 0) {
            if (K(L"Операционная система") && r[F_OS].empty()) r[F_OS] = val;
            else if (K(L"Тип ЦП") && r[F_CPU].empty()) r[F_CPU] = trim(val.substr(0, val.find(L',')));
            else if (K(L"Системная плата") && r[F_MB].empty()) r[F_MB] = val;
            else if (K(L"Первичный адрес IP") && r[F_IP].empty()) r[F_IP] = val;
            else if (K(L"Системная память") && r[F_RAMSIZE].empty()) {
                S n, d; splitParen(val, n, d);
                r[F_RAMSIZE] = ramGb(n);
                size_t sp = d.find(L' ');
                S ramTok = sp == S::npos ? d : d.substr(0, sp);
                if (lower(ramTok).rfind(L"ddr", 0) == 0 || lower(ramTok).rfind(L"lpddr", 0) == 0)
                    r[F_RAMTYPE] = upper(ramTok);
            }
            else if (K(L"Видеоадаптер")) {
                S n, d; splitParen(val, n, d);
                gpuM.push_back(n); gpuV.push_back(d);
            }
            else if (K(L"Дисковый накопитель")) {
                S n, d; splitParen(val, n, d);
                S size, iface, th = classifyHddOrSsd(n + L" " + d);
                for (auto& part : splitBy(d, L',')) {
                    if (th.empty()) th = classifyHddOrSsd(part);
                    if (size.empty() && (has(part, L"ГБ") || has(part, L"ТБ") || has(part, L"МБ") || has(part, L"GB") || has(part, L"TB"))) size = part;
                    else if (has(part, L"sata") || has(part, L"pci") || has(part, L"nvme") || has(part, L"usb") ||
                             has(part, L"scsi") || has(part, L"sas") || has(part, L"ide")) iface = diskIface(part);
                }
                disks.push_back({n, size, iface, th});
            }
        } else if (sect == L"DMI") {
            if (sub.rfind(L"Устройства памяти /", 0) == 0) {
                if (K(L"Текущая частота") && r[F_RAMFREQ].empty()) r[F_RAMFREQ] = val;
                if (K(L"Размер") && wcstod(val.c_str(), nullptr) > 0) ramSlots++;
            }
        } else if (sect == L"Монитор" && !mons.empty()) {
            Mon& m = mons.back();
            if (K(L"Модель")) m.model = val;
            else if (K(L"Имя монитора")) m.name = val;
            else if (K(L"Серийный номер")) m.sn = val;
            else if (K(L"Макс. видимая область экрана")) {
                size_t p = val.rfind(L'(');
                if (p != S::npos && val.back() == L')') m.diag = val.substr(p + 1, val.size() - p - 2);
            }
        } else if (sect == L"ATA") {
            if (!ataModel.empty()) {
                if (K(L"Тип устройства") && !ataType.count(ataModel)) ataType[ataModel] = ataIface(val);
                S k = classifyHddOrSsd(val);
                if (!k.empty()) ataKind[ataModel] = k;
            }
        }
    }

    if (osArch.empty()) osArch = parseOsArch(r[F_OS] + L" " + osFull + L" " + osAlt);
    if (osArch.empty()) osArch = anyArch;
    r[F_OSBIT] = osArch;

    vector<S> mm, md, ms, dm, ds, di, dt;
    for (auto& m : mons) {
        mm.push_back(m.model.empty() ? m.name : m.model);
        md.push_back(m.diag);
        ms.push_back(m.sn);
    }
    for (auto& d : disks) {
        dm.push_back(d.model);
        ds.push_back(d.size);
        S iface = resolveIface(d.iface, d.model, ataType, aspiNvme);
        di.push_back(iface);
        S kind = d.typeHint;
        if (kind.empty()) {
            S nm = normKey(d.model);
            for (auto& kv : ataKind)
                if (kv.first == nm || (kv.first.size() > 4 && nm.size() > 4 && (kv.first.find(nm) != S::npos || nm.find(kv.first) != S::npos))) {
                    kind = kv.second;
                    break;
                }
        }
        if (kind.empty()) kind = classifyHddOrSsd(d.model + L" " + iface);
        if (kind.empty() && has(iface, L"nvme")) kind = L"SSD";
        if (!kind.empty()) dt.push_back(kind);
    }
    r[F_OSBUILD] = osVersionBuild(!osFull.empty() ? osFull : osAlt, r[F_OS]);

    S dbSock = lookupSocketInDb(r[F_CPU]);
    r[F_SOCKET] = !dbSock.empty() ? dbSock : fallbackSocketFromCpu(r[F_CPU]);

    if (r[F_RAMTYPE].empty() && !ddrFound.empty()) r[F_RAMTYPE] = joinList(ddrFound);
    if (ramSlots > 0) r[F_RAMSLOTS] = to_wstring(ramSlots);
    r[F_GPU] = joinList(gpuM);
    r[F_VRAM] = joinList(gpuV);
    r[F_DISKCNT] = dm.empty() ? L"" : to_wstring(dm.size());
    r[F_DISKMODEL] = joinList(dm);
    r[F_DISKSIZE] = joinList(ds);
    r[F_DISKIF] = joinList(di);
    r[F_DISKTYPE] = joinUniqueList(dt);
    r[F_MONMODEL] = joinList(mm);
    r[F_MONDIAG] = joinList(md);
    r[F_MONSN] = joinList(ms);
    r[F_FILE] = path.filename().wstring();
    r[F_DATE] = fileDate(path);
    return r;
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE, LPSTR, int show) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(0, exe, MAX_PATH);
    SetCurrentDirectoryW(fs::path(exe).parent_path().c_str());

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc >= 4 && S(argv[1]) == L"--dump") {
        openSocketDb();
        Pc p = parseReport(argv[2]);
        S t;
        for (int f = 0; f < NF; f++) t += S(LBL[f]) + L": " + p[f] + L"\r\n";
        ofstream o(argv[3], ios::binary);
        o << toUtf8(t);
        if (gsdb) sqlite3_close(gsdb);
        LocalFree(argv);
        return 0;
    }
    if (argv) LocalFree(argv);

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    CoInitializeEx(0, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX ic{sizeof ic, ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&ic);
    loadCfg();
    if (!openSocketDb()) {
        MessageBoxW(0, L"Не удалось открыть офлайн-базу сокетов sockets.sqlite3 рядом с программой.",
                    L"pcbase", MB_ICONERROR);
        return 1;
    }
    if (!openDb()) {
        MessageBoxW(0, L"Не удалось открыть базу данных pcbase.sqlite3 рядом с программой.",
                    L"pcbase", MB_ICONERROR);
        if (gsdb) sqlite3_close(gsdb);
        return 1;
    }
    loadDb();

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(0, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PcBaseWnd";
    wc.hIcon = LoadIcon(0, IDI_APPLICATION);
    RegisterClassW(&wc);

    HWND hw = CreateWindowExW(0, wc.lpszClassName, L"База компьютеров (AIDA64)", WS_OVERLAPPEDWINDOW,
                              CW_USEDEFAULT, CW_USEDEFAULT, 1320, 760, 0, 0, hi, 0);
    ShowWindow(hw, show);

    MSG m;
    while (GetMessageW(&m, 0, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (gsdb) sqlite3_close(gsdb);
    if (gdb) sqlite3_close(gdb);
    return 0;
}
