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
static const wchar_t* DRVDBFILE = L"hddssd.sqlite3";        // база моделей HDD/SSD
static const wchar_t* DRVLOGFILE = L"hddssd_update.log";
static const wchar_t* OLD_TSV = L"pcbase.tsv";
sqlite3* gdb = nullptr;
sqlite3* gsdb = nullptr;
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
// PowerShell считает одинарной кавычкой и типографские ‘ ’ ‚ ‛: удваиваем все, иначе строку можно «закрыть» и выполнить код.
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
    // список отсортирован по длине ключа, поэтому точное совпадение находится раньше частичного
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
// Запуск без окна с захватом вывода; true, если процесс завершился сам с кодом 0.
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

// Скрипт PowerShell без окна; вывод всегда в UTF-8.
bool runPs(const S& script, DWORD timeoutMs, S& out) {
    S ps = L"$ProgressPreference='SilentlyContinue'; [Console]::OutputEncoding=[System.Text.Encoding]::UTF8; " + script;
    return runHiddenCapture(L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " +
                            encodePowerShellBase64(ps), timeoutMs, CP_UTF8, out);
}
// Включение TLS 1.2/1.3 для Invoke-WebRequest в Windows PowerShell 5.1.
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
    if (!ok) {
        S why = (const wchar_t*)sqlite3_errmsg16(gdb);
        if (began) dbExec("ROLLBACK");
        MessageBoxW(GetActiveWindow(), (L"Не удалось сохранить базу pcbase.sqlite3: " + why +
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
static bool hasZeroRpm(const S& lo) {
    for (size_t p = lo.find(L"0 rpm"); p != S::npos; p = lo.find(L"0 rpm", p + 1))
        if (p == 0 || !iswdigit(lo[p - 1])) return true;
    return false;
}

static S classifyHddOrSsd(const S& text) {
    S lo = lower(text);
    if (lo.empty()) return L"";
    if (lo.find(L"ssd") != S::npos || lo.find(L"nvme") != S::npos ||
        lo.find(L"solid state") != S::npos || lo.find(L"твердотельн") != S::npos ||
        lo.find(L"non-rotational") != S::npos || hasZeroRpm(lo))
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
// В базе лежат модели накопителей с явным типом HDD или SSD. Данные берутся из открытых источников
// (списки linuxhw/SMART и linuxhw/EnterpriseDrive, база smartmontools drivedb.h), см. drvSources().
// Поиск работает по нормализованному названию модели: сначала точное совпадение, затем семейство
// (часть до «-»), затем усечённые названия и, в последнюю очередь, шаблоны (regexp) из drivedb.h.
// Модуль не зависит от Windows: работает со строками UTF-8 и C API SQLite.
struct DrvRec {
    string vendor, model, type, iface, source;   // type: "HDD" или "SSD"
    int prio = 0;                                // чем больше, тем выше доверие к источнику
    bool trunc = false;                          // название в источнике обрезано («...»)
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
// Ключ поиска: только латинские буквы и цифры, нижний регистр («WDC WD10EZEX-08WN4A0» -> «wdcwd10ezex08wn4a0»).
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
// Слово-ёмкость: 250GB, 1TB, 240G, 1.5T.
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
// Название без слов-ёмкостей («SSD 860 EVO 500GB» -> «SSD 860 EVO»).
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
// Часть названия до первого «-» или пробела: основа семейства («WD10EZEX-08WN4A0» -> «wd10ezex»).
static string drvBaseKey(const string& s) {
    size_t p = s.find_first_of("- ");
    string head = (p == string::npos) ? string() : s.substr(0, p);
    string k = drvNorm(head);
    if (k.size() < 6) return "";
    bool dg = false;
    for (char c : k) if (drvIsDigit(c)) { dg = true; break; }
    return dg ? k : "";
}

// ---------- разбор источников ----------
// Списки linuxhw (All_HDD.md, All_SSD.md, All_NVMe.md): строки вида «| MFG | Model | Size | Drive ID | ... |».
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

// drivedb.h из smartmontools: массив записей { "семейство", "regexp модели", "regexp прошивки", "предупреждение", "параметры" }.
static bool drvContainsAny(const string& hay, std::initializer_list<const char*> needles) {
    for (const char* n : needles) if (hay.find(n) != string::npos) return true;
    return false;
}
// Семейство относится к SSD, если это видно по названию или по атрибутам износа в параметрах.
static string drvClassifyFamily(const string& family, const string& presets) {
    string f = drvLowerAscii(family);
    if (drvContainsAny(f, {"ssd", "solid state", "flash", "nvme", "sandforce", "indilinx", "emmc", "msata", "cfast", "compactflash"}))
        return "SSD";
    // SSD-семейства без слова SSD в названии (контроллеры и серии)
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
struct DrvTok { char kind; string s; };   // kind: '{' '}' ',' 's'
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
            if (lastStr && !out.empty() && out.back().kind == 's') out.back().s += s;   // соседние литералы склеиваются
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

// ---------- хранилище SQLite ----------
static bool drvDbExec(sqlite3* db, const char* sql) { return sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK; }
static bool drvDbEnsureSchema(sqlite3* db) {
    return drvDbExec(db,
        "CREATE TABLE IF NOT EXISTS drive_model ("
        " key TEXT NOT NULL,"                 // нормализованная модель
        " vendor TEXT NOT NULL DEFAULT '',"
        " model TEXT NOT NULL,"
        " type TEXT NOT NULL,"                // HDD | SSD
        " iface TEXT NOT NULL DEFAULT '',"    // NVMe, если известно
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
// Полностью заменяет записи одного источника новыми (в одной транзакции; при ошибке старые остаются).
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

// ---------- поиск в памяти ----------
struct DrvCompiled { string lit, src; char type; shared_ptr<regex> rx; bool bad = false; };
struct DrvCache {
    unordered_map<string, pair<char, int>> exact;     // ключ -> (H/S, приоритет)
    unordered_map<string, pair<char, int>> base;      // основа семейства -> (H/S, приоритет); '?' - типы расходятся
    vector<tuple<string, char, int>> prefixes;        // обрезанные названия
    set<string> vendors;                              // нормализованные имена производителей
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
        // квантификатор относится к предыдущему символу - он в префикс не входит
        if (i + 1 < rx.size() && (rx[i + 1] == '?' || rx[i + 1] == '*' || rx[i + 1] == '+' || rx[i + 1] == '{' || rx[i + 1] == '|')) break;
        lit += c;
        i++;
    }
    return drvLowerAscii(lit);
}
// Загружает таблицы SQLite в память (вызывать после каждого обновления базы).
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

struct DrvHit { string type; string how; };   // type: "HDD" / "SSD" / "" (не найдено)
static string drvTypeName(char t) { return t == 'S' ? "SSD" : t == 'H' ? "HDD" : ""; }

// Находит тип накопителя по названию модели из репорта, например «Samsung SSD 860 EVO 500GB» или «WDC WD10EZEX-08WN4A0».
static DrvHit drvLookup(const string& modelRaw) {
    DrvHit hit;
    string s = drvTrim(modelRaw);
    // служебные слова перед моделью
    for (const char* pre : {"nvme ", "ata ", "scsi ", "sata ", "usb "}) {
        if (drvLowerAscii(s).rfind(pre, 0) == 0) { s = drvTrim(s.substr(strlen(pre))); break; }
    }
// хвост « ATA Device» от AIDA64 мешает точному совпадению — срезаем
    {
        string lowS = drvLowerAscii(s);
        size_t p = lowS.find(" ata device");
        if (p != string::npos) s = drvTrim(s.substr(0, p));
    }

    if (drvNorm(s).size() < 3) return hit;

    lock_guard<mutex> g(gDrvMtx);
    if (!gDrv.loaded) return hit;

    string full = drvNorm(s), nocapS = drvStripCapacity(s), nocap = drvNorm(nocapS);
    // отбрасываем производителя в начале (самое длинное совпадение)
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
    // семейство: часть до «-» (у моделей одной серии отличается только хвост)
    {
        string vs = s;
        string vk;
        // снимаем производителя и с исходной строки, чтобы взять основу именно модели
        string lowS = drvLowerAscii(s);
        size_t cut = 0;
        for (const string& v : gDrv.vendors) {
            if (v.size() < 2 || lowS.size() < v.size()) continue;
            // сравнение по буквам-цифрам, пропуская разделители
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
    // усечённые в источнике названия
    for (const string& k : {nv, nvc, full}) {
        for (const auto& p : gDrv.prefixes)
            if (k.size() >= get<0>(p).size() && k.compare(0, get<0>(p).size(), get<0>(p)) == 0) {
                hit.type = drvTypeName(get<1>(p)); hit.how = "усечённое название"; return hit;
            }
    }
    // шаблоны из smartmontools drivedb.h
    string lowS = drvLowerAscii(s);
    for (auto& p : gDrv.patterns) {
        if (p.bad) continue;
        if (!p.lit.empty() && lowS.compare(0, p.lit.size(), p.lit) != 0) continue;
        if (!p.rx) {
            try { p.rx = make_shared<regex>(p.src, regex::extended | regex::icase | regex::nosubs); }
            catch (...) { p.bad = true; continue; }
        }
        try {
            if (regex_match(s, *p.rx)) { hit.type = drvTypeName(p.type); hit.how = "шаблон drivedb.h"; return hit; }
        } catch (...) { p.bad = true; }
    }
    return hit;
}


// ---------- обновление hddssd.sqlite3 через интернет (Windows) ----------
static S drvAscii(const string& s) { return S(s.begin(), s.end()); }

// Тип накопителя по модели из репорта: «HDD», «SSD» или пусто, если модели нет в базе.
static S drvTypeForModel(const S& model) {
    if (trim(model).empty()) return L"";
    return drvAscii(drvLookup(toUtf8(model)).type);
}
// Открывает hddssd.sqlite3 (создаёт пустую при отсутствии) и загружает её в память.
static bool drvReloadCache() {
    sqlite3* h = nullptr;
    if (sqlite3_open16(DRVDBFILE, &h) != SQLITE_OK) { if (h) sqlite3_close(h); return false; }
    sqlite3_busy_timeout(h, 5000);
    bool ok = drvDbEnsureSchema(h) && drvCacheLoad(h);
    sqlite3_close(h);
    return ok;
}
// После обновления базы пересчитывает «Тип диска» у ПК по сохранённым моделям дисков.
// Если для части дисков модели в базе нет, их прежние значения сохраняются.
static int recalcDiskTypesFromDrvDb() {
    int changed = 0;
    for (auto& p : db) {
        vector<S> models = splitBy(p[F_DISKMODEL], L';');
        vector<S> types;
        bool allFound = true, any = false;
        for (auto& m : models) {
            if (m.empty()) continue;
            S t = drvTypeForModel(m);
            if (t.empty()) allFound = false; else { types.push_back(t); any = true; }
        }
        if (!any) continue;
        if (!allFound) for (auto& o : splitBy(p[F_DISKTYPE], L';')) types.push_back(o);
        S nv = joinUniqueList(types);
        if (nv != p[F_DISKTYPE]) { p[F_DISKTYPE] = nv; changed++; }
    }
    if (changed) saveDb();
    return changed;
}

struct DrvSourceDef {
    S name;
    bool patterns;                 // true - файл drivedb.h, иначе список linuxhw
    string type, iface;
    int prio;
    vector<S> urls;                // по порядку: первый доступный
};
// Источники данных. Типы HDD/SSD в списках linuxhw известны из самих файлов (отдельные списки HDD, SSD, NVMe).
static vector<DrvSourceDef> drvSources() {
    const S smart = L"https://raw.githubusercontent.com/linuxhw/SMART/master/";
    const S ent = L"https://raw.githubusercontent.com/linuxhw/EnterpriseDrive/master/";
    vector<DrvSourceDef> v;
    v.push_back({L"linuxhw/SMART: HDD", false, "HDD", "", 30, {smart + L"All_HDD.md"}});
    v.push_back({L"linuxhw/SMART: SSD", false, "SSD", "", 30, {smart + L"All_SSD.md"}});
    v.push_back({L"linuxhw/SMART: NVMe", false, "SSD", "NVMe", 30, {smart + L"All_NVMe.md"}});
    v.push_back({L"linuxhw/EnterpriseDrive: HDD", false, "HDD", "", 25, {ent + L"All_HDD.md"}});
    v.push_back({L"linuxhw/EnterpriseDrive: SSD", false, "SSD", "", 25, {ent + L"All_SSD.md"}});
    v.push_back({L"linuxhw/EnterpriseDrive: NVMe", false, "SSD", "NVMe", 25, {ent + L"All_NVMe.md"}});
    v.push_back({L"smartmontools drivedb.h", true, "", "", 10, {
        L"https://www.smartmontools.org/export/HEAD/trunk/smartmontools/drivedb.h",
        L"https://svn.code.sf.net/p/smartmontools/code/trunk/smartmontools/drivedb.h",
        L"https://sourceforge.net/p/smartmontools/code/HEAD/tree/trunk/smartmontools/drivedb.h?format=raw",
        L"https://raw.githubusercontent.com/mirror/smartmontools/master/drivedb.h"}});
    return v;
}

// Скачивает файл через PowerShell (так же, как обновление сокетов: используются системные настройки сети и прокси).
static bool drvDownload(const S& url, const fs::path& dest, S& err) {
    S ps = PS_TLS +
           L"$u='" + escapePsSingleQuote(url) + L"'; $f='" + escapePsSingleQuote(dest.wstring()) + L"'; "
           L"try { "
           L"  $hdr=@{ 'User-Agent'='Mozilla/5.0 (Windows NT 10.0; Win64; x64) pcbase-hddssd-updater' }; "
           L"  Invoke-WebRequest -Uri $u -UseBasicParsing -TimeoutSec 600 -Headers $hdr -OutFile $f; "
           L"  Write-Output ('OK:' + (Get-Item -LiteralPath $f).Length) "
           L"} catch { "
           L"  $d = $_.Exception.Message; "
           L"  if ($_.Exception.InnerException) { $d += ' | ' + $_.Exception.InnerException.Message } "
           L"  Write-Output ('ERR:' + $d); exit 1 "
           L"}";
    S out;
    bool ok = runPs(ps, 660000, out);
    S errDetail;
    bool gotOk = false;
    wistringstream lss(out);
    S ln;
    while (getline(lss, ln)) {
        if (!ln.empty() && ln.back() == L'\r') ln.pop_back();
        if (ln.rfind(L"OK:", 0) == 0) gotOk = true;
        else if (ln.rfind(L"ERR:", 0) == 0) errDetail = trim(ln.substr(4));
    }
    if (gotOk && ok) return true;
    err = !errDetail.empty() ? errDetail
          : (trim(out).empty() ? L"PowerShell вернул ошибку без текста (возможен таймаут или блокировка запуска)" : clean(out));
    return false;
}

struct DrvUpdateResult {
    int okCount = 0, total = 0;
    long long models = 0, patterns = 0;
    S summary;
    vector<S> errors;
};

static DrvUpdateResult updateDriveDbFromWeb(HWND hw) {
    DrvUpdateResult res;
    error_code ec;
    appendLog(DRVLOGFILE, L"=== Начало обновления базы HDD/SSD hddssd.sqlite3 ===");
    appendLog(DRVLOGFILE, L"Файл БД: " + fs::absolute(DRVDBFILE, ec).wstring());

    sqlite3* h = nullptr;
    if (sqlite3_open16(DRVDBFILE, &h) != SQLITE_OK || !h) {
        if (h) sqlite3_close(h);
        res.summary = L"Не удалось открыть hddssd.sqlite3 рядом с программой (проверьте права на запись в папку).";
        appendLog(DRVLOGFILE, L"ОШИБКА: " + res.summary);
        return res;
    }
    sqlite3_busy_timeout(h, 5000);
    drvDbEnsureSchema(h);

    vector<DrvSourceDef> srcs = drvSources();
    res.total = (int)srcs.size();
    const string stamp = toUtf8(nowFullStr());
    fs::path tmpDir = fs::temp_directory_path(ec);

    for (size_t i = 0; i < srcs.size(); i++) {
        const DrvSourceDef& sd = srcs[i];
        PostMessageW(hw, WM_STATUS, 0, (LPARAM) new S(L"База HDD/SSD: " + to_wstring(i + 1) + L" / " + to_wstring(srcs.size()) + L" — " + sd.name + L"..."));
        PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)i, (LPARAM)srcs.size());
        appendLog(DRVLOGFILE, L"[" + to_wstring(i + 1) + L"/" + to_wstring(srcs.size()) + L"] Источник: " + sd.name);

        bool got = false;
        S lastErr;
        for (const S& url : sd.urls) {
            appendLog(DRVLOGFILE, L"  Запрос: " + url);
            fs::path tmp = tmpDir / (L"pcbase_hddssd_" + to_wstring(GetCurrentProcessId()) + L"_" + to_wstring(i) + L".tmp");
            S err;
            if (!drvDownload(url, tmp, err)) {
                lastErr = err;
                appendLog(DRVLOGFILE, L"  ОШИБКА загрузки: " + err);
                fs::remove(tmp, ec);
                continue;
            }
            string text;
            {
                ifstream f(tmp, ios::binary);
                stringstream ss;
                ss << f.rdbuf();
                text = ss.str();
            }
            fs::remove(tmp, ec);
            appendLog(DRVLOGFILE, L"  Получено байт: " + to_wstring(text.size()));

            string dbErr;
            bool stored = false;
            if (sd.patterns) {
                vector<DrvPat> pats;
                size_t n = drvParseSmartDrivedb(text, pats);
                if (n < 100) {
                    lastErr = L"в файле не найдено шаблонов drivedb.h (получено " + to_wstring(n) + L")";
                    appendLog(DRVLOGFILE, L"  ОШИБКА разбора: " + lastErr);
                    continue;
                }
                stored = drvDbReplacePatterns(h, toUtf8(sd.name), toUtf8(url), pats, stamp, dbErr);
                if (stored) appendLog(DRVLOGFILE, L"  Записано шаблонов: " + to_wstring(n));
            } else {
                vector<DrvRec> recs;
                size_t n = drvParseLinuxhw(text, sd.type.c_str(), sd.iface.c_str(), toUtf8(sd.name).c_str(), sd.prio, recs);
                if (n < 100) {
                    lastErr = L"в файле не найдено моделей (получено " + to_wstring(n) + L"), возможно изменился формат источника";
                    appendLog(DRVLOGFILE, L"  ОШИБКА разбора: " + lastErr);
                    continue;
                }
                stored = drvDbReplaceModels(h, toUtf8(sd.name), toUtf8(url), recs, stamp, dbErr);
                if (stored) appendLog(DRVLOGFILE, L"  Записано моделей: " + to_wstring(n));
            }
            if (!stored) {
                lastErr = L"ошибка записи в SQLite: " + drvAscii(dbErr);
                appendLog(DRVLOGFILE, L"  ОШИБКА: " + lastErr);
                continue;
            }
            got = true;
            break;
        }
        if (got) res.okCount++;
        else res.errors.push_back(sd.name + L": " + lastErr);
    }

    // итоговые числа из самой базы
    auto scalar = [&](const char* sql) {
        long long v = 0;
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(h, sql, -1, &st, nullptr) == SQLITE_OK) {
            if (sqlite3_step(st) == SQLITE_ROW) v = sqlite3_column_int64(st, 0);
            sqlite3_finalize(st);
        }
        return v;
    };
    res.models = scalar("SELECT COUNT(DISTINCT key) FROM drive_model");
    res.patterns = scalar("SELECT COUNT(*) FROM drive_pattern");
    sqlite3_close(h);

    PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)srcs.size(), (LPARAM)srcs.size());
    res.summary = L"База HDD/SSD: источников обновлено " + to_wstring(res.okCount) + L" из " + to_wstring(res.total) +
                  L"; в базе моделей " + to_wstring(res.models) + L", шаблонов семейств " + to_wstring(res.patterns) + L".";
    appendLog(DRVLOGFILE, L"Итог: " + res.summary);
    appendLog(DRVLOGFILE, L"=== Завершение обновления базы HDD/SSD ===");
    return res;
}

// Разрядность ОС (x86 или x64) из текста строки репорта: ищем отдельное слово x64 / x86 / x32 / x86_64
// (например «ACPI x64-based PC» или «…-x64»). x32 и x86 - одно и то же, выводим x86.
static bool isAsciiAlnum(wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z'); }
static S osBitnessFromText(const S& text) {
    S s = lower(text);
    for (size_t pos = s.find(L'x'); pos != S::npos; pos = s.find(L'x', pos + 1)) {
        if (pos > 0 && isAsciiAlnum(s[pos - 1])) continue;
        size_t e = pos + 1;
        while (e < s.size() && s[e] >= L'0' && s[e] <= L'9') e++;
        S num = s.substr(pos + 1, e - pos - 1);
        if (num.empty()) continue;
        if (e < s.size() && isAsciiAlnum(s[e])) continue;
        if (num == L"64") return L"x64";
        if (num == L"86") return s.compare(e, 3, L"_64") == 0 ? L"x64" : L"x86";
        if (num == L"32") return L"x86";
    }
    return L"";
}

Pc parseReport(const fs::path& path) {
    Pc r(NF);
    wistringstream ss(decode(readFile(path))); S line;
    S sect, sub;
    int ramSlots = 0;
    S xmpFreq;          // частота из строки «Скорость памяти (XMP)»
    struct Dk { S model, size, iface, dtype; };
    // «модель (объём, интерфейс)» из строки «Дисковый накопитель»
    auto parseDiskLine = [](const S& val) {
        S n, d; splitParen(val, n, d);
        S size, iface, dt = classifyHddOrSsd(val);
        for (auto& part : splitBy(d, L',')) {
            if (dt.empty()) dt = classifyHddOrSsd(part);
            if (size.empty() && (has(part, L"ГБ") || has(part, L"ТБ") || has(part, L"МБ") || has(part, L"GB") || has(part, L"TB"))) size = part;
            else if (has(part, L"sata") || has(part, L"pci") || has(part, L"nvme") || has(part, L"usb") ||
                     has(part, L"scsi") || has(part, L"sas") || has(part, L"ide")) iface = diskIface(part);
        }
        return Dk{n, size, iface, dt};
    };
    vector<Dk> disks, storageDisks;   // storageDisks - из раздела «Хранение данных»
    vector<S> gpuM, gpuV, aspiNvme, ddrFound, detectedDiskTypes;
    vector<Mon> mons;
    map<S, S> ataType, diskTypeByKey;
    S ataModel, osFull, osAlt;
    S bitComp, bitModule;   // разрядность ОС: по «Тип компьютера» и по «Тестовый модуль»
    bool ataGot = false;

    while (getline(ss, line)) {
        S t = trim(line);
        if (t.empty()) continue;
        collectDdrTokens(t, ddrFound);

        {   // разрядность ОС: «Тип компьютера ACPI x64-based PC» и «Тестовый модуль …-x64»
            size_t a0 = t.find_first_not_of(L" \t|");
            S tt = lower(a0 == S::npos ? S() : t.substr(a0));
            auto starts = [&](const wchar_t* key) { size_t n = wcslen(key); return tt.compare(0, n, key) == 0; };
            if (bitComp.empty() && (starts(L"тип компьютера") || starts(L"computer type")))
                bitComp = osBitnessFromText(tt.substr(starts(L"тип компьютера") ? wcslen(L"тип компьютера") : wcslen(L"computer type")));
            else if (bitModule.empty() && (starts(L"тестовый модуль") || starts(L"benchmark module")))
                bitModule = osBitnessFromText(tt.substr(starts(L"тестовый модуль") ? wcslen(L"тестовый модуль") : wcslen(L"benchmark module")));
        }

        if (t.rfind(L"--------[", 0) == 0) {
            size_t a = t.find(L"[ "), b = t.find(L" ]");
            sect = (a != S::npos && b != S::npos) ? t.substr(a + 2, b - a - 2) : L"";
            sub.clear();
            continue;
        }
        if (t[0] == L'[' && t.back() == L']') {
            sub = trim(t.substr(1, t.size() - 2));
            if (sect == L"Монитор") mons.push_back(Mon());
            ataModel.clear(); ataGot = false;
            if (sect == L"ATA") {
                S n, d; splitParen(sub, n, d);
                ataModel = normKey(n);
                S dt = classifyHddOrSsd(sub);
                if (!dt.empty() && !ataModel.empty()) diskTypeByKey[ataModel] = dt;
            } else if (has(sect, L"диск") || has(sect, L"storage") || has(sect, L"smart") || has(sect, L"nvme")) {
                S n, d; splitParen(sub, n, d);
                S kn = normKey(n);
                S dt = classifyHddOrSsd(sub);
                if (!dt.empty() && !kn.empty() && diskTypeByKey[kn].empty()) diskTypeByKey[kn] = dt;
            }
            continue;
        }

        if (sect == L"ASPI") {
            auto f = splitGaps(t);
            for (size_t k = 0; k + 2 < f.size(); k++) {
                if (f[k] == L"Дисковый накопитель") {
                    S kn = normKey(f[k + 2]);
                    if (lower(f[k + 1]) == L"nvme") {
                        aspiNvme.push_back(kn);
                        if (!kn.empty()) diskTypeByKey[kn] = L"SSD";
                    } else {
                        S dt = classifyHddOrSsd(t);
                        if (!dt.empty() && !kn.empty() && diskTypeByKey[kn].empty()) diskTypeByKey[kn] = dt;
                    }
                    break;
                }
            }
        }

        size_t a = line.find_first_not_of(L" \t|");
        if (a == S::npos) continue;   // строка только из «|» и пробелов
        S l2 = trim(line.substr(a));
        size_t g = l2.find(L'\t'), g2 = l2.find(L"  ");
        if (g == S::npos || (g2 != S::npos && g2 < g)) g = g2;
        if (g == S::npos) {
            if (has(sect, L"диск") || has(sect, L"storage") || has(sect, L"smart") ||
                has(sect, L"nvme") || has(sect, L"устройств") || has(sect, L"ata")) {
                S dt = classifyHddOrSsd(l2);
                if (!dt.empty()) {
                    if (!ataModel.empty() && diskTypeByKey[ataModel].empty()) diskTypeByKey[ataModel] = dt;
                    detectedDiskTypes.push_back(dt);
                }
            }
            continue;
        }

        S key = lower(trim(l2.substr(0, g))), val = clean(l2.substr(g));
        if (val.empty()) continue;
        auto K = [&](const wchar_t* k) { return key == lower(k); };

        if (K(L"Операционная система") && osFull.empty() && !osVersionBuild(val).empty()) osFull = val;
        if (sect.rfind(L"Операционная система", 0) == 0 && osAlt.empty() && (K(L"Версия ОС") || K(L"Версия Windows") || K(L"Версия")) &&
            !osVersionBuild(val, L"x").empty()) osAlt = val;

        if (sect.rfind(L"Суммарная информация", 0) == 0) {
            if (K(L"Операционная система") && r[F_OS].empty()) r[F_OS] = val;
            else if (K(L"Тип ЦП") && r[F_CPU].empty()) r[F_CPU] = trim(val.substr(0, val.find(L',')));
            else if (K(L"Системная плата") && r[F_MB].empty()) r[F_MB] = val;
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
                Dk dk = parseDiskLine(val);
                if (dk.dtype.empty()) dk.dtype = classifyHddOrSsd(dk.model);
                disks.push_back(dk);
            }
        } else if (sect == L"DMI") {
            if (sub.rfind(L"Устройства памяти /", 0) == 0) {
                if (K(L"Текущая частота") && r[F_RAMFREQ].empty()) r[F_RAMFREQ] = val;
                if (K(L"Размер") && wcstod(val.c_str(), nullptr) > 0) ramSlots++;
            }
       } else if (sect == L"SPD") {
            } else if (sect == L"SPD") {
            if (K(L"Скорость памяти (XMP)") || K(L"Скорость памяти") || K(L"Memory Speed")) {
                S n, d; splitParen(val, n, d);          // «DDR4-3200 (1600 МГц)» -> n, d
                S f = !d.empty() ? d : n;
                if (has(f, L"МГц") || has(f, L"MHz") || has(f, L"MT/s")) {
                    if (r[F_RAMFREQ].empty()) r[F_RAMFREQ] = f;
                    if (K(L"Скорость памяти (XMP)")) xmpFreq = f;   // запоминаем XMP отдельно
                }
            }
        } else if (sect == L"Монитор" && !mons.empty()) {
        
        } else if (sect == L"Монитор" && !mons.empty()) {
            Mon& m = mons.back();
            if (K(L"Модель")) m.model = val;
            else if (K(L"Имя монитора")) m.name = val;
            else if (K(L"Серийный номер")) m.sn = val;
            else if (K(L"Макс. видимая область экрана")) {
                size_t p = val.rfind(L'(');
                if (p != S::npos && val.back() == L')') m.diag = val.substr(p + 1, val.size() - p - 2);
            }
        } else if ((has(sect, L"хранение данных") || has(sect, L"физические диски") || has(sect, L"storage")) &&
                   K(L"Дисковый накопитель")) {
            // раздел «Хранение данных»: «Дисковый накопитель  модель (объём, интерфейс)»
            Dk dk = parseDiskLine(val);
            if (!trim(dk.model).empty()) storageDisks.push_back(dk);
        } else if (sect == L"ATA") {
            if (K(L"Тип устройства") && !ataModel.empty() && !ataGot) {
                ataType[ataModel] = ataIface(val);
                ataGot = true;
                S dt = classifyHddOrSsd(val);
                if (!dt.empty() && diskTypeByKey[ataModel].empty()) diskTypeByKey[ataModel] = dt;
            }
            if (!ataModel.empty()) {
                S dt = classifyHddOrSsd(key + L" " + val);
                if (!dt.empty() && diskTypeByKey[ataModel].empty()) diskTypeByKey[ataModel] = dt;
            }
        }

        if (has(sect, L"диск") || has(sect, L"storage") || has(sect, L"smart") ||
            has(sect, L"nvme") || has(key, L"диск") || has(key, L"накопител") ||
            has(key, L"тип устройства") || has(key, L"форм-фактор") || has(key, L"интерфейс")) {
            S dt = classifyHddOrSsd(key + L" " + val);
            if (!dt.empty()) {
                detectedDiskTypes.push_back(dt);
                if (!ataModel.empty() && diskTypeByKey[ataModel].empty()) diskTypeByKey[ataModel] = dt;
                S kn = normKey(val);
                if (!kn.empty() && diskTypeByKey[kn].empty()) diskTypeByKey[kn] = dt;
            }
        }
    }

    vector<S> mm, md, ms, dm, ds, di, dtList;
    if (disks.empty() && !storageDisks.empty()) disks = storageDisks;   // в «Суммарной информации» дисков нет - берём из «Хранения данных»
    for (auto& m : mons) { mm.push_back(m.model.empty() ? m.name : m.model); md.push_back(m.diag); ms.push_back(m.sn); }
    for (auto& d : disks) {
        dm.push_back(d.model);
        ds.push_back(d.size);
        S ifc = resolveIface(d.iface, d.model, ataType, aspiNvme);
        di.push_back(ifc);

        S dt = drvTypeForModel(d.model);   // сначала ищем модель в базе HDD/SSD (hddssd.sqlite3)
        if (dt.empty()) dt = d.dtype;      // не найдена - определяем по признакам из репорта
        S nm = normKey(d.model);
        if (dt.empty() && !nm.empty()) {
            auto it = diskTypeByKey.find(nm);
            if (it != diskTypeByKey.end()) dt = it->second;
            if (dt.empty()) {
                for (const auto& kv : diskTypeByKey) {
                    if (!kv.second.empty() && kv.first.size() > 4 && nm.size() > 4 &&
                        (kv.first.find(nm) != S::npos || nm.find(kv.first) != S::npos)) {
                        dt = kv.second;
                        break;
                    }
                }
            }
        }
        if (dt.empty()) dt = classifyHddOrSsd(d.model + L" " + ifc);
        if (dt.empty() && has(ifc, L"nvme")) dt = L"SSD";
        if (!dt.empty()) dtList.push_back(dt);
    }

    if (dtList.empty() && !detectedDiskTypes.empty()) {
        for (const auto& x : detectedDiskTypes) dtList.push_back(x);
    }

    r[F_OSBUILD] = osVersionBuild(!osFull.empty() ? osFull : osAlt, r[F_OS]);
    r[F_OSBIT] = !bitComp.empty() ? bitComp : bitModule;

    S dbSock = lookupSocketInDb(r[F_CPU]);
    r[F_SOCKET] = !dbSock.empty() ? dbSock : fallbackSocketFromCpu(r[F_CPU]);

    if (r[F_RAMTYPE].empty() && !ddrFound.empty()) r[F_RAMTYPE] = joinList(ddrFound);
    if (ramSlots > 0) r[F_RAMSLOTS] = to_wstring(ramSlots);
        if (!xmpFreq.empty()) r[F_RAMFREQ] = xmpFreq;   // XMP имеет приоритет над «Текущей частотой» и «Скоростью памяти»
    r[F_GPU] = joinList(gpuM);
    r[F_VRAM] = joinList(gpuV);
    r[F_DISKCNT] = dm.empty() ? L"" : to_wstring(dm.size());
    r[F_DISKMODEL] = joinList(dm);
    r[F_DISKTYPE] = joinUniqueList(dtList);
    r[F_DISKSIZE] = joinList(ds);
    r[F_DISKIF] = joinList(di);
    r[F_MONMODEL] = joinList(mm);
    r[F_MONDIAG] = joinList(md);
    r[F_MONSN] = joinList(ms);
    r[F_FILE] = path.filename().wstring();
    r[F_DATE] = fileDate(path);
    return r;
}

// ---- сопоставление файла репорта с компьютером из столбца «Имя ПК» ----
static bool digitsAt(const S& s, size_t a, size_t n) {
    if (a + n > s.size()) return false;
    for (size_t k = a; k < a + n; k++) if (!iswdigit(s[k])) return false;
    return true;
}
static bool hasDateTimeSuffix(const S& s) {
    if (s.size() < 21) return false;
    size_t p = s.size() - 20;
    return s[p] == L'_' && digitsAt(s, p + 1, 4) && s[p + 5] == L'-' && digitsAt(s, p + 6, 2) && s[p + 8] == L'-' &&
           digitsAt(s, p + 9, 2) && s[p + 11] == L'_' && digitsAt(s, p + 12, 2) && s[p + 14] == L'-' &&
           digitsAt(s, p + 15, 2) && s[p + 17] == L'-' && digitsAt(s, p + 18, 2);
}
vector<S> pcNameCandidatesFromStem(const S& stem) {
    S s = trim(stem);
    while (!s.empty() && s[0] == L'\\') s.erase(0, 1);
    S ls = lower(s);
    if (ls.rfind(L"report_", 0) == 0 || ls.rfind(L"report-", 0) == 0) s = s.substr(7);
    while (!s.empty() && s[0] == L'\\') s.erase(0, 1);
    vector<S> out;
    auto add = [&](const S& x) {
        S t = trim(x);
        if (!t.empty() && find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
    };
    if (hasDateTimeSuffix(s)) add(s.substr(0, s.size() - 20));
    S cur = s;
    add(cur);
    for (int k = 0; k < 2; k++) {
        size_t us = cur.rfind(L'_');
        if (us == S::npos) break;
        S tail = cur.substr(us + 1);
        int digits = 0;
        bool onlyDigits = !tail.empty();
        for (wchar_t c : tail) { if (iswdigit(c)) digits++; else if (c != L'-') onlyDigits = false; }
        if (!onlyDigits || digits < 4) break;
        cur = cur.substr(0, us);
        add(cur);
    }
    return out;
}
S extractPcNameFromReportStem(const S& stem) {
    auto v = pcNameCandidatesFromStem(stem);
    return v.empty() ? S() : v[0];
}
static S shortHostName(const S& n) {
    S t = lower(trim(n));
    size_t d = t.find(L'.');
    return d == S::npos ? t : t.substr(0, d);
}

int matchExistingPcForReport(const fs::path& filePath, const Pc& parsed) {
    auto cands = pcNameCandidatesFromStem(filePath.stem().wstring());

    for (auto& c : cands) { int idx = findByName(c); if (idx >= 0) return idx; }

    for (auto& c : cands) {
        S k = normKey(c);
        if (k.empty()) continue;
        int hit = -1, cnt = 0;
        for (size_t i = 0; i < db.size(); i++) if (normKey(db[i][F_NAME]) == k) { hit = (int)i; cnt++; }
        if (cnt == 1) return hit;
    }

    for (auto& c : cands) {
        S sc = shortHostName(c);
        if (sc.empty()) continue;
        int hit = -1, cnt = 0;
        for (size_t i = 0; i < db.size(); i++) {
            S dn = trim(db[i][F_NAME]);
            if (dn.find(L'.') == S::npos && c.find(L'.') == S::npos) continue;
            if (shortHostName(dn) == sc) { hit = (int)i; cnt++; }
        }
        if (cnt == 1) return hit;
    }

    S fn = lower(parsed[F_FILE]);
    if (!fn.empty())
        for (size_t i = 0; i < db.size(); i++) if (lower(db[i][F_FILE]) == fn) return (int)i;
    return -1;
}

S importReports() {
    error_code ec;
    if (!fs::is_directory(cfg.reports, ec)) return L"Папка репортов не найдена: " + cfg.reports;
    int upd = 0, skippedNoPc = 0, files = 0;
    vector<S> unmatched;
    // Репорты одного ПК копятся с каждым запуском; разбираем только самый новый файл каждого ПК.
    map<S, pair<S, fs::path>> newest;   // имя ПК из имени файла -> (дата файла, путь)
    for (auto& e : fs::directory_iterator(cfg.reports, ec)) {
        if (!e.is_regular_file()) continue;
        if (lower(e.path().extension().wstring()) != L".txt") continue;
        files++;
        S key = lower(extractPcNameFromReportStem(e.path().stem().wstring()));
        S date = fileDate(e.path());
        auto it = newest.find(key);
        if (it == newest.end() || date > it->second.first || (date == it->second.first && e.path() > it->second.second))
            newest[key] = {date, e.path()};
    }
    for (auto& kv : newest) {
        const fs::path& path = kv.second.second;
        Pc p = parseReport(path);
        int i = matchExistingPcForReport(path, p);
        if (i < 0) { skippedNoPc++; if (unmatched.size() < 3) unmatched.push_back(extractPcNameFromReportStem(path.stem().wstring())); continue; }
        if (!db[i][F_DATE].empty() && p[F_DATE] < db[i][F_DATE]) continue;
        for (int f = 0; f < NF; f++) {
            if (f == F_NAME || f == F_IP || f == F_NOTE || f == F_PING || f == F_UPTIME) continue;
            if (!p[f].empty()) db[i][f] = p[f];
        }
        upd++;
    }
    sortDbByName();
    saveDb();
    S msg = L"Импорт: файлов " + to_wstring(files) + L", обновлено " + to_wstring(upd) +
            L", без ПК в базе " + to_wstring(skippedNoPc);
    if (!unmatched.empty()) {
        msg += L" (";
        for (size_t k = 0; k < unmatched.size(); k++) msg += (k ? L", " : L"") + unmatched[k];
        if (skippedNoPc > (int)unmatched.size()) msg += L", ...";
        msg += L")";
    }
    return msg;
}

// ---------- интеграция со скриптом AD (ad_lookup.ps1) ----------
fs::path resolveAdScriptPath() {
    fs::path p(cfg.adScript.empty() ? L"ad_lookup.ps1" : cfg.adScript);
    if (p.is_absolute()) return p;
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(0, exe, MAX_PATH);
    return fs::path(exe).parent_path() / p;
}

map<S, S> parseAdKeyValueOutput(const S& raw, const wchar_t* endMarker) {
    map<S, S> kv;
    wistringstream ss(raw);
    S line;
    while (getline(ss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (line == endMarker) break;
        size_t eq = line.find(L'=');
        if (eq == S::npos) continue;
        S k = trim(line.substr(0, eq));
        S v = trim(line.substr(eq + 1));
        if (!k.empty() && !v.empty()) kv[k] = v;
    }
    return kv;
}

static S extractDepartmentFromAdKv(const map<S, S>& userKv) {
    S deptName;
    for (const wchar_t* key : {L"Отдел", L"Department", L"Подразделение"}) {
        auto it = userKv.find(key);
        if (it != userKv.end() && !trim(it->second).empty()) {
            deptName = trim(it->second);
            break;
        }
    }
    S divCode;
    for (const wchar_t* key : {L"Код подр.", L"Код подразделения", L"DepartmentCode"}) {
        auto it = userKv.find(key);
        if (it != userKv.end() && !trim(it->second).empty()) {
            divCode = trim(it->second);
            break;
        }
    }
    if (!deptName.empty() && !divCode.empty()) return deptName + L", " + divCode;
    if (!deptName.empty()) return deptName;
    if (!divCode.empty()) return divCode;
    return L"";
}

void enrichPcFromAd(Pc& p, S& statusNote) {
    fs::path scriptPath = resolveAdScriptPath();
    error_code ec;
    if (!fs::exists(scriptPath, ec)) {
        statusNote = L" (скрипт AD не найден: " + scriptPath.filename().wstring() + L")";
        return;
    }
    S cleanComp = trim(p[F_NAME]);
    while (!cleanComp.empty() && cleanComp[0] == L'\\') cleanComp.erase(0, 1);
    if (!validHost(cleanComp)) {
        statusNote = L" (недопустимое имя ПК для запроса в AD)";
        return;
    }

    S compQuery = L"\\\\" + cleanComp;
    S psComp = L"& '" +
               escapePsSingleQuote(scriptPath.wstring()) + L"' -Mode Computer -Query '" +
               escapePsSingleQuote(compQuery) + L"' -AsKeyValue";
    S outComp;
    if (!runPs(psComp, 25000, outComp)) {
        statusNote = L" (ошибка вызова скрипта AD при поиске ПК)";
        return;
    }
    map<S, S> compKv = parseAdKeyValueOutput(outComp, L"---COMP_END---");
    if (compKv.empty()) {
        statusNote = L" (ПК не найден в AD)";
        return;
    }
    if (p[F_OS].empty() && compKv.count(L"ОС")) p[F_OS] = compKv[L"ОС"];

    S userName = compKv.count(L"Имя пользователя") ? trim(compKv[L"Имя пользователя"]) : L"";
    if (userName.empty()) {
        statusNote = L" (в AD у ПК не указано «Имя пользователя»)";
        return;
    }

    S psUser = L"& '" +
               escapePsSingleQuote(scriptPath.wstring()) + L"' -Mode User -Query '" +
               escapePsSingleQuote(userName) + L"' -AsKeyValue";
    S outUser;
    if (!runPs(psUser, 25000, outUser)) {
        statusNote = L" (ошибка вызова скрипта AD при поиске пользователя «" + userName + L"»)";
        return;
    }
    map<S, S> userKv = parseAdKeyValueOutput(outUser, L"---USER_END---");
    if (userKv.empty()) {
        statusNote = L" (пользователь «" + userName + L"» не найден в AD)";
        return;
    }

    if (userKv.count(L"ФИО")) p[F_FIO] = userKv[L"ФИО"];
    if (userKv.count(L"Должность")) p[F_POS] = userKv[L"Должность"];
    if (userKv.count(L"Телефон")) p[F_PHONE] = userKv[L"Телефон"];
    if (userKv.count(L"Расположение")) p[F_LOC] = userKv[L"Расположение"];

    S deptVal = extractDepartmentFromAdKv(userKv);
    if (!deptVal.empty()) p[F_DEPT] = deptVal;

    statusNote = L" (данные AD заполнены по пользователю: " + userName + L")";
}

// ---------- импорт / экспорт списка компьютеров (txt, csv, xls, xlsx) ----------
// ---------- защита CSV от внедрения формул ----------
// Excel воспринимает ячейку CSV, начинающуюся с «=», «+», «-» или «@», как формулу. Чтобы значение из списка
// (например, ФИО или примечание) не превратилось в формулу при открытии экспорта, перед таким значением
// ставится апостроф: Excel показывает его как обычный текст. Обычные числа (в том числе отрицательные) не меняются.
static bool csvIsPlainNumber(const S& v) {
    size_t i = 0;
    if (i < v.size() && (v[i] == L'+' || v[i] == L'-')) i++;
    size_t digits = 0;
    while (i < v.size() && v[i] >= L'0' && v[i] <= L'9') { i++; digits++; }
    if (i < v.size() && (v[i] == L'.' || v[i] == L',')) {
        i++;
        while (i < v.size() && v[i] >= L'0' && v[i] <= L'9') { i++; digits++; }
    }
    return digits > 0 && i == v.size();
}
static S csvNeutralize(const S& v) {
    if (v.empty()) return v;
    wchar_t c = v[0];
    bool danger = (c == L'=' || c == L'@' || c == L'\t' || c == L'\r');
    if (!danger && (c == L'+' || c == L'-')) danger = !csvIsPlainNumber(v);
    return danger ? L"'" + v : v;
}
// Обратное действие при импорте: убирает апостроф, добавленный экспортом, чтобы значения не искажались при обмене файлами.
static S csvRestore(const S& v) {
    if (v.size() >= 2 && v[0] == L'\'') {
        wchar_t n = v[1];
        if (n == L'=' || n == L'@' || n == L'+' || n == L'-' || n == L'\t' || n == L'\r') return v.substr(1);
    }
    return v;
}

vector<vector<S>> parseCsv(const S& text, wchar_t delim) {
    vector<vector<S>> rows; vector<S> row; S field; bool inq = false;
    auto endRow = [&]() {
        row.push_back(trim(field)); field.clear();
        bool empty = true;
        for (auto& x : row) if (!x.empty()) empty = false;
        if (!empty) rows.push_back(row);
        row.clear();
    };
    for (size_t i = 0; i < text.size(); i++) {
        wchar_t c = text[i];
        if (inq) {
            if (c == L'"') { if (i + 1 < text.size() && text[i + 1] == L'"') { field += L'"'; i++; } else inq = false; }
            else field += c;
        }
        else if (c == L'"' && trim(field).empty()) { inq = true; field.clear(); }
        else if (c == delim) { row.push_back(trim(field)); field.clear(); }
        else if (c == L'\r') {}
        else if (c == L'\n') endRow();
        else field += c;
    }
    if (!field.empty() || !row.empty()) endRow();
    return rows;
}
int headerField(const S& h) {
    S n = normKey(h);
    auto is = [&](initializer_list<const wchar_t*> v) { for (auto x : v) if (n == x) return true; return false; };
    auto pre = [&](initializer_list<const wchar_t*> v) { for (auto x : v) if (n.rfind(x, 0) == 0) return true; return false; };
    if (is({L"имяпк", L"имякомпьютера", L"компьютер", L"пк", L"hostname", L"host", L"computername", L"computer",
            L"name", L"сетевоеимя", L"имяхоста"})) return F_NAME;
    if (is({L"времяработыпк", L"времяработы", L"аптайм", L"uptime"})) return F_UPTIME;
    if (is({L"фио", L"фиосотрудника", L"сотрудник", L"пользователь", L"user", L"fio", L"fullname", L"ответственный",
            L"имяпользователя"})) return F_FIO;
    if (pre({L"подразделение", L"отдел", L"department", L"dept", L"цех"})) return F_DEPT;
    if (pre({L"должность", L"position"})) return F_POS;
    if (pre({L"местоположение", L"кабинет", L"location", L"комната", L"расположение"})) return F_LOC;
    if (pre({L"телефон", L"тел", L"phone"})) return F_PHONE;
    if (pre({L"инв", L"inv"})) return F_INV;
    if (pre({L"серийный", L"serial"})) return F_SERIAL;
    if (pre({L"примечание", L"комментарий", L"заметка", L"note", L"comment"})) return F_NOTE;
    return -1;
}
struct ListImport { int added = 0, updated = 0, skipped = 0; bool header = false; vector<S> touchedNames; S err; };

bool convertExcelToTempCsv(const fs::path& excelPath, fs::path& outCsvPath, S& errMsg) {
    wchar_t tmpDir[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, tmpDir)) { errMsg = L"Не удалось получить временную папку."; return false; }
    outCsvPath = fs::path(tmpDir) / (L"pcbase_imp_" + to_wstring(GetTickCount()) + L".csv");

    S ps = L"$src='" + escapePsSingleQuote(fs::absolute(excelPath).wstring()) + L"'; "
           L"$dst='" + escapePsSingleQuote(outCsvPath.wstring()) + L"'; "
           L"$xl=$null; $wb=$null; "
           L"try { "
           L"  $xl=New-Object -ComObject Excel.Application; $xl.Visible=$false; $xl.DisplayAlerts=$false; "
           L"  $wb=$xl.Workbooks.Open($src, $null, $true); "
           L"  $wb.SaveAs($dst, 6); "
           L"  $wb.Close($false); $xl.Quit(); "
           L"  exit 0 "
           L"} catch { "
           L"  if ($wb) { try { $wb.Close($false) } catch {} } "
           L"  if ($xl) { try { $xl.Quit() } catch {} } "
           L"  Write-Output $_.Exception.Message; exit 1 "
           L"}";
    S out;
    bool ok = runPs(ps, 60000, out);
    error_code ec;
    if (!ok || !fs::exists(outCsvPath, ec)) {
        errMsg = L"Не удалось прочитать файл Excel (убедитесь, что установлен Microsoft Excel): " + clean(out);
        return false;
    }
    return true;
}

// ---------- запись таблицы в .xlsx и .xls без Microsoft Excel ----------
// Файлы собираются напрямую: ZIP+XML для .xlsx и BIFF8 внутри контейнера OLE для .xls.
// Поэтому Excel на компьютере не нужен, а запись не зависит от версии и языка Office.
typedef vector<unsigned char> XBytes;
static void xp16(XBytes& b, unsigned v) { b.push_back((unsigned char)(v & 0xFF)); b.push_back((unsigned char)((v >> 8) & 0xFF)); }
static void xp32(XBytes& b, unsigned v) { xp16(b, v & 0xFFFFu); xp16(b, (v >> 16) & 0xFFFFu); }
static void xpRaw(XBytes& b, const void* p, size_t n) { const unsigned char* c = (const unsigned char*)p; b.insert(b.end(), c, c + n); }
static void xpStr(XBytes& b, const string& s) { xpRaw(b, s.data(), s.size()); }

static unsigned xCrc32(const unsigned char* p, size_t n) {
    static unsigned tbl[256];
    static bool ready = false;
    if (!ready) {
        for (unsigned i = 0; i < 256; i++) {
            unsigned c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            tbl[i] = c;
        }
        ready = true;
    }
    unsigned c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = tbl[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// Текст ячейки: без символов, недопустимых в XML/Excel; переводы строк - только LF.
static S xCellText(const S& s, size_t maxLen) {
    S o;
    o.reserve(min<size_t>(s.size(), maxLen));
    for (wchar_t ch : s) {
        if (ch == L'\r') continue;
        if (ch < 0x20 && ch != L'\t' && ch != L'\n') continue;
        if (ch == 0xFFFE || ch == 0xFFFF) continue;
        o += ch;
        if (o.size() >= maxLen) break;
    }
    return o;
}
static string xXml(const S& s) {
    S o;
    o.reserve(s.size() + 16);
    for (wchar_t ch : s) {
        if (ch == L'&') o += L"&amp;";
        else if (ch == L'<') o += L"&lt;";
        else if (ch == L'>') o += L"&gt;";
        else o += ch;
    }
    return toUtf8(o);
}
static string xColName(int c) {
    string s;
    for (c++; c > 0; c = (c - 1) / 26) s.insert(s.begin(), (char)('A' + (c - 1) % 26));
    return s;
}
static bool xAllDigits(const S& s) {
    if (s.empty() || s.size() > 9) return false;
    for (wchar_t ch : s) if (ch < L'0' || ch > L'9') return false;
    return true;
}
// Ширина столбца в символах: по самой длинной строке содержимого, в разумных пределах.
static vector<int> xColWidths(const vector<vector<S>>& rows, size_t ncols) {
    vector<int> w(ncols, 8);
    for (const auto& r : rows) {
        for (size_t c = 0; c < ncols && c < r.size(); c++) {
            size_t best = 0, cur = 0;
            for (wchar_t ch : r[c]) { if (ch == L'\n') { best = max<size_t>(best, cur); cur = 0; } else cur++; }
            best = max<size_t>(best, cur);
            w[c] = max<int>(w[c], (int)min<size_t>(best + 2, 60));
        }
    }
    return w;
}

// ---------- .xlsx (Office Open XML в ZIP без сжатия) ----------
static bool xZipWrite(const fs::path& dest, const vector<pair<string, string>>& parts, S& err) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    unsigned dosTime = (unsigned)((st.wHour << 11) | (st.wMinute << 5) | (st.wSecond / 2));
    unsigned dosDate = (unsigned)(((max<int>(st.wYear, 1980) - 1980) << 9) | (st.wMonth << 5) | st.wDay);

    XBytes out, cd;
    for (const auto& pt : parts) {
        const string& name = pt.first; const string& data = pt.second;
        unsigned crc = xCrc32((const unsigned char*)data.data(), data.size());
        unsigned off = (unsigned)out.size();
        xp32(out, 0x04034B50u); xp16(out, 20); xp16(out, 0x0800); xp16(out, 0);
        xp16(out, dosTime); xp16(out, dosDate);
        xp32(out, crc); xp32(out, (unsigned)data.size()); xp32(out, (unsigned)data.size());
        xp16(out, (unsigned)name.size()); xp16(out, 0);
        xpStr(out, name); xpStr(out, data);

        xp32(cd, 0x02014B50u); xp16(cd, 20); xp16(cd, 20); xp16(cd, 0x0800); xp16(cd, 0);
        xp16(cd, dosTime); xp16(cd, dosDate);
        xp32(cd, crc); xp32(cd, (unsigned)data.size()); xp32(cd, (unsigned)data.size());
        xp16(cd, (unsigned)name.size()); xp16(cd, 0); xp16(cd, 0); xp16(cd, 0); xp16(cd, 0);
        xp32(cd, 0); xp32(cd, off);
        xpStr(cd, name);
    }
    unsigned cdOff = (unsigned)out.size();
    xpRaw(out, cd.data(), cd.size());
    xp32(out, 0x06054B50u); xp16(out, 0); xp16(out, 0);
    xp16(out, (unsigned)parts.size()); xp16(out, (unsigned)parts.size());
    xp32(out, (unsigned)cd.size()); xp32(out, cdOff); xp16(out, 0);

    ofstream f(dest, ios::binary | ios::trunc);
    if (!f) { err = L"Не удалось создать файл (проверьте путь и права, возможно файл открыт в другой программе)."; return false; }
    f.write((const char*)out.data(), (streamsize)out.size());
    f.close();
    if (!f) { err = L"Не удалось записать файл на диск."; return false; }
    return true;
}

static bool writeXlsx(const fs::path& dest, const vector<vector<S>>& rows, S& err) {
    size_t ncols = 0;
    for (const auto& r : rows) ncols = max<size_t>(ncols, r.size());
    if (rows.empty() || ncols == 0) { err = L"Нет данных для экспорта."; return false; }
    if (ncols > 16384 || rows.size() > 1048576) { err = L"Слишком большая таблица для формата .xlsx."; return false; }

    const string lastCell = xColName((int)ncols - 1) + to_string(rows.size());
    vector<int> widths = xColWidths(rows, ncols);

    string sh;
    sh.reserve(rows.size() * ncols * 40 + 4096);
    sh += "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
          "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">";
    sh += "<dimension ref=\"A1:" + lastCell + "\"/>";
    sh += "<sheetViews><sheetView tabSelected=\"1\" workbookViewId=\"0\">"
          "<pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/>"
          "<selection pane=\"bottomLeft\" activeCell=\"A2\" sqref=\"A2\"/></sheetView></sheetViews>";
    sh += "<sheetFormatPr defaultRowHeight=\"15\"/><cols>";
    for (size_t c = 0; c < ncols; c++)
        sh += "<col min=\"" + to_string(c + 1) + "\" max=\"" + to_string(c + 1) + "\" width=\"" + to_string(widths[c]) + "\" customWidth=\"1\"/>";
    sh += "</cols><sheetData>";
    for (size_t r = 0; r < rows.size(); r++) {
        sh += "<row r=\"" + to_string(r + 1) + "\">";
        for (size_t c = 0; c < ncols && c < rows[r].size(); c++) {
            S v = xCellText(rows[r][c], 32767);
            if (v.empty()) continue;
            string ref = xColName((int)c) + to_string(r + 1);
            if (r > 0 && c == 0 && xAllDigits(v)) {
                sh += "<c r=\"" + ref + "\"><v>" + toUtf8(v) + "</v></c>";
            } else {
                int style = (r == 0) ? 1 : (v.find(L'\n') != S::npos ? 2 : 0);
                sh += "<c r=\"" + ref + "\"" + (style ? " s=\"" + to_string(style) + "\"" : string()) +
                      " t=\"inlineStr\"><is><t xml:space=\"preserve\">" + xXml(v) + "</t></is></c>";
            }
        }
        sh += "</row>";
    }
    sh += "</sheetData><autoFilter ref=\"A1:" + lastCell + "\"/></worksheet>";

    const string xmlHead = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
    vector<pair<string, string>> parts;
    parts.push_back({"[Content_Types].xml", xmlHead +
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
        "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
        "</Types>"});
    parts.push_back({"_rels/.rels", xmlHead +
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
        "</Relationships>"});
    parts.push_back({"xl/workbook.xml", xmlHead +
        "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
        "<bookViews><workbookView xWindow=\"0\" yWindow=\"0\" windowWidth=\"28800\" windowHeight=\"15000\"/></bookViews>"
        "<sheets><sheet name=\"" + toUtf8(L"Компьютеры") + "\" sheetId=\"1\" r:id=\"rId1\"/></sheets>"
        "<definedNames><definedName name=\"_xlnm._FilterDatabase\" localSheetId=\"0\" hidden=\"1\">'" + toUtf8(L"Компьютеры") +
        "'!$A$1:$" + xColName((int)ncols - 1) + "$" + to_string(rows.size()) + "</definedName></definedNames>"
        "</workbook>"});
    parts.push_back({"xl/_rels/workbook.xml.rels", xmlHead +
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
        "</Relationships>"});
    parts.push_back({"xl/styles.xml", xmlHead +
        "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<fonts count=\"2\"><font><sz val=\"11\"/><name val=\"Calibri\"/><family val=\"2\"/></font>"
        "<font><b/><sz val=\"11\"/><name val=\"Calibri\"/><family val=\"2\"/></font></fonts>"
        "<fills count=\"3\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>"
        "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"FFE7E6E6\"/><bgColor indexed=\"64\"/></patternFill></fill></fills>"
        "<borders count=\"2\"><border><left/><right/><top/><bottom/><diagonal/></border>"
        "<border><left/><right/><top/><bottom style=\"thin\"><color auto=\"1\"/></bottom><diagonal/></border></borders>"
        "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
        "<cellXfs count=\"3\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
        "<xf numFmtId=\"0\" fontId=\"1\" fillId=\"2\" borderId=\"1\" xfId=\"0\" applyFont=\"1\" applyFill=\"1\" applyBorder=\"1\"/>"
        "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyAlignment=\"1\"><alignment vertical=\"top\" wrapText=\"1\"/></xf></cellXfs>"
        "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>"
        "</styleSheet>"});
    parts.push_back({"xl/worksheets/sheet1.xml", sh});
    return xZipWrite(dest, parts, err);
}

// ---------- .xls (BIFF8 внутри контейнера OLE) ----------
// Постоянные части книги (шрифты, стили, параметры листа) взяты из эталонного файла,
// который без замечаний открывается в Excel; меняются только данные, ширины и таблица строк.
static const unsigned char XLS_GLOBALS[956] = {
    0x09,0x08,0x10,0x00,0x00,0x06,0x05,0x00,0xBB,0x0D,0xCC,0x07,0x00,0x00,0x00,0x00,
    0x06,0x00,0x00,0x00,0xE1,0x00,0x02,0x00,0xB0,0x04,0xC1,0x00,0x02,0x00,0x00,0x00,
    0xE2,0x00,0x00,0x00,0x5C,0x00,0x70,0x00,0x4E,0x6F,0x6E,0x65,0x20,0x20,0x20,0x20,
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x42,0x00,0x02,0x00,0xB0,0x04,0x61,0x01,
    0x02,0x00,0x00,0x00,0x3D,0x01,0x02,0x00,0x01,0x00,0x9C,0x00,0x02,0x00,0x0E,0x00,
    0x19,0x00,0x02,0x00,0x00,0x00,0x12,0x00,0x02,0x00,0x00,0x00,0x63,0x00,0x02,0x00,
    0x00,0x00,0x13,0x00,0x02,0x00,0x00,0x00,0xAF,0x01,0x02,0x00,0x00,0x00,0xBC,0x01,
    0x02,0x00,0x00,0x00,0x40,0x00,0x02,0x00,0x00,0x00,0x8D,0x00,0x02,0x00,0x00,0x00,
    0x3D,0x00,0x12,0x00,0xE0,0x01,0x5A,0x00,0xCF,0x3F,0x4E,0x2A,0x38,0x00,0x00,0x00,
    0x00,0x00,0x01,0x00,0x58,0x02,0x22,0x00,0x02,0x00,0x00,0x00,0x0E,0x00,0x02,0x00,
    0x01,0x00,0xB7,0x01,0x02,0x00,0x00,0x00,0xDA,0x00,0x02,0x00,0x00,0x00,0x31,0x00,
    0x15,0x00,0xC8,0x00,0x00,0x00,0xFF,0x7F,0x90,0x01,0x00,0x00,0x00,0x00,0x01,0x00,
    0x05,0x00,0x41,0x72,0x69,0x61,0x6C,0x31,0x00,0x15,0x00,0xC8,0x00,0x00,0x00,0xFF,
    0x7F,0x90,0x01,0x00,0x00,0x00,0x00,0x01,0x00,0x05,0x00,0x41,0x72,0x69,0x61,0x6C,
    0x31,0x00,0x15,0x00,0xC8,0x00,0x00,0x00,0xFF,0x7F,0x90,0x01,0x00,0x00,0x00,0x00,
    0x01,0x00,0x05,0x00,0x41,0x72,0x69,0x61,0x6C,0x31,0x00,0x15,0x00,0xC8,0x00,0x00,
    0x00,0xFF,0x7F,0x90,0x01,0x00,0x00,0x00,0x00,0x01,0x00,0x05,0x00,0x41,0x72,0x69,
    0x61,0x6C,0x31,0x00,0x15,0x00,0xC8,0x00,0x00,0x00,0xFF,0x7F,0x90,0x01,0x00,0x00,
    0x00,0x00,0x01,0x00,0x05,0x00,0x41,0x72,0x69,0x61,0x6C,0x31,0x00,0x15,0x00,0xC8,
    0x00,0x00,0x00,0xFF,0x7F,0x90,0x01,0x00,0x00,0x00,0x00,0x01,0x00,0x05,0x00,0x41,
    0x72,0x69,0x61,0x6C,0x31,0x00,0x15,0x00,0xC8,0x00,0x01,0x00,0xFF,0x7F,0xBC,0x02,
    0x00,0x00,0x00,0x00,0x01,0x00,0x05,0x00,0x41,0x72,0x69,0x61,0x6C,0x31,0x00,0x15,
    0x00,0xC8,0x00,0x00,0x00,0xFF,0x7F,0x90,0x01,0x00,0x00,0x00,0x00,0x01,0x00,0x05,
    0x00,0x41,0x72,0x69,0x61,0x6C,0x1E,0x04,0x0C,0x00,0xA4,0x00,0x07,0x00,0x00,0x47,
    0x65,0x6E,0x65,0x72,0x61,0x6C,0xE0,0x00,0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,
    0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,
    0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,
    0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,
    0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,
    0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,
    0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,
    0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,
    0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,
    0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,
    0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,
    0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,
    0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,
    0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,
    0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,
    0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,
    0x14,0x00,0x06,0x00,0xA4,0x00,0xF5,0xFF,0x20,0x00,0x00,0xF4,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,0x14,0x00,0x06,0x00,0xA4,0x00,0x01,0x00,
    0x20,0x00,0x00,0xF8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,
    0x14,0x00,0x07,0x00,0xA4,0x00,0x01,0x00,0x20,0x00,0x00,0xF8,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0xC0,0x20,0xE0,0x00,0x14,0x00,0x08,0x00,0xA4,0x00,0x01,0x00,
    0x20,0x00,0x00,0xF8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x20,0x93,0x02,
    0x04,0x00,0x00,0x80,0x00,0xFF,0x60,0x01,0x02,0x00,0x01,0x00,
};
static const unsigned char XLS_SHEET_HEAD[88] = {
    0x09,0x08,0x10,0x00,0x00,0x06,0x10,0x00,0xBB,0x0D,0xCC,0x07,0x00,0x00,0x00,0x00,
    0x06,0x00,0x00,0x00,0x0D,0x00,0x02,0x00,0x01,0x00,0x0C,0x00,0x02,0x00,0x64,0x00,
    0x0F,0x00,0x02,0x00,0x01,0x00,0x11,0x00,0x02,0x00,0x00,0x00,0x10,0x00,0x08,0x00,
    0xFC,0xA9,0xF1,0xD2,0x4D,0x62,0x50,0x3F,0x5F,0x00,0x02,0x00,0x00,0x00,0x80,0x00,
    0x08,0x00,0x00,0x00,0x00,0x00,0x01,0x00,0x01,0x00,0x25,0x02,0x04,0x00,0x00,0x00,
    0xFF,0x00,0x81,0x00,0x02,0x00,0x01,0x0C,
};
static const unsigned char XLS_SHEET_TAIL[176] = {
    0x2A,0x00,0x02,0x00,0x00,0x00,0x2B,0x00,0x02,0x00,0x00,0x00,0x82,0x00,0x02,0x00,
    0x01,0x00,0x1B,0x00,0x02,0x00,0x00,0x00,0x1A,0x00,0x02,0x00,0x00,0x00,0x14,0x00,
    0x05,0x00,0x02,0x00,0x00,0x26,0x50,0x15,0x00,0x05,0x00,0x02,0x00,0x00,0x26,0x46,
    0x83,0x00,0x02,0x00,0x01,0x00,0x84,0x00,0x02,0x00,0x00,0x00,0x26,0x00,0x08,0x00,
    0x33,0x33,0x33,0x33,0x33,0x33,0xD3,0x3F,0x27,0x00,0x08,0x00,0x33,0x33,0x33,0x33,
    0x33,0x33,0xD3,0x3F,0x28,0x00,0x08,0x00,0x85,0xEB,0x51,0xB8,0x1E,0x85,0xE3,0x3F,
    0x29,0x00,0x08,0x00,0xAE,0x47,0xE1,0x7A,0x14,0xAE,0xD7,0x3F,0xA1,0x00,0x22,0x00,
    0x09,0x00,0x64,0x00,0x01,0x00,0x01,0x00,0x01,0x00,0x83,0x00,0x2C,0x01,0x2C,0x01,
    0x9A,0x99,0x99,0x99,0x99,0x99,0xB9,0x3F,0x9A,0x99,0x99,0x99,0x99,0x99,0xB9,0x3F,
    0x01,0x00,0x12,0x00,0x02,0x00,0x00,0x00,0xDD,0x00,0x02,0x00,0x00,0x00,0x19,0x00,
    0x02,0x00,0x00,0x00,0x63,0x00,0x02,0x00,0x00,0x00,0x13,0x00,0x02,0x00,0x00,0x00,
};

static void xRec(XBytes& b, unsigned id, const XBytes& data) {
    xp16(b, id); xp16(b, (unsigned)data.size()); xpRaw(b, data.data(), data.size());
}
// Строка BIFF8: длина в символах, флаг (0 - 8 бит, 1 - UTF-16), символы.
static void xBiffString(XBytes& b, const S& s, bool shortLen) {
    bool wide = false;
    for (wchar_t ch : s) if (ch > 0xFF) { wide = true; break; }
    if (shortLen) b.push_back((unsigned char)s.size()); else xp16(b, (unsigned)s.size());
    b.push_back(wide ? 1 : 0);
    for (wchar_t ch : s) { if (wide) xp16(b, (unsigned)ch); else b.push_back((unsigned char)ch); }
}

static bool xBuildXlsStream(const vector<vector<S>>& rows, XBytes& stream, S& err) {
    size_t ncols = 0;
    for (const auto& r : rows) ncols = max<size_t>(ncols, r.size());
    if (rows.empty() || ncols == 0) { err = L"Нет данных для экспорта."; return false; }
    if (rows.size() > 65536) { err = L"В формате .xls не больше 65 536 строк. Сохраните в .xlsx."; return false; }
    if (ncols > 256) { err = L"В формате .xls не больше 256 столбцов. Сохраните в .xlsx."; return false; }

    // общая таблица строк (SST)
    map<S, unsigned> sstIdx;
    vector<S> sstList;
    unsigned sstTotal = 0;
    auto sstId = [&](const S& raw) {
        S v = xCellText(raw, 4000);
        sstTotal++;
        auto it = sstIdx.find(v);
        if (it != sstIdx.end()) return it->second;
        unsigned id = (unsigned)sstList.size();
        sstIdx[v] = id; sstList.push_back(v);
        return id;
    };

    // листовая часть: строки и ячейки
    XBytes body;
    for (size_t r = 0; r < rows.size(); r++) {
        XBytes rw;
        xp16(rw, (unsigned)r); xp16(rw, 0); xp16(rw, (unsigned)ncols); xp16(rw, 0x00FF);
        xp16(rw, 0); xp16(rw, 0); xp32(rw, 0x000F0100u);
        xRec(body, 0x0208, rw);
        for (size_t c = 0; c < ncols && c < rows[r].size(); c++) {
            const S& raw = rows[r][c];
            S v = xCellText(raw, 4000);
            if (v.empty()) continue;
            XBytes cell;
            xp16(cell, (unsigned)r); xp16(cell, (unsigned)c);
            if (r > 0 && c == 0 && xAllDigits(v)) {
                xp16(cell, 18);
                double d = (double)wcstol(v.c_str(), nullptr, 10);
                xpRaw(cell, &d, 8);
                xRec(body, 0x0203, cell);
            } else {
                xp16(cell, r == 0 ? 17 : 18);
                xp32(cell, sstId(raw));
                xRec(body, 0x00FD, cell);
            }
        }
    }

    // SST с продолжениями (CONTINUE) на границах строк
    XBytes sst;
    {
        XBytes cur;
        xp32(cur, sstTotal); xp32(cur, (unsigned)sstList.size());
        unsigned recId = 0x00FC;
        for (const S& s : sstList) {
            XBytes e; xBiffString(e, s, false);
            if (cur.size() + e.size() > 8224) { xRec(sst, recId, cur); cur.clear(); recId = 0x003C; }
            xpRaw(cur, e.data(), e.size());
        }
        xRec(sst, recId, cur);
    }

    // лист
    XBytes sheet;
    xpRaw(sheet, XLS_SHEET_HEAD, sizeof XLS_SHEET_HEAD);
    vector<int> widths = xColWidths(rows, ncols);
    for (size_t c = 0; c < ncols; c++) {
        XBytes ci;
        xp16(ci, (unsigned)c); xp16(ci, (unsigned)c); xp16(ci, (unsigned)widths[c] * 256); xp16(ci, 15); xp16(ci, 0); xp16(ci, 0);
        xRec(sheet, 0x007D, ci);
    }
    {
        XBytes dim;
        xp32(dim, 0); xp32(dim, (unsigned)rows.size()); xp16(dim, 0); xp16(dim, (unsigned)ncols); xp16(dim, 0);
        xRec(sheet, 0x0200, dim);
    }
    xpRaw(sheet, XLS_SHEET_TAIL, sizeof XLS_SHEET_TAIL);
    xpRaw(sheet, body.data(), body.size());
    {   // окно: закреплена первая строка
        XBytes w2;
        xp16(w2, 0x02BE); xp16(w2, 0); xp16(w2, 0); xp32(w2, 0x40); xp16(w2, 0); xp16(w2, 0); xp32(w2, 0);
        xRec(sheet, 0x023E, w2);
        XBytes pn;
        xp16(pn, 0); xp16(pn, 1); xp16(pn, 1); xp16(pn, 0); xp16(pn, 2);
        xRec(sheet, 0x0041, pn);
        xRec(sheet, 0x000A, XBytes());
    }

    // имя листа и его смещение
    XBytes bs;
    {
        XBytes nm; xBiffString(nm, L"Компьютеры", true);
        xp32(bs, 0); bs.push_back(0); bs.push_back(0); xpRaw(bs, nm.data(), nm.size());
    }
    size_t bsRecSize = 4 + bs.size();
    unsigned sheetOff = (unsigned)(sizeof XLS_GLOBALS + bsRecSize + sst.size() + 4);
    bs[0] = (unsigned char)(sheetOff & 0xFF); bs[1] = (unsigned char)((sheetOff >> 8) & 0xFF);
    bs[2] = (unsigned char)((sheetOff >> 16) & 0xFF); bs[3] = (unsigned char)((sheetOff >> 24) & 0xFF);

    stream.clear();
    xpRaw(stream, XLS_GLOBALS, sizeof XLS_GLOBALS);
    xRec(stream, 0x0085, bs);
    xpRaw(stream, sst.data(), sst.size());
    xRec(stream, 0x000A, XBytes());
    xpRaw(stream, sheet.data(), sheet.size());
    size_t padded = max<size_t>(4096, (stream.size() + 511) / 512 * 512);
    stream.resize(padded, 0);
    return true;
}

// Контейнер OLE (формат составного файла): заголовок, FAT, DIFAT, каталог, поток «Workbook».
static void xDirEntry(XBytes& b, const wchar_t* name, unsigned type, unsigned child, unsigned startSec, unsigned size) {
    size_t at = b.size();
    size_t n = name ? wcslen(name) : 0;
    for (size_t i = 0; i < n; i++) xp16(b, (unsigned)name[i]);
    b.resize(at + 64, 0);
    xp16(b, name ? (unsigned)((n + 1) * 2) : 0);
    b.push_back((unsigned char)type);
    b.push_back(name ? 1 : 0);
    xp32(b, 0xFFFFFFFFu); xp32(b, 0xFFFFFFFFu); xp32(b, child);
    b.resize(b.size() + 16 + 4 + 8 + 8, 0);
    xp32(b, startSec); xp32(b, size); xp32(b, 0);
}
static XBytes xCfbWrap(const XBytes& stream) {
    const unsigned SEC = 512, ENDC = 0xFFFFFFFEu, FREE = 0xFFFFFFFFu, FATS = 0xFFFFFFFDu, DIFS = 0xFFFFFFFCu;
    unsigned W = (unsigned)((stream.size() + SEC - 1) / SEC);
    unsigned F = 1, D = 0;
    for (;;) {
        unsigned total = F + D + 1 + W;
        unsigned nf = (total + 127) / 128;
        unsigned nd = nf > 109 ? (nf - 109 + 126) / 127 : 0;
        if (nf == F && nd == D) break;
        F = nf; D = nd;
    }
    unsigned dirSec = F + D, firstData = F + D + 1;

    vector<unsigned> fat((size_t)F * 128, FREE);
    for (unsigned i = 0; i < F; i++) fat[i] = FATS;
    for (unsigned i = 0; i < D; i++) fat[F + i] = DIFS;
    fat[dirSec] = ENDC;
    for (unsigned i = 0; i < W; i++) fat[firstData + i] = (i + 1 < W) ? firstData + i + 1 : ENDC;

    XBytes h;
    static const unsigned char sig[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
    xpRaw(h, sig, 8);
    h.resize(24, 0);
    xp16(h, 0x003E); xp16(h, 3); xp16(h, 0xFFFE); xp16(h, 9); xp16(h, 6);
    h.resize(44, 0);
    xp32(h, F); xp32(h, dirSec); xp32(h, 0); xp32(h, 4096);
    xp32(h, ENDC); xp32(h, 0);
    xp32(h, D ? F : ENDC); xp32(h, D);
    for (unsigned i = 0; i < 109; i++) xp32(h, i < F ? i : FREE);

    XBytes out = h;
    for (unsigned v : fat) xp32(out, v);
    for (unsigned d = 0; d < D; d++) {
        for (unsigned k = 0; k < 127; k++) {
            unsigned idx = 109 + d * 127 + k;
            xp32(out, idx < F ? idx : FREE);
        }
        xp32(out, d + 1 < D ? F + d + 1 : ENDC);
    }
    XBytes dir;
    xDirEntry(dir, L"Root Entry", 5, 1, ENDC, 0);
    xDirEntry(dir, L"Workbook", 2, 0xFFFFFFFFu, firstData, (unsigned)stream.size());
    xDirEntry(dir, nullptr, 0, 0xFFFFFFFFu, 0, 0);
    xDirEntry(dir, nullptr, 0, 0xFFFFFFFFu, 0, 0);
    xpRaw(out, dir.data(), dir.size());
    xpRaw(out, stream.data(), stream.size());
    out.resize(512 + (size_t)(F + D + 1 + W) * 512, 0);
    return out;
}

static bool writeXls(const fs::path& dest, const vector<vector<S>>& rows, S& err) {
    XBytes stream;
    if (!xBuildXlsStream(rows, stream, err)) return false;
    XBytes file = xCfbWrap(stream);
    ofstream f(dest, ios::binary | ios::trunc);
    if (!f) { err = L"Не удалось создать файл (проверьте путь и права, возможно файл открыт в другой программе)."; return false; }
    f.write((const char*)file.data(), (streamsize)file.size());
    f.close();
    if (!f) { err = L"Не удалось записать файл на диск."; return false; }
    return true;
}

// Сохранение таблицы в .xlsx или .xls (по расширению). Первая строка - заголовки.
static bool exportTableToExcel(const fs::path& dest, const vector<vector<S>>& rows, S& err) {
    S ext = lower(dest.extension().wstring());
    return ext == L".xls" ? writeXls(dest, rows, err) : writeXlsx(dest, rows, err);
}

ListImport importListFile(const fs::path& path) {
    ListImport res;
    fs::path sourcePath = path;
    fs::path tempCsv;
    S ext = lower(path.extension().wstring());
    if (ext == L".xls" || ext == L".xlsx") {
        if (!convertExcelToTempCsv(path, tempCsv, res.err)) return res;
        sourcePath = tempCsv;
    }

    S text = decode(readFile(sourcePath));
    error_code ec;
    if (!tempCsv.empty()) fs::remove(tempCsv, ec);

    S first;
    { wistringstream ss(text); S l; while (getline(ss, l)) { if (!trim(l).empty()) { first = l; break; } } }
    wchar_t delim = L';';
    size_t best = 0;
    for (wchar_t d : {L';', L'\t', L',', L'|'}) {
        size_t n = (size_t)count(first.begin(), first.end(), d);
        if (n > best) { best = n; delim = d; }
    }
    auto rows = parseCsv(text, delim);
    if (rows.empty()) return res;
    vector<int> map;
    size_t start = 0;
    {
        vector<int> m; bool hasName = false;
        for (auto& c : rows[0]) { int f = headerField(c); m.push_back(f); if (f == F_NAME) hasName = true; }
        if (hasName) { map = m; start = 1; res.header = true; }
    }
    if (!res.header) map = rows[0].size() >= 2 ? vector<int>{F_NAME, F_FIO, F_DEPT, F_INV} : vector<int>{F_NAME};
    set<S> seenNames;
    for (size_t i = start; i < rows.size(); i++) {
        Pc p(NF);
        for (size_t c = 0; c < rows[i].size() && c < map.size(); c++)
            if (map[c] >= 0 && !rows[i][c].empty()) p[map[c]] = (map[c] == F_NOTE) ? cleanNote(csvRestore(rows[i][c])) : clean(csvRestore(rows[i][c]));
        S name = p[F_NAME];
        if (name.empty() || name[0] == L'#') { res.skipped++; continue; }
        S ln = lower(name);
        if (seenNames.insert(ln).second) res.touchedNames.push_back(name);
        int idx = findByName(name);
        if (idx < 0) { db.push_back(p); res.added++; continue; }
        bool changed = false;
        for (int f = 0; f < NF; f++)
            if (f != F_NAME && f != F_IP && !p[f].empty() && db[idx][f] != p[f]) { db[idx][f] = p[f]; changed = true; }
        if (changed) res.updated++; else res.skipped++;
    }
    sortDbByName();
    saveDb();
    return res;
}

// ---------- ping (ICMP, без консольных окон, получение IP по результатам ping) ----------
S ipAddrToString(const in_addr& addr) {
    wchar_t buf[64]{};
    InetNtopW(AF_INET, (void*)&addr, buf, 64);
    return S(buf);
}

bool pingHostWithIp(const S& hostIn, S& resolvedIpOut) {
    resolvedIpOut.clear();
    S host = trim(hostIn);
    while (!host.empty() && host[0] == L'\\') host.erase(0, 1);
    size_t sp = host.find_first_of(L" ,;");
    if (sp != S::npos) host = host.substr(0, sp);
    if (host.empty()) return false;

    ADDRINFOW hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    if (GetAddrInfoW(host.c_str(), nullptr, &hints, &res) != 0 || !res) return false;
    sockaddr_in* sa = (sockaddr_in*)res->ai_addr;
    IPAddr ip = sa->sin_addr.S_un.S_addr;
    S dnsIp = ipAddrToString(sa->sin_addr);
    FreeAddrInfoW(res);

    HANDLE h = IcmpCreateFile();
    if (h == INVALID_HANDLE_VALUE) return false;
    char data[32] = "pcbase";
    BYTE rep[512];
    DWORD n = IcmpSendEcho(h, ip, data, sizeof data, nullptr, rep, sizeof rep, 1000);
    bool ok = false;
    if (n > 0) {
        auto* echo = (ICMP_ECHO_REPLY*)rep;
        if (echo->Status == IP_SUCCESS) {
            ok = true;
            in_addr replyAddr{};
            replyAddr.S_un.S_addr = echo->Address;
            S replyIp = ipAddrToString(replyAddr);
            resolvedIpOut = !replyIp.empty() ? replyIp : dnsIp;
        }
    }
    IcmpCloseHandle(h);
    return ok;
}

S formatUptimeSeconds(long long totalSec) {
    if (totalSec < 0) totalSec = 0;
    long long days = totalSec / 86400;
    long long hrs = (totalSec % 86400) / 3600;
    long long mins = (totalSec % 3600) / 60;
    long long secs = totalSec % 60;
    wchar_t buf[64];
    swprintf(buf, 64, L"%lld дн. %02lld:%02lld:%02lld", days, hrs, mins, secs);
    return buf;
}

bool parseBootDateTime(const S& s, tm& outTm) {
    vector<int> nums;
    size_t i = 0;
    while (i < s.size()) {
        if (iswdigit(s[i])) {
            int val = 0;
            while (i < s.size() && iswdigit(s[i])) { val = val * 10 + (s[i] - L'0'); i++; }
            nums.push_back(val);
        } else i++;
    }
    if (nums.size() < 5) return false;
    int day = 0, mon = 0, year = 0;
    if (nums[0] > 31) { year = nums[0]; mon = nums[1]; day = nums[2]; }
    else if (nums[1] > 12) { mon = nums[0]; day = nums[1]; year = nums[2]; }
    else { day = nums[0]; mon = nums[1]; year = nums[2]; }
    int hour = nums[3], min = nums[4], sec = nums.size() >= 6 ? nums[5] : 0;
    S lo = lower(s);
    if (lo.find(L"pm") != S::npos && hour < 12) hour += 12;
    else if (lo.find(L"am") != S::npos && hour == 12) hour = 0;
    if (year < 1970 || mon < 1 || mon > 12 || day < 1 || day > 31) return false;
    outTm = {};
    outTm.tm_year = year - 1900;
    outTm.tm_mon = mon - 1;
    outTm.tm_mday = day;
    outTm.tm_hour = hour;
    outTm.tm_min = min;
    outTm.tm_sec = sec;
    outTm.tm_isdst = -1;
    return true;
}

static S extractCleanUptime(const S& raw) {
    for (size_t i = 0; i < raw.size(); i++) {
        if (!iswdigit(raw[i])) continue;
        size_t p = i;
        while (p < raw.size() && iswdigit(raw[p])) p++;
        const wchar_t* tag = L" дн. ";
        size_t tagLen = wcslen(tag);
        if (p + tagLen + 8 <= raw.size() && raw.compare(p, tagLen, tag) == 0) {
            size_t tStart = p + tagLen;
            bool okTime = true;
            for (size_t k = 0; k < 8; k++) {
                wchar_t ch = raw[tStart + k];
                if (k == 2 || k == 5) {
                    if (ch != L':') { okTime = false; break; }
                } else {
                    if (!iswdigit(ch)) { okTime = false; break; }
                }
            }
            if (okTime) {
                size_t endPos = tStart + 8;
                if (endPos == raw.size() || !iswalnum(raw[endPos])) {
                    return raw.substr(i, endPos - i);
                }
            }
        }
    }
    return L"";
}

S queryPcUptime(const S& pcName) {
    S host = trim(pcName);
    while (!host.empty() && host[0] == L'\\') host.erase(0, 1);
    if (!validHost(host)) return L"ошибка: неверное имя";

    S psScript = L"$ErrorActionPreference='Stop'; "
                 L"$remotePC='" + escapePsSingleQuote(host) + L"'; "
                 L"$os=Get-CimInstance Win32_OperatingSystem -ComputerName $remotePC; "
                 L"$u=(Get-Date)-$os.LastBootupTime; "
                 L"[Console]::Write(('{0} дн. {1:D2}:{2:D2}:{3:D2}' -f $u.Days,$u.Hours,$u.Minutes,$u.Seconds))";
    S out;
    if (runPs(psScript, 20000, out)) {
        S up = extractCleanUptime(out);
        if (!up.empty()) return up;
    }

    S sysCmd = L"systeminfo.exe /s " + host;
    if (runHiddenCapture(sysCmd, 25000, CP_OEMCP, out)) {
        wistringstream ss(out);
        S line;
        while (getline(ss, line)) {
            S lo = lower(line);
            const wchar_t* keys[] = {L"время загрузки системы:", L"system boot time:"};
            for (const wchar_t* k : keys) {
                size_t pos = lo.find(k);
                if (pos != S::npos) {
                    S val = trim(line.substr(pos + wcslen(k)));
                    tm bootTm{};
                    if (parseBootDateTime(val, bootTm)) {
                        time_t tBoot = mktime(&bootTm);
                        time_t tNow = time(nullptr);
                        if (tBoot != (time_t)-1 && tNow >= tBoot)
                            return formatUptimeSeconds((long long)difftime(tNow, tBoot));
                    }
                    if (!val.empty() && val.find(L'<') == S::npos && val.find(L'#') == S::npos)
                        return L"загружен: " + clean(val);
                }
            }
        }
    }
    return L"нет данных";
}

// ---------- GUI и многопараметровые чекбокс-фильтры ----------
enum { ID_REPORTS = 101, ID_BROWSE_REP, ID_SCRIPT, ID_BROWSE_SCR, ID_RUN_SEL, ID_RUN_ALL, ID_IMPORT,
       ID_PING_SEL, ID_PING_ALL, ID_UPTIME_SEL, ID_AD_LOOKUP, ID_EXPORT, ID_IMPORT_FILE, ID_UPD_SOCKETS, ID_UPD_DRIVES,
       ID_SEARCH, ID_LIST, ID_SAVE, ID_ADD, ID_DEL, ID_INFO, ID_PROG,
       ID_FLT_COL1 = 150, ID_FLT_BTN1, ID_FLT_COL2, ID_FLT_BTN2, ID_FLT_COL3, ID_FLT_BTN3, ID_FLT_RESET,
       ID_EDIT0 = 200 };
const int ID_CONSOLE = 304, ID_FOCUS_SEARCH = 401, ID_SELALL = 402,
          ID_COPY_ROW = 403, ID_COPY_CELL = 404, ID_OPEN_REPORT = 405;

static const int EDF[9] = {F_DEPT, F_FIO, F_POS, F_LOC, F_PHONE, F_INV, F_SERIAL, F_NOTE, F_NAME};
static const wchar_t* EDL[9] = {L"Подразделение, код:", L"Ф.И.О.:", L"Должность:", L"Местоположение:",
                                L"Телефон:", L"Инвентарный №:", L"Серийный №:", L"Примечание:", L"Имя ПК:"};

struct MultiFilterState {
    int colField = -1;
    set<S> checkedValues;
};

HWND hMain, hList, hReports, hScript, hSearch, hInfo, hStatus, hEd[9], lblEd[9];
HWND lblRep, lblScr, lblSearch, grpEdit, grpInfo, chkConsole, hProg;
HWND hFltCol[3], hFltBtn[3], btnFltReset;
HWND btnBrRep, btnBrScr, btnRunSel, btnRunAll, btnImport, btnPingSel, btnPingAll, btnUptimeSel, btnAdLookup, btnExport, btnImportFile, btnUpdSockets, btnUpdDrives, btnSave, btnAdd, btnDel;
HFONT gFont;
bool busy = false, inRefresh = false, sortAsc = true;
int sortCol = 0;
vector<int> view;
int lastCol = 1;

static void refreshList();

MultiFilterState gFilters[3] = {
    {-1, {}},
    {-1, {}},
    {-1, {}}
};

bool chainUptimeAfterPing = false;
bool silentAutoPing = false;
ULONGLONG lastAutoPingTick = 0;
static const ULONGLONG AUTO_PING_INTERVAL_MS = 90ULL * 60ULL * 1000ULL;

struct PingResult { vector<S> names; vector<char> ok; vector<S> ips; };
struct UptimeResult { vector<S> names; vector<S> uptimes; };
struct ReportResult { vector<S> failed; int okCount; };
struct AdResult { vector<Pc> changes; S lastNote; bool pingAfter; };   // changes: имя ПК и только изменённые поля

bool isInQuietNightWindow() {
    time_t now = time(nullptr);
    tm* tmv = localtime(&now);
    if (!tmv) return false;
    return (tmv->tm_hour >= 17) || (tmv->tm_hour < 7);
}

S getText(HWND h) {
    int n = GetWindowTextLengthW(h);
    S s(n + 1, 0);
    GetWindowTextW(h, &s[0], n + 1);
    s.resize(n);
    return s;
}
void setStatus(const S& s) { SetWindowTextW(hStatus, s.c_str()); }
void info(const S& s) { MessageBoxW(hMain, s.c_str(), L"pcbase", MB_ICONINFORMATION); }

HWND mk(const wchar_t* cls, const wchar_t* txt, DWORD style, int id, DWORD ex = 0) {
    HWND h = CreateWindowExW(ex, cls, txt, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hMain,
                             (HMENU)(INT_PTR)id, GetModuleHandleW(0), 0);
    SendMessageW(h, WM_SETFONT, (WPARAM)gFont, TRUE);
    return h;
}
HWND mkBtn(const wchar_t* t, int id) { return mk(L"BUTTON", t, BS_PUSHBUTTON | WS_TABSTOP, id); }
HWND mkEdit(int id, DWORD extra = 0) { return mk(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | extra, id, WS_EX_CLIENTEDGE); }
HWND mkMemoEdit(int id) {
    return mk(L"EDIT", L"", WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL, id, WS_EX_CLIENTEDGE);
}
HWND mkLbl(const wchar_t* t) { return mk(L"STATIC", t, 0, 0); }

void syncCfg() {
    cfg.reports = trim(getText(hReports));
    cfg.script = trim(getText(hScript));
    if (cfg.reports.empty()) cfg.reports = L"report";
    if (cfg.script.empty()) cfg.script = L"report.cmd";
    saveCfg();
}
void setProgress(size_t pos, size_t mx) {
    SendMessageW(hProg, PBM_SETRANGE32, 0, (LPARAM)(mx ? mx : 1));
    SendMessageW(hProg, PBM_SETPOS, (WPARAM)pos, 0);
}
void setBusy(bool b) {
    busy = b;
    for (HWND h : {btnRunSel, btnRunAll, btnImport, btnPingSel, btnPingAll, btnUptimeSel, btnAdLookup, btnExport, btnImportFile, btnUpdSockets, btnUpdDrives, btnAdd, btnDel})
        EnableWindow(h, !b);
    ShowWindow(hProg, b ? SW_SHOW : SW_HIDE);
    if (b) setProgress(0, 1);
}
vector<int> selectedRows() {
    vector<int> v;
    int r = -1;
    while ((r = ListView_GetNextItem(hList, r, LVNI_SELECTED)) >= 0) v.push_back(r);
    return v;
}
vector<int> selectedDb() {
    vector<int> v;
    for (int r : selectedRows())
        if (r >= 0 && r < (int)view.size() && view[r] >= 0 && view[r] < (int)db.size()) v.push_back(view[r]);
    return v;
}
void onSelect() {
    auto sel = selectedRows();
    if (sel.empty()) {
        for (int i = 0; i < 9; i++) SetWindowTextW(hEd[i], L"");
        SetWindowTextW(hInfo, L"");
        return;
    }
    if (view[sel[0]] < 0 || view[sel[0]] >= (int)db.size()) return;
    const Pc& p = db[view[sel[0]]];
    for (int i = 0; i < 9; i++) SetWindowTextW(hEd[i], p[EDF[i]].c_str());
    S t;
    for (int f = 0; f < NF; f++) t += S(LBL[f]) + L": " + p[f] + L"\r\n";
    SetWindowTextW(hInfo, t.c_str());
    if (sel.size() > 1) setStatus(L"Выбрано записей: " + to_wstring(sel.size()));
}

// ---- выпадающий чекбокс-список для фильтрации по выбранному столбцу ----
struct ChecklistPopupCtx {
    int filterIdx = 0;
    int fieldIdx = -1;
    vector<S> allDisplayVals;
    vector<HWND> checks;
    set<S> tempSelected;
    int scrollY = 0;
    int contentH = 0;
    int listAreaTop = 38;
    int listAreaH = 260;
    bool applied = false;
    bool closed = false;
    HWND hwnd = nullptr;
};

static WNDPROC gOrigCheckProc = nullptr;

LRESULT CALLBACK PopupCheckSubclassProc(HWND hc, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEWHEEL) {
        HWND parent = GetParent(hc);
        if (parent) {
            SendMessageW(parent, WM_MOUSEWHEEL, wp, lp);
            return 0;
        }
    }
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) {
        HWND parent = GetParent(hc);
        if (parent) {
            SendMessageW(parent, WM_KEYDOWN, VK_ESCAPE, lp);
            return 0;
        }
    }
    return CallWindowProcW(gOrigCheckProc, hc, msg, wp, lp);
}

static S formatFilterBtnLabel(int idx) {
    int f = gFilters[idx].colField;
    if (f < 0 || f >= NF) return L"Значения: не выбран параметр";
    S colName = LBL[f];
    if (gFilters[idx].checkedValues.empty()) return colName + L": все";
    return colName + L" (" + to_wstring(gFilters[idx].checkedValues.size()) + L")";
}

void updateFilterBtnTexts() {
    for (int i = 0; i < 3; i++) {
        if (hFltBtn[i]) SetWindowTextW(hFltBtn[i], formatFilterBtnLabel(i).c_str());
    }
}

void populateColumnCombo(HWND hCb, int activeField) {
    SendMessageW(hCb, CB_RESETCONTENT, 0, 0);
    SendMessageW(hCb, CB_ADDSTRING, 0, (LPARAM)L"");
    int sel = 0;
    for (int f = 0; f < NF; f++) {
        int idx = (int)SendMessageW(hCb, CB_ADDSTRING, 0, (LPARAM)LBL[f]);
        if (f == activeField) sel = idx;
    }
    SendMessageW(hCb, CB_SETCURSEL, sel, 0);
}

static vector<S> collectDistinctColumnValues(int fieldIdx) {
    set<S> uniqueLower;
    vector<S> vals;
    if (fieldIdx < 0 || fieldIdx >= NF) return vals;

    bool hasEmpty = false;

    if (fieldIdx == F_DISKTYPE) {
        for (const wchar_t* stdType : {L"HDD", L"SSD"}) {
            S lo = lower(stdType);
            if (uniqueLower.insert(lo).second) vals.push_back(stdType);
        }
    }

    for (const auto& p : db) {
        S v = trim(p[fieldIdx]);
        if (v.empty()) {
            hasEmpty = true;
            continue;
        }
        if (fieldIdx == F_DISKTYPE && v.find(L';') != S::npos) {
            for (const auto& part : splitBy(v, L';')) {
                S pt = trim(part);
                if (!pt.empty() && uniqueLower.insert(lower(pt)).second) vals.push_back(pt);
            }
            continue;
        }
        S lo = lower(v);
        if (uniqueLower.insert(lo).second) vals.push_back(v);
    }

    if (fieldIdx != F_DISKTYPE) {
        sort(vals.begin(), vals.end(), [](const S& a, const S& b) { return lower(a) < lower(b); });
    }
    if (hasEmpty) vals.push_back(L"(Пусто)");
    return vals;
}

static bool rowMatchesSingleFilter(const Pc& p, const MultiFilterState& st) {
    if (st.colField < 0 || st.colField >= NF || st.checkedValues.empty()) return true;
    S v = trim(p[st.colField]);
    S key = v.empty() ? L"(пусто)" : lower(v);
    if (st.checkedValues.count(key) > 0) return true;
    if (!v.empty() && v.find(L';') != S::npos) {
        for (const auto& part : splitBy(v, L';')) {
            if (!part.empty() && st.checkedValues.count(lower(part)) > 0) return true;
        }
    }
    return false;
}

static void layoutChecklistItems(ChecklistPopupCtx* ctx) {
    if (!ctx || !ctx->hwnd) return;
    int maxScroll = max<int>(0, ctx->contentH - ctx->listAreaH);
    ctx->scrollY = max<int>(0, min<int>(ctx->scrollY, maxScroll));

    SCROLLINFO si{};
    si.cbSize = sizeof si;
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = max<int>(0, ctx->contentH - 1);
    si.nPage = (UINT)max<int>(1, ctx->listAreaH);
    si.nPos = ctx->scrollY;
    SetScrollInfo(ctx->hwnd, SB_VERT, &si, TRUE);

    for (size_t i = 0; i < ctx->checks.size(); i++) {
        int baseY = ctx->listAreaTop + (int)i * 24 - ctx->scrollY;
        bool vis = (baseY + 22 > ctx->listAreaTop) && (baseY < ctx->listAreaTop + ctx->listAreaH);
        MoveWindow(ctx->checks[i], 10, baseY, 252, 22, TRUE);
        ShowWindow(ctx->checks[i], vis ? SW_SHOW : SW_HIDE);
    }
    InvalidateRect(ctx->hwnd, nullptr, TRUE);
}

LRESULT CALLBACK ChecklistPopupProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    ChecklistPopupCtx* ctx = (ChecklistPopupCtx*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    enum { ID_CHK_BASE = 5000, ID_BTN_ALL = 6001, ID_BTN_CLR = 6002, ID_BTN_OK = 6003 };
    switch (msg) {
    case WM_CREATE: {
        ctx = (ChecklistPopupCtx*)((CREATESTRUCTW*)lp)->lpCreateParams;
        ctx->hwnd = hw;
        SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)ctx);

        RECT crc{};
        GetClientRect(hw, &crc);

        int y = 8;
        HWND bAll = CreateWindowExW(0, L"BUTTON", L"Все", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                  8, y, 68, 24, hw, (HMENU)(INT_PTR)ID_BTN_ALL, GetModuleHandleW(0), 0);
        HWND bClr = CreateWindowExW(0, L"BUTTON", L"Снять", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                  80, y, 72, 24, hw, (HMENU)(INT_PTR)ID_BTN_CLR, GetModuleHandleW(0), 0);
        HWND bOk = CreateWindowExW(0, L"BUTTON", L"Применить", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                 156, y, max<int>(80, crc.right - 164), 24, hw, (HMENU)(INT_PTR)ID_BTN_OK, GetModuleHandleW(0), 0);
        SendMessageW(bAll, WM_SETFONT, (WPARAM)gFont, TRUE);
        SendMessageW(bClr, WM_SETFONT, (WPARAM)gFont, TRUE);
        SendMessageW(bOk, WM_SETFONT, (WPARAM)gFont, TRUE);

        ctx->listAreaTop = 38;
        ctx->listAreaH = max<int>(40, crc.bottom - ctx->listAreaTop - 8);
        ctx->contentH = (int)ctx->allDisplayVals.size() * 24;
        ctx->scrollY = 0;

        ctx->checks.clear();
        for (size_t i = 0; i < ctx->allDisplayVals.size(); i++) {
            const S& disp = ctx->allDisplayVals[i];
            S key = lower(disp);
            HWND hChk = CreateWindowExW(0, L"BUTTON", disp.c_str(),
                                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                      10, ctx->listAreaTop + (int)i * 24, 252, 22, hw,
                                      (HMENU)(INT_PTR)(ID_CHK_BASE + i), GetModuleHandleW(0), 0);
            SendMessageW(hChk, WM_SETFONT, (WPARAM)gFont, TRUE);
            if (ctx->tempSelected.count(key) > 0) SendMessageW(hChk, BM_SETCHECK, BST_CHECKED, 0);
            WNDPROC prev = (WNDPROC)SetWindowLongPtrW(hChk, GWLP_WNDPROC, (LONG_PTR)PopupCheckSubclassProc);
            if (!gOrigCheckProc && prev) gOrigCheckProc = prev;
            ctx->checks.push_back(hChk);
        }
        layoutChecklistItems(ctx);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hw, &ps);
        if (ctx && ctx->allDisplayVals.empty()) {
            RECT rc{12, ctx->listAreaTop + 8, 270, ctx->listAreaTop + 40};
            SelectObject(hdc, gFont);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, GetSysColor(COLOR_GRAYTEXT));
            DrawTextW(hdc, L"Сначала выберите параметр слева", -1, &rc, DT_LEFT | DT_WORDBREAK);
        }
        EndPaint(hw, &ps);
        return 0;
    }
    case WM_VSCROLL: {
        if (!ctx) break;
        int maxScroll = max<int>(0, ctx->contentH - ctx->listAreaH);
        int code = LOWORD(wp);
        int pos = ctx->scrollY;
        if (code == SB_LINEUP) pos -= 24;
        else if (code == SB_LINEDOWN) pos += 24;
        else if (code == SB_PAGEUP) pos -= ctx->listAreaH;
        else if (code == SB_PAGEDOWN) pos += ctx->listAreaH;
        else if (code == SB_THUMBTRACK || code == SB_THUMBPOSITION) pos = HIWORD(wp);
        ctx->scrollY = max<int>(0, min<int>(pos, maxScroll));
        layoutChecklistItems(ctx);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        if (!ctx) break;
        int zDelta = GET_WHEEL_DELTA_WPARAM(wp);
        ctx->scrollY -= (zDelta / WHEEL_DELTA) * 48;
        layoutChecklistItems(ctx);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            if (ctx) ctx->closed = true;
            DestroyWindow(hw);
            return 0;
        }
        break;
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (!ctx) break;
        if (id == ID_BTN_ALL) {
            for (HWND hChk : ctx->checks) SendMessageW(hChk, BM_SETCHECK, BST_CHECKED, 0);
            return 0;
        }
        if (id == ID_BTN_CLR) {
            for (HWND hChk : ctx->checks) SendMessageW(hChk, BM_SETCHECK, BST_UNCHECKED, 0);
            return 0;
        }
        if (id == ID_BTN_OK) {
            set<S> chosen;
            for (size_t i = 0; i < ctx->checks.size() && i < ctx->allDisplayVals.size(); i++) {
                if (SendMessageW(ctx->checks[i], BM_GETCHECK, 0, 0) == BST_CHECKED) {
                    chosen.insert(lower(ctx->allDisplayVals[i]));
                }
            }
            if (!ctx->allDisplayVals.empty() && chosen.size() == ctx->allDisplayVals.size())
                gFilters[ctx->filterIdx].checkedValues.clear();
            else
                gFilters[ctx->filterIdx].checkedValues = std::move(chosen);
            ctx->applied = true;
            ctx->closed = true;
            updateFilterBtnTexts();
            DestroyWindow(hw);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        if (ctx) ctx->closed = true;
        DestroyWindow(hw);
        return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

void openFilterChecklistPopup(int filterIdx) {
    if (filterIdx < 0 || filterIdx >= 3) return;
    int colSel = (int)SendMessageW(hFltCol[filterIdx], CB_GETCURSEL, 0, 0);
    gFilters[filterIdx].colField = (colSel >= 1 && colSel <= NF) ? (colSel - 1) : -1;

    if (gFilters[filterIdx].colField < 0) {
        setStatus(L"Сначала выберите параметр для фильтрации в выпадающем списке слева.");
        return;
    }

    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = ChecklistPopupProc;
        wc.hInstance = GetModuleHandleW(0);
        wc.hCursor = LoadCursor(0, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"PcBaseFilterPopup";
        RegisterClassW(&wc);
        reg = true;
    }

    ChecklistPopupCtx ctx;
    ctx.filterIdx = filterIdx;
    ctx.fieldIdx = gFilters[filterIdx].colField;
    ctx.allDisplayVals = collectDistinctColumnValues(ctx.fieldIdx);
    ctx.tempSelected = gFilters[filterIdx].checkedValues;

    RECT btnRc{};
    GetWindowRect(hFltBtn[filterIdx], &btnRc);
    int w = 295;
    int rows = (int)ctx.allDisplayVals.size();
    int h = min<int>(380, max<int>(100, 48 + rows * 24));

    HWND pop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_CLIENTEDGE,
                             L"PcBaseFilterPopup", L"",
                             WS_POPUP | WS_VISIBLE | WS_VSCROLL | WS_BORDER,
                             btnRc.left, btnRc.bottom + 2, w, h,
                             hMain, nullptr, GetModuleHandleW(0), &ctx);
    SetFocus(pop);

    MSG m;
    while (!ctx.closed && IsWindow(pop) && GetMessageW(&m, 0, 0, 0) > 0) {
        if (m.message == WM_LBUTTONDOWN || m.message == WM_RBUTTONDOWN || m.message == WM_NCLBUTTONDOWN) {
            HWND hitHw = WindowFromPoint(m.pt);
            bool insidePop = (hitHw == pop) || (hitHw != nullptr && IsChild(pop, hitHw));
            if (!insidePop) {
                ctx.closed = true;
                DestroyWindow(pop);
                break;
            }
        }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (IsWindow(pop)) DestroyWindow(pop);
    SetForegroundWindow(hMain);
    if (ctx.applied) refreshList();
}

static void refreshList() {
    S q = lower(trim(getText(hSearch)));
    vector<S> keep;
    for (int r : selectedRows())
        if (r >= 0 && r < (int)view.size() && view[r] >= 0 && view[r] < (int)db.size()) keep.push_back(db[view[r]][F_NAME]);

    int prevTop = ListView_GetTopIndex(hList);
    int prevHPos = GetScrollPos(hList, SB_HORZ);

    view.clear();
    for (size_t i = 0; i < db.size(); i++) {
        bool ok = q.empty();
        for (int f = 0; f < NF && !ok; f++) if (lower(db[i][f]).find(q) != S::npos) ok = true;
        if (!ok) continue;
        if (!rowMatchesSingleFilter(db[i], gFilters[0])) continue;
        if (!rowMatchesSingleFilter(db[i], gFilters[1])) continue;
        if (!rowMatchesSingleFilter(db[i], gFilters[2])) continue;
        view.push_back((int)i);
    }

    if (sortCol == 0) {
        stable_sort(view.begin(), view.end(), [&](int a, int b) {
            return sortAsc ? (a < b) : (a > b);
        });
    } else {
        int f = sortCol - 1;
        if (f >= 0 && f < NF) {
            stable_sort(view.begin(), view.end(), [&](int a, int b) {
                S x = lower(db[a][f]), y = lower(db[b][f]);
                return sortAsc ? x < y : y < x;
            });
        }
    }

    inRefresh = true;
    SendMessageW(hList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(hList);
    for (size_t r = 0; r < view.size(); r++) {
        const Pc& p = db[view[r]];
        S numStr = to_wstring(r + 1);
        LVITEMW it{};
        it.mask = LVIF_TEXT;
        it.iItem = (int)r;
        it.pszText = (LPWSTR)numStr.c_str();
        ListView_InsertItem(hList, &it);
        for (int c = 0; c < NF; c++) ListView_SetItemText(hList, (int)r, c + 1, (LPWSTR)p[c].c_str());
        if (find(keep.begin(), keep.end(), p[F_NAME]) != keep.end())
            ListView_SetItemState(hList, (int)r, LVIS_SELECTED, LVIS_SELECTED);
    }
    SendMessageW(hList, WM_SETREDRAW, TRUE, 0);

    if (!view.empty() && prevTop > 0) {
        int targetTop = min<int>(prevTop, (int)view.size() - 1);
        int curTop = ListView_GetTopIndex(hList);
        RECT itemRc{};
        int dy = 0;
        if (ListView_GetItemRect(hList, 0, &itemRc, LVIR_BOUNDS)) {
            dy = (targetTop - curTop) * (itemRc.bottom - itemRc.top);
        }
        int curHPos = GetScrollPos(hList, SB_HORZ);
        int dx = prevHPos - curHPos;
        if (dx != 0 || dy != 0) ListView_Scroll(hList, dx, dy);
    } else if (prevHPos > 0) {
        int curHPos = GetScrollPos(hList, SB_HORZ);
        if (prevHPos - curHPos != 0) ListView_Scroll(hList, prevHPos - curHPos, 0);
    }

    InvalidateRect(hList, nullptr, TRUE);
    inRefresh = false;
    onSelect();
    setStatus(L"Записей в базе: " + to_wstring(db.size()) + L", показано: " + to_wstring(view.size()));
}

void selectByName(const S& n, bool ensureVisible = false) {
    for (size_t r = 0; r < view.size(); r++) {
        if (lower(db[view[r]][F_NAME]) == lower(n)) {
            inRefresh = true;
            ListView_SetItemState(hList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_SetItemState(hList, (int)r, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            inRefresh = false;
            if (ensureVisible) ListView_EnsureVisible(hList, (int)r, FALSE);
            UpdateWindow(hList);
            onSelect();
            return;
        }
    }
}

void layout(int w, int h) {
    if (!hList) return;
    const int m = 10, btnW = 90;
    int ex = 150, ew = w - ex - btnW - m - 8;
    MoveWindow(lblRep, m, 14, 135, 20, TRUE);
    MoveWindow(hReports, ex, 10, ew, 24, TRUE);
    MoveWindow(btnBrRep, w - m - btnW, 9, btnW, 26, TRUE);
    MoveWindow(lblScr, m, 46, 135, 20, TRUE);
    MoveWindow(hScript, ex, 42, ew, 24, TRUE);
    MoveWindow(btnBrScr, w - m - btnW, 41, btnW, 26, TRUE);

    MoveWindow(btnRunSel, 10, 74, 145, 26, TRUE);
    MoveWindow(btnRunAll, 160, 74, 110, 26, TRUE);
    MoveWindow(btnImport, 275, 74, 115, 26, TRUE);
    MoveWindow(btnPingSel, 395, 74, 105, 26, TRUE);
    MoveWindow(btnPingAll, 505, 74, 80, 26, TRUE);
    MoveWindow(btnUptimeSel, 590, 74, 120, 26, TRUE);
    MoveWindow(btnAdLookup, 715, 74, 155, 26, TRUE);
    MoveWindow(btnImportFile, 875, 74, 160, 26, TRUE);
    MoveWindow(btnExport, 1040, 74, 95, 26, TRUE);
    MoveWindow(btnUpdSockets, 1140, 74, 135, 26, TRUE);
    MoveWindow(btnUpdDrives, 1280, 74, 175, 26, TRUE);

    MoveWindow(lblSearch, m, 108, 45, 20, TRUE);
    MoveWindow(hSearch, 56, 105, 165, 23, TRUE);

    int fx = 228;
    for (int i = 0; i < 3; i++) {
        MoveWindow(hFltCol[i], fx, 105, 132, 220, TRUE);
        MoveWindow(hFltBtn[i], fx + 135, 105, 125, 23, TRUE);
        fx += 265;
    }
    MoveWindow(btnFltReset, fx, 105, 82, 23, TRUE);
    MoveWindow(chkConsole, fx + 88, 106, 155, 22, TRUE);

    int panelH = 214, listY = 134, statusH = 22;
    int listH = h - listY - panelH - statusH - 14;
    if (listH < 80) listH = 80;
    MoveWindow(hList, m, listY, w - 2 * m, listH, TRUE);
    int py = listY + listH + 6;
    MoveWindow(grpEdit, m, py, 780, panelH, TRUE);

    const int edW = 232;                 // одна ширина для полей обеих колонок
    const int lx = 20, ex1 = 168;        // левая колонка: подпись, поле
    const int rx = 420, ex2 = 536;       // правая колонка: подпись, поле
    for (int i = 0; i < 4; i++) {
        int y = py + 22 + i * 28;
        MoveWindow(lblEd[i], lx, y + 3, 145, 20, TRUE);
        MoveWindow(hEd[i], ex1, y, edW, 24, TRUE);
    }
    for (int i = 4; i < 7; i++) {
        int row = i - 4;
        int y = py + 22 + row * 28;
        MoveWindow(lblEd[i], rx, y + 3, 112, 20, TRUE);
        MoveWindow(hEd[i], ex2, y, edW, 24, TRUE);
    }
    int btnY = py + 174;
    int noteY = py + 22 + 3 * 28;
    MoveWindow(lblEd[7], rx, noteY + 3, 112, 20, TRUE);
    MoveWindow(hEd[7], ex2, noteY, edW, (btnY + 28) - noteY, TRUE);

    // «Имя ПК» - в левой колонке, пятой строкой под «Местоположение»
    int nameY = py + 22 + 4 * 28;
    MoveWindow(lblEd[8], lx, nameY + 3, 145, 20, TRUE);
    MoveWindow(hEd[8], ex1, nameY, edW, 24, TRUE);

    MoveWindow(btnSave, 20, btnY, 115, 28, TRUE);
    MoveWindow(btnAdd, 142, btnY, 115, 28, TRUE);
    MoveWindow(btnDel, 264, btnY, 109, 28, TRUE);

    MoveWindow(grpInfo, 800, py, w - 810, panelH, TRUE);
    MoveWindow(hInfo, 810, py + 18, w - 830, panelH - 28, TRUE);
    MoveWindow(hStatus, m, h - statusH - 2, w - 2 * m - 330, statusH, TRUE);
    MoveWindow(hProg, w - m - 320, h - statusH - 2, 320, statusH, TRUE);
}

S browseFolder() {
    BROWSEINFOW bi{};
    bi.hwndOwner = hMain;
    bi.lpszTitle = L"Папка с репортами AIDA64";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return L"";
    wchar_t b[MAX_PATH]; S r;
    if (SHGetPathFromIDListW(pidl, b)) r = b;
    CoTaskMemFree(pidl);
    return r;
}
S browseScript() {
    wchar_t fn[MAX_PATH] = L"";
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = hMain;
    o.lpstrFilter = L"Скрипты (*.cmd;*.bat)\0*.cmd;*.bat\0Все файлы\0*.*\0";
    o.lpstrFile = fn; o.nMaxFile = MAX_PATH;
    o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameW(&o) ? S(fn) : S();
}

void reportWorker(HWND hw, S script, S dir, vector<S> hosts, bool console) {
    auto* res = new ReportResult{{}, 0};
    for (size_t i = 0; i < hosts.size(); i++) {
        PostMessageW(hw, WM_REPORT_PROGRESS, (WPARAM)(i * 6), (LPARAM)(hosts.size() * 6));
        PostMessageW(hw, WM_STATUS, 0, (LPARAM)new S(L"Репорт: " + hosts[i] + L" (" + to_wstring(i + 1) + L" из " + to_wstring(hosts.size()) + L")"));
        if (!validHost(hosts[i])) { res->failed.push_back(hosts[i] + L": недопустимое имя"); continue; }
        S cmd = L"cmd.exe /s /c \"\"" + script + L"\" \"" + hosts[i] + L"\"" + (console ? L"" : L" /q") + L"\"";
        string all;
        int lastStep = 0;
        auto onOut = [&](const string& b) {
            all += b;
            size_t sp = all.rfind("Step ");
            if (sp != string::npos && sp + 5 < all.size() && isdigit((unsigned char)all[sp + 5])) {
                int k = all[sp + 5] - '0';
                if (k != lastStep) { lastStep = k; PostMessageW(hw, WM_REPORT_PROGRESS, (WPARAM)(i * 6 + (k - 1)), (LPARAM)(hosts.size() * 6)); }
            }
        };
        RunRes rr = runScript(cmd, dir, 15 * 60 * 1000, console, onOut);
        S why;
        if (!rr.started) why = L"не удалось запустить скрипт";
        else if (rr.timeout) why = L"таймаут (15 мин)";
        else switch (rr.code) {
            case 0: break;
            case 1: why = L"нет ответа на ping"; break;
            case 2: why = L"нет доступа к \\\\" + hosts[i] + L"\\admin$"; break;
            case 3: why = L"папка AIDA64 не найдена или не задана (путь для x86 в report.cmd)"; break;
            case 4: why = L"не найден PsE.exe"; break;
            case 5: why = L"репорт не появился на ПК"; break;
            case 6: why = L"не удалось скопировать AIDA64: файлы заняты драйвером от прошлого запуска, перезагрузите ПК"; break;
            default: why = L"ошибка, код " + to_wstring(rr.code);
        }
        if (why.empty() && all.find("PING ERROR") != string::npos) why = L"нет ответа на ping";
        if (why.empty() && all.find("SHARE ERROR") != string::npos) why = L"нет доступа к admin$";
        if (why.empty()) res->okCount++;
        else res->failed.push_back(hosts[i] + L": " + why);
    }
    PostMessageW(hw, WM_REPORT_PROGRESS, (WPARAM)(hosts.size() * 6), (LPARAM)(hosts.size() * 6));
    PostMessageW(hw, WM_REPORT_DONE, 0, (LPARAM)res);
}
void pingWorker(HWND hw, vector<S> names) {
    size_t n = names.size();
    auto* out = new PingResult{names, vector<char>(n, 0), vector<S>(n)};
    atomic<size_t> next(0), done(0);
    auto work = [&]() {
        for (;;) {
            size_t k = next++;
            if (k >= n) break;
            S ip;
            bool ok = pingHostWithIp(names[k], ip);
            out->ok[k] = ok ? 1 : 0;
            out->ips[k] = ip;
            PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)(++done), (LPARAM)n);
        }
    };
    vector<thread> th;
    size_t T = min<size_t>(16, max<size_t>(1, n));
    for (size_t i = 0; i < T; i++) th.emplace_back(work);
    for (auto& t : th) t.join();
    PostMessageW(hw, WM_PING_DONE, 0, (LPARAM)out);
}
void uptimeWorker(HWND hw, vector<S> names) {
    size_t n = names.size();
    auto* out = new UptimeResult{names, vector<S>(n)};
    atomic<size_t> next(0), done(0);
    auto work = [&]() {
        for (;;) {
            size_t k = next++;
            if (k >= n) break;
            out->uptimes[k] = queryPcUptime(names[k]);
            PostMessageW(hw, WM_UPTIME_PROGRESS, (WPARAM)(++done), (LPARAM)n);
        }
    };
    vector<thread> th;
    size_t T = min<size_t>(8, max<size_t>(1, n));
    for (size_t i = 0; i < T; i++) th.emplace_back(work);
    for (auto& t : th) t.join();
    PostMessageW(hw, WM_UPTIME_DONE, 0, (LPARAM)out);
}
void socketsUpdateWorker(HWND hw) {
    auto* res = new SocketWebUpdateResult(updateSocketsFromWeb(hw));
    PostMessageW(hw, WM_SOCKETS_DONE, 0, (LPARAM)res);
}
void drvUpdateWorker(HWND hw) {
    auto* res = new DrvUpdateResult(updateDriveDbFromWeb(hw));
    PostMessageW(hw, WM_DRVDB_DONE, 0, (LPARAM)res);
}
// Запросы в AD (до двух запусков PowerShell на ПК) идут в фоне, чтобы окно не зависало.
// В результат попадают только поля, которые изменил AD: правки, сделанные за это время вручную, не затираются.
void adWorker(HWND hw, vector<Pc> pcs, bool pingAfter) {
    auto* res = new AdResult{{}, L"", pingAfter};
    for (size_t i = 0; i < pcs.size(); i++) {
        PostMessageW(hw, WM_REPORT_PROGRESS, (WPARAM)i, (LPARAM)pcs.size());
        PostMessageW(hw, WM_STATUS, 0, (LPARAM)new S(L"Запрос данных из AD: " + pcs[i][F_NAME] + L" (" +
                                                       to_wstring(i + 1) + L" из " + to_wstring(pcs.size()) + L")"));
        Pc after = pcs[i];
        S note;
        enrichPcFromAd(after, note);
        res->lastNote = note;
        Pc diff(NF);
        diff[F_NAME] = pcs[i][F_NAME];
        for (int f = 0; f < NF; f++) if (f != F_NAME && after[f] != pcs[i][f]) diff[f] = after[f];
        res->changes.push_back(diff);
    }
    PostMessageW(hw, WM_AD_DONE, 0, (LPARAM)res);
}

void startReport(const vector<S>& hosts) {
    syncCfg();
    fs::path sp = fs::absolute(fs::path(cfg.script));
    error_code ec;
    if (!fs::exists(sp, ec)) { info(L"Скрипт не найден: " + cfg.script + L"\n\nУкажите путь к report.cmd в верхней строке."); return; }
    if (hosts.empty()) return;
    bool console = SendMessageW(chkConsole, BM_GETCHECK, 0, 0) == BST_CHECKED;
    setBusy(true);
    setStatus(L"Репорт: 0 / " + to_wstring(hosts.size()));
    setProgress(0, hosts.size() * 6);
    thread(reportWorker, hMain, sp.wstring(), sp.parent_path().wstring(), hosts, console).detach();
}
void doReport(bool all) {
    vector<S> hosts;
    if (all) {
        for (auto& p : db) hosts.push_back(p[F_NAME]);
    } else {
        for (int r : selectedRows()) hosts.push_back(db[view[r]][F_NAME]);
    }
    if (hosts.empty()) { info(L"Выберите компьютеры в списке (или добавьте ПК кнопкой «Добавить ПК...»)."); return; }
    startReport(hosts);
}
void doImport() {
    syncCfg();
    importSocketSeedIfPresent();
    reloadSocketCache();
    S msg = importReports();
    refreshList();
    setStatus(msg);
}
void doUpdateSockets() {
    if (busy) return;
    setBusy(true);
    setStatus(L"Обновление базы сокетов sockets.sqlite3 из интернета...");
    setProgress(0, 1);
    thread(socketsUpdateWorker, hMain).detach();
}
void doUpdateDriveDb() {
    if (busy) return;
    setBusy(true);
    setStatus(L"Обновление базы HDD/SSD hddssd.sqlite3 из интернета...");
    setProgress(0, 1);
    thread(drvUpdateWorker, hMain).detach();
}
void startPingWithOptions(const vector<S>& names, bool chainUptime, bool silent) {
    if (names.empty()) return;
    chainUptimeAfterPing = chainUptime;
    silentAutoPing = silent;
    setBusy(true);
    setStatus(L"Ping: 0 / " + to_wstring(names.size()));
    setProgress(0, names.size());
    thread(pingWorker, hMain, names).detach();
}
void startAdLookup(const vector<Pc>& pcs, bool pingAfter) {
    if (pcs.empty()) return;
    setBusy(true);
    setStatus(L"Запрос данных из AD: 0 / " + to_wstring(pcs.size()));
    setProgress(0, pcs.size());
    thread(adWorker, hMain, pcs, pingAfter).detach();
}
void startUptimeForNames(const vector<S>& names) {
    if (names.empty()) return;
    setBusy(true);
    setStatus(L"Время работы ПК: 0 / " + to_wstring(names.size()));
    setProgress(0, names.size());
    thread(uptimeWorker, hMain, names).detach();
}
void doPing(bool all) {
    syncCfg();
    vector<S> names;
    if (all) {
        for (auto& p : db) names.push_back(p[F_NAME]);
    } else {
        for (int r : selectedRows()) names.push_back(db[view[r]][F_NAME]);
    }
    if (names.empty()) { info(all ? L"База пуста." : L"Выберите компьютеры в списке."); return; }
    startPingWithOptions(names, false, false);
}
void doUptime() {
    vector<S> names;
    for (int r : selectedRows()) names.push_back(db[view[r]][F_NAME]);
    if (names.empty()) { info(L"Выберите компьютеры в списке."); return; }
    startUptimeForNames(names);
}
void doAdLookupForSelected() {
    syncCfg();
    auto sel = selectedDb();
    if (sel.empty()) { info(L"Выберите компьютеры в списке."); return; }
    vector<Pc> pcs;
    for (int idx : sel) pcs.push_back(db[idx]);
    startAdLookup(pcs, false);
}
void doSave() {
    auto sel = selectedRows();
    if (sel.empty()) { info(L"Выберите компьютер в списке."); return; }
    int idx = view[sel[0]];
    Pc& p = db[idx];
    S newName = clean(getText(hEd[8]));
    if (newName.empty()) { info(L"Имя ПК не может быть пустым."); return; }
    int dup = findByName(newName);
    if (dup >= 0 && dup != idx) {
        info(L"Компьютер с именем «" + newName + L"» уже существует в базе.");
        return;
    }
    p[F_NAME] = newName;   // в том числе когда изменился только регистр букв
    for (int i = 0; i < 7; i++) p[EDF[i]] = clean(getText(hEd[i]));
    p[F_NOTE] = cleanNote(getText(hEd[7]));
    sortDbByName();
    saveDb();
    refreshList();
    selectByName(newName, false);
    setStatus(L"Сохранено: " + newName);
}

// ---- маленькое модальное окно: ввод имени нового ПК ----
struct InputCtx { S result; bool ok = false; HWND edit = 0; };
LRESULT CALLBACK InputProc(HWND hw, UINT m, WPARAM wp, LPARAM lp) {
    InputCtx* c = (InputCtx*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    switch (m) {
    case WM_CREATE: {
        c = (InputCtx*)((CREATESTRUCTW*)lp)->lpCreateParams;
        SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)c);
        auto mk2 = [&](const wchar_t* cls, const wchar_t* t, DWORD st, int x, int y, int w, int h, int id, DWORD ex = 0) {
            HWND h2 = CreateWindowExW(ex, cls, t, WS_CHILD | WS_VISIBLE | st, x, y, w, h, hw,
                                      (HMENU)(INT_PTR)id, GetModuleHandleW(0), 0);
            SendMessageW(h2, WM_SETFONT, (WPARAM)gFont, TRUE);
            return h2;
        };
        mk2(L"STATIC", L"Имя компьютера (вводится вручную):", 0, 12, 12, 300, 20, 0);
        c->edit = mk2(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 12, 36, 300, 24, 100, WS_EX_CLIENTEDGE);
        mk2(L"BUTTON", L"Добавить", BS_DEFPUSHBUTTON | WS_TABSTOP, 60, 74, 120, 28, IDOK);
        mk2(L"BUTTON", L"Отмена", BS_PUSHBUTTON | WS_TABSTOP, 192, 74, 120, 28, IDCANCEL);
        SetFocus(c->edit);
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wp) != BN_CLICKED) return 0;
        if (LOWORD(wp) == IDOK) { c->result = clean(getText(c->edit)); c->ok = true; DestroyWindow(hw); }
        else if (LOWORD(wp) == IDCANCEL) DestroyWindow(hw);
        return 0;
    case WM_CLOSE:
        DestroyWindow(hw);
        return 0;
    }
    return DefWindowProcW(hw, m, wp, lp);
}
bool askComputerName(S& out) {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = InputProc;
        wc.hInstance = GetModuleHandleW(0);
        wc.hCursor = LoadCursor(0, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"PcBaseInput";
        RegisterClassW(&wc);
        reg = true;
    }
    InputCtx c;
    RECT rc = {0, 0, 324, 114}, mr;
    DWORD st = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRect(&rc, st, FALSE);
    GetWindowRect(hMain, &mr);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    int x = mr.left + ((mr.right - mr.left) - w) / 2, y = mr.top + ((mr.bottom - mr.top) - h) / 2;
    EnableWindow(hMain, FALSE);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"PcBaseInput", L"Добавить компьютер", st | WS_VISIBLE,
                               x, y, w, h, hMain, 0, GetModuleHandleW(0), &c);
    MSG m;
    while (IsWindow(dlg) && GetMessageW(&m, 0, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
    EnableWindow(hMain, TRUE);
    SetForegroundWindow(hMain);
    out = c.result;
    return c.ok;
}
void doAdd() {
    S n;
    if (!askComputerName(n) || n.empty()) return;
    while (!n.empty() && n[0] == L'\\') n.erase(0, 1);
    if (n.empty()) return;

    int ex = findByName(n);
    if (ex >= 0) {
        refreshList();
        selectByName(db[ex][F_NAME], false);
        info(L"Компьютер «" + db[ex][F_NAME] + L"» уже есть в базе.");
        return;
    }

    Pc p(NF);
    p[F_NAME] = n;
    db.push_back(p);
    sortDbByName();
    saveDb();

    refreshList();
    selectByName(n, true);
    startAdLookup({p}, true);   // после AD - ping и время работы
}
bool setClipboard(const S& t) {
    if (!OpenClipboard(hMain)) return false;
    EmptyClipboard();
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * sizeof(wchar_t));
    if (!g) { CloseClipboard(); return false; }
    wchar_t* p = (wchar_t*)GlobalLock(g);
    memcpy(p, t.c_str(), (t.size() + 1) * sizeof(wchar_t));
    GlobalUnlock(g);
    SetClipboardData(CF_UNICODETEXT, g);
    CloseClipboard();
    return true;
}
bool hitCell(POINT screenPt, int& row, int& col) {
    LVHITTESTINFO ht{};
    ht.pt = screenPt;
    ScreenToClient(hList, &ht.pt);
    ListView_SubItemHitTest(hList, &ht);
    row = ht.iItem;
    col = ht.iSubItem;
    return row >= 0;
}
void doCopyRow() {
    S t;
    auto sel = selectedRows();
    for (int r : sel) {
        if (r < 0 || r >= (int)view.size() || view[r] < 0 || view[r] >= (int)db.size()) continue;
        t += to_wstring(r + 1);
        for (int f = 0; f < NF; f++) t += L"\t" + clean(db[view[r]][f]);
        t += L"\r\n";
    }
    if (sel.empty()) return;
    if (setClipboard(t)) setStatus(L"Скопировано строк: " + to_wstring(sel.size()));
}
void doCopyCell() {
    auto sel = selectedRows();
    if (sel.empty()) return;
    S t;
    if (lastCol == 0) {
        for (size_t k = 0; k < sel.size(); k++) t += (k ? L"\r\n" : L"") + to_wstring(sel[k] + 1);
        if (setClipboard(t)) setStatus(L"Скопировано: «№»");
        return;
    }
    int f = (lastCol >= 1 && lastCol <= NF) ? (lastCol - 1) : 0;
    for (size_t k = 0; k < sel.size(); k++) t += (k ? L"\r\n" : L"") + db[view[sel[k]]][f];
    if (setClipboard(t)) setStatus(L"Скопировано: «" + S(LBL[f]) + L"»");
}
void doOpenReport() {
    syncCfg();
    vector<fs::path> files;
    int missing = 0;
    for (int i : selectedDb()) {
        const S& f = db[i][F_FILE];
        if (f.empty()) continue;
        fs::path p = fs::path(cfg.reports) / f;
        error_code ec;
        if (fs::exists(p, ec)) files.push_back(fs::absolute(p)); else missing++;
    }
    if (files.empty()) {
        info(missing ? L"Файл репорта не найден в папке репортов:\n" + cfg.reports
                     : L"У выбранных компьютеров ещё нет репорта. Сначала снимите репорт.");
        return;
    }
    if (files.size() > 5) {
        S q = L"Открыть файлов репортов: " + to_wstring(files.size()) + L"?";
        if (MessageBoxW(hMain, q.c_str(), L"pcbase", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    }
    for (auto& p : files) ShellExecuteW(hMain, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    setStatus(L"Открыто репортов: " + to_wstring(files.size()));
}
void showContextMenu(LPARAM lp) {
    POINT pt{(short)LOWORD(lp), (short)HIWORD(lp)};
    int row = -1, col = -1;
    if (pt.x == -1 && pt.y == -1) {
        int r = ListView_GetNextItem(hList, -1, LVNI_SELECTED);
        RECT rc{};
        if (r >= 0 && ListView_GetItemRect(hList, r, &rc, LVIR_BOUNDS)) { pt.x = rc.left + 20; pt.y = rc.bottom; ClientToScreen(hList, &pt); }
        else GetCursorPos(&pt);
    } else if (hitCell(pt, row, col)) {
        if (col >= 0 && col <= NF) lastCol = col;
        if (!(ListView_GetItemState(hList, row, LVIS_SELECTED) & LVIS_SELECTED)) {
            inRefresh = true;
            ListView_SetItemState(hList, -1, 0, LVIS_SELECTED);
            ListView_SetItemState(hList, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            inRefresh = false;
            onSelect();
        }
    }
    auto sel = selectedDb();
    bool hasFile = false;
    for (int i : sel) if (!db[i][F_FILE].empty()) hasFile = true;
    S colTitle = (lastCol == 0) ? L"№" : S(LBL[(lastCol >= 1 && lastCol <= NF) ? (lastCol - 1) : 0]);
    HMENU mn = CreatePopupMenu();
    UINT dis = sel.empty() ? MF_GRAYED : 0;
    S cellText = L"Скопировать содержимое ячейки «" + colTitle + L"»\tCtrl+C";
    AppendMenuW(mn, MF_STRING | dis, ID_COPY_ROW, L"Скопировать всю строку\tCtrl+Shift+C");
    AppendMenuW(mn, MF_STRING | dis, ID_COPY_CELL, cellText.c_str());
    AppendMenuW(mn, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(mn, MF_STRING | ((sel.empty() || busy) ? MF_GRAYED : 0), ID_PING_SEL, L"Пинг\tCtrl+P");
    AppendMenuW(mn, MF_STRING | ((sel.empty() || busy) ? MF_GRAYED : 0), ID_UPTIME_SEL, L"Время работы ПК");
    AppendMenuW(mn, MF_STRING | ((sel.empty() || busy) ? MF_GRAYED : 0), ID_AD_LOOKUP, L"Запросить данные из AD");
    AppendMenuW(mn, MF_STRING | (hasFile ? 0 : MF_GRAYED), ID_OPEN_REPORT, L"Открыть файл репорта\tCtrl+Enter");
    UINT cmd = (UINT)TrackPopupMenu(mn, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hMain, nullptr);
    DestroyMenu(mn);
    if (cmd) SendMessageW(hMain, WM_COMMAND, MAKEWPARAM(cmd, 0), 0);
}
void doImportFile() {
    wchar_t fn[MAX_PATH] = L"";
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = hMain;
    o.lpstrFilter = L"Excel и списки ПК (*.xlsx;*.xls;*.csv;*.txt)\0*.xlsx;*.xls;*.csv;*.txt\0Excel (*.xlsx;*.xls)\0*.xlsx;*.xls\0CSV и TXT (*.csv;*.txt)\0*.csv;*.txt\0Все файлы\0*.*\0";
    o.lpstrFile = fn; o.nMaxFile = MAX_PATH;
    o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return;
    ListImport r = importListFile(fn);
    if (!r.err.empty()) { info(r.err); return; }
    refreshList();
    S msg = L"Из файла: добавлено " + to_wstring(r.added) + L", обновлено " + to_wstring(r.updated) +
            L", пропущено " + to_wstring(r.skipped) + (r.header ? L" (поля заполнены по заголовкам столбцов)" : L"");
    setStatus(msg);

    if (!r.touchedNames.empty()) {
        startPingWithOptions(r.touchedNames, true, false);
    }
}
void doDel() {
    auto sel = selectedRows();
    if (sel.empty()) { info(L"Выберите компьютеры в списке."); return; }
    S q = L"Удалить записей: " + to_wstring(sel.size()) + L"?";
    if (MessageBoxW(hMain, q.c_str(), L"pcbase", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    set<S> names;
    for (int r : sel)
        if (r >= 0 && r < (int)view.size() && view[r] >= 0 && view[r] < (int)db.size()) names.insert(lower(db[view[r]][F_NAME]));
    inRefresh = true;
    ListView_DeleteAllItems(hList);
    view.clear();
    inRefresh = false;
    db.erase(remove_if(db.begin(), db.end(), [&](const Pc& p) { return names.count(lower(p[F_NAME])) > 0; }), db.end());
    saveDb();
    refreshList();
    setStatus(L"Удалено записей: " + to_wstring(names.size()));
}
// Таблица для экспорта: первая строка - заголовки, дальше ПК в порядке idx (индексы в db).
static vector<vector<S>> buildExportRows(const vector<int>& idx) {
    vector<vector<S>> rows;
    vector<S> head;
    head.push_back(L"№");
    for (int c = 0; c < NF; c++) head.push_back(LBL[c]);
    rows.push_back(head);
    for (size_t r = 0; r < idx.size(); r++) {
        const Pc& p = db[idx[r]];
        vector<S> row;
        row.push_back(to_wstring(r + 1));
        for (int c = 0; c < NF; c++) row.push_back(p[c]);
        rows.push_back(row);
    }
    return rows;
}
// Применены ли сейчас поиск или фильтры по столбцам.
static bool listIsFiltered() {
    if (!trim(getText(hSearch)).empty()) return true;
    for (int i = 0; i < 3; i++)
        if (gFilters[i].colField >= 0 && !gFilters[i].checkedValues.empty()) return true;
    return false;
}
static bool writeCsvFile(const fs::path& dest, const vector<vector<S>>& rows, S& err) {
    S t;
    for (const auto& row : rows) {
        for (size_t c = 0; c < row.size(); c++) {
            if (c) t += L';';
            t += L'"';
            for (wchar_t ch : csvNeutralize(row[c])) { if (ch == L'"') t += L'"'; t += ch; }   // формулы нейтрализуются
            t += L'"';
        }
        t += L"\r\n";
    }
    ofstream f(dest, ios::binary | ios::trunc);
    if (!f) { err = L"Не удалось создать файл (проверьте путь и права, возможно файл открыт в другой программе)."; return false; }
    f << "\xEF\xBB\xBF" << toUtf8(t);
    f.close();
    if (!f) { err = L"Не удалось записать файл на диск."; return false; }
    return true;
}

void doExport() {
    // что выгружать: если применены поиск/фильтры - спросим, всю базу или только показанное
    vector<int> idx;
    bool onlyShown = false;
    if (listIsFiltered()) {
        S msg = L"Сейчас применены поиск или фильтры: показано ПК " + to_wstring(view.size()) +
                L" из " + to_wstring(db.size()) + L".\n\n"
                L"Да — выгрузить только показанные (" + to_wstring(view.size()) + L")\n"
                L"Нет — выгрузить всю базу (" + to_wstring(db.size()) + L")\n"
                L"Отмена — не выгружать";
        int ans = MessageBoxW(hMain, msg.c_str(), L"Экспорт", MB_YESNOCANCEL | MB_ICONQUESTION);
        if (ans == IDCANCEL) return;
        onlyShown = (ans == IDYES);
    }
    if (onlyShown) {
        for (int i : view) if (i >= 0 && i < (int)db.size()) idx.push_back(i);
    } else {
        for (size_t i = 0; i < db.size(); i++) idx.push_back((int)i);
    }
    if (idx.empty()) { info(L"Нет строк для экспорта."); return; }

    wchar_t fn[MAX_PATH] = L"pcbase";
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = hMain;
    o.lpstrFilter = L"Excel (*.xlsx)\0*.xlsx\0Excel 97-2003 (*.xls)\0*.xls\0CSV (*.csv)\0*.csv\0";
    o.lpstrFile = fn; o.nMaxFile = MAX_PATH;
    o.nFilterIndex = 1;
    o.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&o)) return;

    // расширение не набрано - берём по выбранному типу файла
    fs::path dest(fn);
    if (dest.extension().empty()) {
        static const wchar_t* byFilter[] = { L".xlsx", L".xlsx", L".xls", L".csv" };
        dest += byFilter[(o.nFilterIndex >= 1 && o.nFilterIndex <= 3) ? o.nFilterIndex : 1];
    }
    S ext = lower(dest.extension().wstring());

    vector<vector<S>> rows = buildExportRows(idx);
    S err;
    bool excel = (ext == L".xlsx" || ext == L".xls");
    bool ok = excel ? exportTableToExcel(dest, rows, err) : writeCsvFile(dest, rows, err);
    if (!ok) { info(L"Не удалось сохранить файл: " + err); return; }

    setStatus(S(excel ? L"Экспорт в Excel сохранён: " : L"Экспорт сохранён: ") + dest.wstring() +
              L" (ПК: " + to_wstring(idx.size()) + (onlyShown ? L", только отфильтрованные)" : L")"));
}

LRESULT CALLBACK WndProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        hMain = hw;
        NONCLIENTMETRICSW ncm{};
        ncm.cbSize = sizeof ncm;
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
        gFont = CreateFontIndirectW(&ncm.lfMessageFont);
        grpEdit = mk(L"BUTTON", L"Данные, вводимые вручную (включая Имя ПК и Примечание)", BS_GROUPBOX, 0);
        grpInfo = mk(L"BUTTON", L"Все данные выбранного ПК", BS_GROUPBOX, 0);
        lblRep = mkLbl(L"Папка репортов:");
        hReports = mkEdit(ID_REPORTS);
        btnBrRep = mkBtn(L"Обзор...", ID_BROWSE_REP);
        lblScr = mkLbl(L"Скрипт report.cmd:");
        hScript = mkEdit(ID_SCRIPT);
        btnBrScr = mkBtn(L"Обзор...", ID_BROWSE_SCR);
        btnRunSel = mkBtn(L"Репорт для выбранных", ID_RUN_SEL);
        btnRunAll = mkBtn(L"Репорт для всех", ID_RUN_ALL);
        btnImport = mkBtn(L"Импорт репортов", ID_IMPORT);
        btnPingSel = mkBtn(L"Ping выбранных", ID_PING_SEL);
        btnPingAll = mkBtn(L"Ping всех", ID_PING_ALL);
        btnUptimeSel = mkBtn(L"Время работы ПК", ID_UPTIME_SEL);
        btnAdLookup = mkBtn(L"Запросить данные из AD", ID_AD_LOOKUP);
        btnExport = mkBtn(L"Экспорт...", ID_EXPORT);
        btnImportFile = mkBtn(L"Импорт (xlsx/xls/csv/txt)...", ID_IMPORT_FILE);
        btnUpdSockets = mkBtn(L"Обновить сокеты", ID_UPD_SOCKETS);
        btnUpdDrives = mkBtn(L"Обновить базу HDD/SSD", ID_UPD_DRIVES);
        chkConsole = mk(L"BUTTON", L"Репорт в окне консоли", BS_AUTOCHECKBOX | WS_TABSTOP, ID_CONSOLE);
        lblSearch = mkLbl(L"Поиск:");
        hSearch = mkEdit(ID_SEARCH);

        for (int i = 0; i < 3; i++) {
            hFltCol[i] = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_FLT_COL1 + i * 2);
            populateColumnCombo(hFltCol[i], gFilters[i].colField);
            hFltBtn[i] = mkBtn(formatFilterBtnLabel(i).c_str(), ID_FLT_BTN1 + i * 2);
        }
        btnFltReset = mkBtn(L"Сброс", ID_FLT_RESET);

        for (int i = 0; i < 9; i++) {
            lblEd[i] = mkLbl(EDL[i]);
            hEd[i] = (i == 7) ? mkMemoEdit(ID_EDIT0 + i) : mkEdit(ID_EDIT0 + i);
        }
        btnSave = mkBtn(L"Сохранить", ID_SAVE);
        btnAdd = mkBtn(L"Добавить ПК...", ID_ADD);
        btnDel = mkBtn(L"Удалить", ID_DEL);
        hInfo = mk(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, ID_INFO, WS_EX_CLIENTEDGE);
        hStatus = mkLbl(L"");
        hProg = CreateWindowExW(0, PROGRESS_CLASSW, L"", WS_CHILD | PBS_SMOOTH, 0, 0, 10, 10, hw, (HMENU)(INT_PTR)ID_PROG, GetModuleHandleW(0), 0);
        hList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS,
                                0, 0, 10, 10, hw, (HMENU)(INT_PTR)ID_LIST, GetModuleHandleW(0), 0);
        SendMessageW(hList, WM_SETFONT, (WPARAM)gFont, TRUE);
        ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);

        {
            LVCOLUMNW c0{};
            c0.mask = LVCF_TEXT | LVCF_WIDTH;
            c0.pszText = (LPWSTR)L"№";
            c0.cx = 55;
            ListView_InsertColumn(hList, 0, &c0);
        }
        for (int i = 0; i < NF; i++) {
            LVCOLUMNW c{};
            c.mask = LVCF_TEXT | LVCF_WIDTH;
            c.pszText = (LPWSTR)LBL[i];
            c.cx = COLW[i];
            ListView_InsertColumn(hList, i + 1, &c);
        }
        SetWindowTextW(hReports, cfg.reports.c_str());
        SetWindowTextW(hScript, cfg.script.c_str());
        lastAutoPingTick = GetTickCount64();
        SetTimer(hw, ID_TIMER_PERIODIC_PING, 60000, nullptr);
        return 0;
    }
    case WM_TIMER:
        if (wp == ID_TIMER_PERIODIC_PING) {
            if (busy || db.empty() || isInQuietNightWindow()) return 0;
            ULONGLONG nowTick = GetTickCount64();
            if (nowTick - lastAutoPingTick >= AUTO_PING_INTERVAL_MS) {
                lastAutoPingTick = nowTick;
                vector<S> names;
                names.reserve(db.size());
                for (const auto& p : db) names.push_back(p[F_NAME]);
                startPingWithOptions(names, false, true);
            }
        }
        return 0;
    case WM_SIZE:
        layout(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize.x = 1460;
        mm->ptMinTrackSize.y = 640;
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (id == ID_SEARCH) { if (code == EN_CHANGE && !inRefresh) refreshList(); return 0; }
        if (id == ID_FLT_COL1 || id == ID_FLT_COL2 || id == ID_FLT_COL3) {
            if (code == CBN_SELCHANGE) {
                int fIdx = (id - ID_FLT_COL1) / 2;
                int sel = (int)SendMessageW(hFltCol[fIdx], CB_GETCURSEL, 0, 0);
                int newField = (sel >= 1 && sel <= NF) ? (sel - 1) : -1;
                if (gFilters[fIdx].colField != newField) {
                    gFilters[fIdx].colField = newField;
                    gFilters[fIdx].checkedValues.clear();
                    updateFilterBtnTexts();
                    refreshList();
                }
            }
            return 0;
        }
        if (id == ID_FLT_BTN1 || id == ID_FLT_BTN2 || id == ID_FLT_BTN3) {
            if (code == BN_CLICKED) openFilterChecklistPopup((id - ID_FLT_BTN1) / 2);
            return 0;
        }
        if (id == ID_FLT_RESET && code == BN_CLICKED) {
            for (int i = 0; i < 3; i++) {
                gFilters[i].colField = -1;
                gFilters[i].checkedValues.clear();
                SendMessageW(hFltCol[i], CB_SETCURSEL, 0, 0);
            }
            updateFilterBtnTexts();
            refreshList();
            return 0;
        }

        if (code != BN_CLICKED && code != 1) break;
        if (busy && id != ID_BROWSE_REP && id != ID_BROWSE_SCR && id != ID_SAVE && id != IDOK && id != IDCANCEL &&
            id != ID_FOCUS_SEARCH && id != ID_SELALL && id != ID_COPY_ROW && id != ID_COPY_CELL && id != ID_OPEN_REPORT) return 0;
        switch (id) {
        case ID_BROWSE_REP: { S s = browseFolder(); if (!s.empty()) SetWindowTextW(hReports, s.c_str()); break; }
        case ID_BROWSE_SCR: {
            S s = browseScript();
            if (s.empty()) break;
            SetWindowTextW(hScript, s.c_str());
            S rep = trim(getText(hReports));
            if (rep.empty() || rep == L"report" || rep == L"reports")
                SetWindowTextW(hReports, (fs::path(s).parent_path() / L"report").wstring().c_str());
            break;
        }
        case ID_RUN_SEL: doReport(false); break;
        case ID_RUN_ALL: doReport(true); break;
        case ID_IMPORT: doImport(); break;
        case ID_PING_SEL: doPing(false); break;
        case ID_PING_ALL: doPing(true); break;
        case ID_UPTIME_SEL: doUptime(); break;
        case ID_AD_LOOKUP: doAdLookupForSelected(); break;
        case ID_EXPORT: doExport(); break;
        case ID_IMPORT_FILE: doImportFile(); break;
        case ID_UPD_SOCKETS: doUpdateSockets(); break;
        case ID_UPD_DRIVES: doUpdateDriveDb(); break;
        case ID_COPY_CELL: {
            HWND f = GetFocus();
            if (f && f != hList) SendMessageW(f, WM_COPY, 0, 0); else doCopyCell();
            break;
        }
        case ID_COPY_ROW: doCopyRow(); break;
        case ID_OPEN_REPORT: doOpenReport(); break;
        case ID_FOCUS_SEARCH: SetFocus(hSearch); SendMessageW(hSearch, EM_SETSEL, 0, -1); break;
        case ID_SELALL: {
            HWND f = GetFocus();
            if (f == hList) { inRefresh = true; ListView_SetItemState(hList, -1, LVIS_SELECTED, LVIS_SELECTED); inRefresh = false; onSelect(); }
            else if (f) SendMessageW(f, EM_SETSEL, 0, -1);
            break;
        }
        case IDOK: {
            HWND f = GetFocus();
            if (f == hList) { if (!selectedRows().empty()) SetFocus(hEd[1]); }
            else if (f == hSearch) SetFocus(hList);
            else if (f == hEd[7]) {
                if (GetKeyState(VK_CONTROL) < 0) doSave();
            } else {
                for (int i = 0; i < 9; i++) if (i != 7 && f == hEd[i]) { doSave(); break; }
            }
            break;
        }
        case IDCANCEL:
            if (!trim(getText(hSearch)).empty()) SetWindowTextW(hSearch, L"");
            SetFocus(hList);
            break;
        case ID_SAVE: doSave(); break;
        case ID_ADD: doAdd(); break;
        case ID_DEL: doDel(); break;
        }
        return 0;
    }
    case WM_CONTEXTMENU:
        if ((HWND)wp == hList) { showContextMenu(lp); return 0; }
        break;
    case WM_NOTIFY: {
        auto* nm = (NMHDR*)lp;
        if (nm->idFrom != ID_LIST) break;
        if (nm->code == LVN_ITEMCHANGED) {
            auto* lv = (NMLISTVIEW*)lp;
            if (!inRefresh && (lv->uChanged & LVIF_STATE) && ((lv->uNewState ^ lv->uOldState) & LVIS_SELECTED)) onSelect();
        } else if (nm->code == NM_CLICK || nm->code == NM_RCLICK || nm->code == NM_DBLCLK) {
            POINT pt;
            GetCursorPos(&pt);
            int r = -1, c = -1;
            if (hitCell(pt, r, c) && c >= 0 && c <= NF) lastCol = c;
            if (nm->code == NM_DBLCLK && r >= 0) PostMessageW(hw, WM_COMMAND, MAKEWPARAM(ID_OPEN_REPORT, 0), 0);
        } else if (nm->code == LVN_KEYDOWN) {
            WORD vk = ((NMLVKEYDOWN*)lp)->wVKey;
            if (vk == VK_DELETE) PostMessageW(hw, WM_COMMAND, MAKEWPARAM(ID_DEL, 0), 0);
            else if (vk == VK_INSERT) PostMessageW(hw, WM_COMMAND, MAKEWPARAM(ID_ADD, 0), 0);
            else if (vk == VK_RETURN && !selectedRows().empty()) SetFocus(hEd[1]);
        } else if (nm->code == LVN_COLUMNCLICK) {
            int c = ((NMLISTVIEW*)lp)->iSubItem;
            if (c == sortCol) sortAsc = !sortAsc; else { sortCol = c; sortAsc = true; }
            refreshList();
        } else if (nm->code == NM_CUSTOMDRAW) {
            auto* cd = (NMLVCUSTOMDRAW*)lp;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                size_t r = (size_t)cd->nmcd.dwItemSpec;
                if (r < view.size() && view[r] < (int)db.size()) {
                    const S& p = db[view[r]][F_PING];
                    if (p.rfind(L"online", 0) == 0) cd->clrText = RGB(0, 128, 0);
                    else if (p.rfind(L"offline", 0) == 0) cd->clrText = RGB(200, 0, 0);
                }
                return CDRF_NEWFONT;
            }
            return CDRF_DODEFAULT;
        }
        return 0;
    }
    case WM_PING_PROGRESS:
        setProgress((size_t)wp, (size_t)lp);
        setStatus(L"Ping: " + to_wstring((size_t)wp) + L" / " + to_wstring((size_t)lp));
        return 0;
    case WM_PING_DONE: {
        auto* r = (PingResult*)lp;
        int on = 0, off = 0;
        S t = nowStr();
        vector<S> onlineNames;
        for (size_t k = 0; k < r->names.size(); k++) {
            int i = findByName(r->names[k]);
            if (i >= 0) {
                db[i][F_PING] = (r->ok[k] ? L"online " : L"offline ") + t;
                if (r->ok[k] && !r->ips[k].empty()) db[i][F_IP] = r->ips[k];
            }
            if (r->ok[k]) {
                on++;
                onlineNames.push_back(r->names[k]);
            } else {
                off++;
            }
        }
        bool runChain = chainUptimeAfterPing;
        bool wasSilent = silentAutoPing;
        delete r;
        chainUptimeAfterPing = false;
        silentAutoPing = false;

        saveDb();
        setBusy(false);
        refreshList();

        if (runChain) {
            if (!onlineNames.empty()) {
                setStatus(L"Ping завершён (доступно: " + to_wstring(on) + L", недоступно: " + to_wstring(off) +
                          L"). Опрос времени работы только для доступных ПК...");
                startUptimeForNames(onlineNames);
            } else {
                setStatus(L"Ping завершён (доступно: 0, недоступно: " + to_wstring(off) +
                          L"). Время работы не проверялось — ПК не пингуются.");
            }
        } else if (wasSilent) {
            setStatus(L"Авто-ping (1:30): доступно " + to_wstring(on) + L", недоступно " + to_wstring(off) + L" [" + nowStr() + L"]");
        } else {
            setStatus(L"Ping завершён. Доступно: " + to_wstring(on) + L", недоступно: " + to_wstring(off));
        }
        return 0;
    }
    case WM_UPTIME_PROGRESS:
        setProgress((size_t)wp, (size_t)lp);
        setStatus(L"Время работы ПК: " + to_wstring((size_t)wp) + L" / " + to_wstring((size_t)lp));
        return 0;
    case WM_UPTIME_DONE: {
        auto* r = (UptimeResult*)lp;
        for (size_t k = 0; k < r->names.size(); k++) {
            int i = findByName(r->names[k]);
            if (i >= 0) db[i][F_UPTIME] = r->uptimes[k];
        }
        size_t total = r->names.size();
        delete r;
        saveDb();
        setBusy(false);
        refreshList();
        setStatus(L"Ping и время работы ПК обновлены: " + to_wstring(total));
        return 0;
    }
    case WM_AD_DONE: {
        auto* r = (AdResult*)lp;
        vector<S> names;
        for (const Pc& c : r->changes) {
            names.push_back(c[F_NAME]);
            int i = findByName(c[F_NAME]);
            if (i < 0) continue;
            for (int f = 0; f < NF; f++) if (f != F_NAME && !c[f].empty()) db[i][f] = c[f];
        }
        S note = r->lastNote;
        bool pingAfter = r->pingAfter;
        delete r;
        saveDb();
        setBusy(false);
        refreshList();
        if (pingAfter) {
            setStatus(L"Добавлен: " + (names.empty() ? S() : names[0]) + note + L". Проверяется ping...");
            startPingWithOptions(names, true, false);
        } else {
            setStatus(L"Запрос данных из AD выполнен для ПК: " + to_wstring(names.size()) + note);
        }
        return 0;
    }
    case WM_SOCKETS_DONE: {
        auto* r = (SocketWebUpdateResult*)lp;
        reloadSocketCache();
        setBusy(false);
        setStatus(clean(r->summary));
        delete r;
        return 0;
    }
    case WM_DRVDB_DONE: {
        auto* r = (DrvUpdateResult*)lp;
        drvReloadCache();
        int changed = recalcDiskTypesFromDrvDb();
        setBusy(false);
        refreshList();
        S msg = r->summary;
        if (changed > 0) msg += L" Тип диска обновлён у ПК: " + to_wstring(changed) + L".";
        setStatus(clean(msg));
        if (!r->errors.empty()) {
            S t = L"Не все источники базы HDD/SSD удалось загрузить:\n";
            for (auto& e : r->errors) t += L"\n" + e;
            error_code ec;
            t += L"\n\nПодробности в журнале: " + fs::absolute(DRVLOGFILE, ec).wstring();
            info(t);
        }
        delete r;
        return 0;
    }
    case WM_REPORT_PROGRESS:
        setProgress((size_t)wp, (size_t)lp);
        return 0;
    case WM_STATUS: {
        auto* t = (S*)lp;
        setStatus(*t);
        delete t;
        return 0;
    }
    case WM_REPORT_DONE: {
        auto* r = (ReportResult*)lp;
        setBusy(false);
        S msg = importReports();
        refreshList();
        S sum = L"Репорты: успешно " + to_wstring(r->okCount) + L", ошибок " + to_wstring(r->failed.size());
        setStatus(sum + L". " + msg);
        if (!r->failed.empty()) {
            S t = L"Не удалось получить репорт:\n";
            for (auto& f : r->failed) t += L"\n" + f;
            info(t);
        }
        delete r;
        return 0;
    }
    case WM_CLOSE: {
        KillTimer(hw, ID_TIMER_PERIODIC_PING);
        WINDOWPLACEMENT pl{};
        pl.length = sizeof pl;
        if (GetWindowPlacement(hw, &pl)) {
            cfg.winX = pl.rcNormalPosition.left;
            cfg.winY = pl.rcNormalPosition.top;
            cfg.winW = pl.rcNormalPosition.right - pl.rcNormalPosition.left;
            cfg.winH = pl.rcNormalPosition.bottom - pl.rcNormalPosition.top;
            cfg.winMax = pl.showCmd == SW_SHOWMAXIMIZED || (pl.flags & WPF_RESTORETOMAXIMIZED);
        }
        syncCfg();
        DestroyWindow(hw);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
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
        return 0;
    }

    // Две копии над одной базой стёрли бы изменения друг друга: сохранение переписывает всю таблицу.
    // Мьютекс держится открытым до выхода из программы. shortcut: защищает только на одном ПК, не через сетевую папку.
    {
        error_code ec;
        S mtxName = L"pcbase:" + lower(fs::absolute(DBFILE, ec).wstring());
        replace(mtxName.begin(), mtxName.end(), L'\\', L'/');
        if (CreateMutexW(nullptr, FALSE, mtxName.c_str()) && GetLastError() == ERROR_ALREADY_EXISTS) {
            MessageBoxW(0, L"Программа уже запущена с этой базой (pcbase.sqlite3). Используйте открытое окно.",
                        L"pcbase", MB_ICONINFORMATION);
            return 0;
        }
    }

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
        MessageBoxW(0, L"Не удалось открыть базу данных pcbase.sqlite3 рядом с программой.\nПроверьте права на запись в папку.",
                    L"pcbase", MB_ICONERROR);
        if (gsdb) sqlite3_close(gsdb);
        return 1;
    }
    loadDb();
    migrateOldTsv();
    drvReloadCache();   // база HDD/SSD (hddssd.sqlite3): при отсутствии файла создаётся пустая

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(0, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PcBaseWnd";
    wc.hIcon = LoadIcon(0, IDI_APPLICATION);
    RegisterClassW(&wc);

    int x = CW_USEDEFAULT, y = CW_USEDEFAULT, w = 1460, h = 760;
    if (cfg.winW >= 1460 && cfg.winH >= 640) {
        w = cfg.winW; h = cfg.winH;
        RECT rc = {cfg.winX, cfg.winY, cfg.winX + cfg.winW, cfg.winY + cfg.winH};
        if (MonitorFromRect(&rc, MONITOR_DEFAULTTONULL)) { x = cfg.winX; y = cfg.winY; }
    }
    HWND hw = CreateWindowExW(0, wc.lpszClassName, L"База компьютеров (AIDA64)", WS_OVERLAPPEDWINDOW,
                              x, y, w, h, 0, 0, hi, 0);
    ShowWindow(hw, cfg.winMax ? SW_SHOWMAXIMIZED : show);
    refreshList();
    if (drvCacheModels() == 0) setStatus(L"База HDD/SSD пуста: нажмите «Обновить базу HDD/SSD», чтобы загрузить модели из интернета.");

    ACCEL acc[] = {
        {FVIRTKEY | FCONTROL, 'N', ID_ADD},          {FVIRTKEY | FCONTROL, 'F', ID_FOCUS_SEARCH},
        {FVIRTKEY | FCONTROL, 'S', ID_SAVE},         {FVIRTKEY | FCONTROL, 'R', ID_RUN_SEL},
        {FVIRTKEY | FCONTROL, 'P', ID_PING_SEL},     {FVIRTKEY | FCONTROL, 'O', ID_IMPORT_FILE},
        {FVIRTKEY | FCONTROL, 'E', ID_EXPORT},       {FVIRTKEY | FCONTROL, 'A', ID_SELALL},
        {FVIRTKEY | FCONTROL | FSHIFT, 'R', ID_RUN_ALL}, {FVIRTKEY | FCONTROL | FSHIFT, 'P', ID_PING_ALL},
        {FVIRTKEY, VK_F5, ID_IMPORT},
        {FVIRTKEY | FCONTROL, 'C', ID_COPY_CELL},    {FVIRTKEY | FCONTROL | FSHIFT, 'C', ID_COPY_ROW},
        {FVIRTKEY | FCONTROL, VK_RETURN, ID_OPEN_REPORT}};
    HACCEL hAcc = CreateAcceleratorTableW(acc, (int)(sizeof acc / sizeof acc[0]));
    MSG m;
    while (GetMessageW(&m, 0, 0, 0) > 0) {
        if (GetActiveWindow() == hw && TranslateAcceleratorW(hw, hAcc, &m)) continue;
        if (IsDialogMessageW(hw, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (gsdb) sqlite3_close(gsdb);
    sqlite3_close(gdb);
    return 0;
}
