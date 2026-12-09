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
#include <thread>
#include <vector>

using namespace std;
namespace fs = std::filesystem;
typedef wstring S;

enum { F_DEPT, F_FIO, F_POS, F_LOC, F_PHONE, F_INV, F_SERIAL, F_NOTE,   // вводятся вручную
       F_NAME, F_UPTIME, F_CPU, F_SOCKET, F_MB, F_RAMTYPE, F_RAMSIZE, F_RAMFREQ, F_RAMSLOTS,
       F_DISKCNT, F_DISKIF, F_DISKMODEL, F_DISKSIZE, F_GPU, F_VRAM,
       F_MONMODEL, F_MONDIAG, F_MONSN, F_OS, F_OSBUILD,                           // из репорта
       F_IP, F_PING, F_DATE, F_FILE, NF };
static const wchar_t* LBL[NF] = {L"Подразделение, код", L"Ф.И.О.", L"Должность", L"Местоположение",
    L"Телефон", L"Инв. №", L"Серийный №", L"Примечание", L"Имя ПК", L"Время работы ПК", L"Процессор", L"Сокет",
    L"Материнская плата", L"ОЗУ: тип", L"ОЗУ: объём", L"ОЗУ: частота", L"ОЗУ: занято слотов", L"Диски: кол-во",
    L"Диски: подключение", L"Диски: модель", L"Диски: объём", L"Видеокарта: модель", L"Видеокарта: память",
    L"Монитор: модель", L"Монитор: диагональ", L"Монитор: сер. №", L"ОС", L"Версия и сборка ОС",
    L"IP-адрес", L"Последний ping", L"Дата репорта", L"Файл репорта"};
static const int COLW[NF] = {170, 150, 120, 140, 110, 90, 100, 220, 110, 145, 200, 95, 220, 70, 80, 90, 90, 80,
    150, 300, 150, 200, 100, 150, 90, 120, 220, 190, 110, 150, 120, 220};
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
map<S, S> gSocketMap;
vector<pair<S, S>> gSocketList;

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
        if (c == L'\'') r += L"''";
        else r += c;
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
    gSocketMap.clear();
    gSocketList.clear();
    if (!gsdb) return;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(gsdb, "SELECT cpu_norm, socket FROM cpu_sockets ORDER BY length(cpu_norm) DESC", -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            const wchar_t* k = (const wchar_t*)sqlite3_column_text16(st, 0);
            const wchar_t* v = (const wchar_t*)sqlite3_column_text16(st, 1);
            if (k && v && *k && *v) {
                S ks(k), vs(v);
                gSocketMap[ks] = vs;
                gSocketList.emplace_back(ks, vs);
            }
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
    auto it = gSocketMap.find(key);
    if (it != gSocketMap.end()) return it->second;
    for (const auto& kv : gSocketList) {
        if (!kv.first.empty() && key.find(kv.first) != S::npos) return kv.second;
    }
    return L"";
}

// ---------- офлайн-справочник моделей мониторов (monitors.sqlite3) ----------
// Из репорта берётся код модели (например SM1920NR), в основную базу пишется название (Samsung E1920NR) и диагональ.
S normKey(const S& s);
struct MonitorEntry {
    const wchar_t* codes;      // коды модели через «|»: как в репорте и маркетинговые
    const wchar_t* name;       // название для основной базы
    const wchar_t* diag;       // диагональ, дюймы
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
void importMonitorSeedIfPresent() {                // monitors_seed.csv: код[|код2];название;диагональ;год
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
            if (l0 == L"code" || l0 == L"model" || l0 == L"модель" || l0 == L"код") continue;     // строка заголовков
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
    if (ver < MON_DATA_VERSION) {                  // первый запуск или новая версия встроенного списка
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
// Поиск модели: точное совпадение кода, иначе код (не короче 5 знаков) как часть строки: «Samsung SyncMaster E1920NR (Digital)»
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
static const char* COLN[NF] = {"dept", "fio", "pos", "loc", "phone", "inv", "serial", "note", "name", "uptime", "cpu",
    "socket", "mb", "ramtype", "ramsize", "ramfreq", "ramslots", "diskcnt", "diskif", "diskmodel", "disksize", "gpu",
    "vram", "monmodel", "mondiag", "monsn", "os", "osbuild", "ip", "ping", "date", "file"};

bool dbExec(const char* sql) {
    char* err = nullptr;
    int rc = sqlite3_exec(gdb, sql, 0, 0, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}
// Данные о пользователях (подразделение и код, Ф.И.О., должность, местоположение, телефон) хранятся в отдельной
// базе users.sqlite3, остальное - в pcbase.sqlite3. Базы подключены к одному соединению: читаются одним запросом (JOIN),
// а записываются одной транзакцией, поэтому всегда согласованы между собой.
static bool isUserField(int f) { return f == F_DEPT || f == F_FIO || f == F_POS || f == F_LOC || f == F_PHONE; }
static const int USERF[5] = {F_DEPT, F_FIO, F_POS, F_LOC, F_PHONE};

bool openDb() {
    error_code ec;
    if (!fs::exists(DBFILE, ec) && fs::exists(L"pcbase.db", ec))
        fs::rename(L"pcbase.db", DBFILE, ec);
    if (sqlite3_open16(DBFILE, &gdb) != SQLITE_OK) return false;
    sqlite3_busy_timeout(gdb, 3000);
    {   // подключаем базу пользователей как «u»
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

    // перенос пользовательских столбцов из старой основной базы в users.sqlite3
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
            if (ok)                                           // столбцы убираем только после успешного переноса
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
    if (!dbExec("BEGIN IMMEDIATE")) return false;          // одна транзакция на обе базы
    bool ok = dbExec("DELETE FROM pc") && dbExec("DELETE FROM u.pc_user");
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
    dbExec(ok ? "COMMIT" : "ROLLBACK");
    return ok;
}

// ---- перенос старой текстовой базы pcbase.tsv (форматы v1, v2, v3) ----
void loadTsv(const fs::path& path, vector<Pc>& out) {
    wistringstream ss(decode(readFile(path))); S l;
    bool first = true;
    int ver = 1;
    while (getline(ss, l)) {
        if (!l.empty() && l.back() == L'\r') l.pop_back();
        if (first) {
            first = false;
            if (l == L"#pcbase v3") { ver = 3; continue; }
            if (l == L"#pcbase v2") { ver = 2; continue; }
        }
        if (l.empty()) continue;
        Pc p; size_t a = 0;
        while (true) {
            size_t b = l.find(L'\t', a);
            p.push_back(l.substr(a, b == S::npos ? S::npos : b - a));
            if (b == S::npos) break;
            a = b + 1;
        }
        auto fromPrevFormat = [&](const Pc& q) {
            Pc n(NF);
            for (int k = 0; k < (int)q.size(); k++) {
                int dst = k;
                if (dst >= F_NOTE) dst++;
                if (dst >= F_UPTIME) dst++;
                if (dst >= F_OSBUILD) dst++;
                if (dst < NF) n[dst] = q[k];
            }
            return n;
        };
        if (ver == 3) { p.resize(NF - 3); out.push_back(fromPrevFormat(p)); continue; }
        if (ver == 2) {
            p.resize(NF - 4);
            Pc q(NF - 3);
            const int oldRamFreq = F_RAMFREQ - 2;
            for (int k = 0; k < NF - 4; k++) q[k <= oldRamFreq ? k : k + 1] = p[k];
            out.push_back(fromPrevFormat(q));
            continue;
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

Pc parseReport(const fs::path& path) {
    Pc r(NF);
    wistringstream ss(decode(readFile(path))); S line;
    S sect, sub;
    int ramSlots = 0;
    struct Dk { S model, size, iface; };
    vector<Dk> disks;
    vector<S> gpuM, gpuV, aspiNvme, ddrFound;
    vector<Mon> mons;
    map<S, S> ataType;
    S ataModel, osFull, osAlt;
    bool ataGot = false;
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
            ataModel.clear(); ataGot = false;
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
        size_t g = l2.find(L'\t'), g2 = l2.find(L"  ");
        if (g == S::npos || (g2 != S::npos && g2 < g)) g = g2;
        if (g == S::npos) continue;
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
                S size, iface;
                for (auto& part : splitBy(d, L',')) {
                    if (size.empty() && (has(part, L"ГБ") || has(part, L"ТБ") || has(part, L"МБ") || has(part, L"GB") || has(part, L"TB"))) size = part;
                    else if (has(part, L"sata") || has(part, L"pci") || has(part, L"nvme") || has(part, L"usb") ||
                             has(part, L"scsi") || has(part, L"sas") || has(part, L"ide")) iface = diskIface(part);
                }
                disks.push_back({n, size, iface});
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
            if (K(L"Тип устройства") && !ataModel.empty() && !ataGot) { ataType[ataModel] = ataIface(val); ataGot = true; }
        }
    }
    vector<S> mm, md, ms, dm, ds, di;
    for (auto& m : mons) {
        MonInfo mi;
        bool found = lookupMonitor(m.model, mi) || lookupMonitor(m.name, mi);          // код модели из репорта -> название из справочника
        if (found) {
            mm.push_back(mi.name);
            md.push_back(mi.diag.empty() ? m.diag : mi.diag + L"\"");
        } else {
            mm.push_back(m.model.empty() ? m.name : m.model);
            md.push_back(m.diag);
        }
        ms.push_back(m.sn);
    }
    for (auto& d : disks) { dm.push_back(d.model); ds.push_back(d.size); di.push_back(resolveIface(d.iface, d.model, ataType, aspiNvme)); }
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
    r[F_MONMODEL] = joinList(mm);
    r[F_MONDIAG] = joinList(md);
    r[F_MONSN] = joinList(ms);
    r[F_FILE] = path.filename().wstring();
    r[F_DATE] = fileDate(path);
    return r;
}

// ---- сопоставление файла репорта report_<ИМЯ ПК>_<ГГГГ-ММ-ДД>_<ЧЧ-ММ-СС>.txt с компьютером из столбца «Имя ПК» ----
// Имя ПК может содержать «_» и «-» (D421_216_5, cikt-kmf), поэтому от имени файла отрезается только суффикс с датой и временем.
static bool digitsAt(const S& s, size_t a, size_t n) {
    if (a + n > s.size()) return false;
    for (size_t k = a; k < a + n; k++) if (!iswdigit(s[k])) return false;
    return true;
}
static bool hasDateTimeSuffix(const S& s) {          // ..._2026-12-03_11-27-13 (20 символов)
    if (s.size() < 21) return false;
    size_t p = s.size() - 20;
    return s[p] == L'_' && digitsAt(s, p + 1, 4) && s[p + 5] == L'-' && digitsAt(s, p + 6, 2) && s[p + 8] == L'-' &&
           digitsAt(s, p + 9, 2) && s[p + 11] == L'_' && digitsAt(s, p + 12, 2) && s[p + 14] == L'-' &&
           digitsAt(s, p + 15, 2) && s[p + 17] == L'-' && digitsAt(s, p + 18, 2);
}
// Варианты имени ПК из имени файла (первым - самый вероятный)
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
    if (hasDateTimeSuffix(s)) add(s.substr(0, s.size() - 20));         // стандартное имя файла: report_ИМЯ_дата_время
    // запасные варианты для нестандартных имён: весь остаток и остаток без одного/двух хвостовых блоков из цифр и «-»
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
static S shortHostName(const S& n) {                 // "evgen.kamaz.local" -> "evgen"
    S t = lower(trim(n));
    size_t d = t.find(L'.');
    return d == S::npos ? t : t.substr(0, d);
}

int matchExistingPcForReport(const fs::path& filePath, const Pc& parsed) {
    auto cands = pcNameCandidatesFromStem(filePath.stem().wstring());
    S inReport = trim(parsed[F_NAME]);                                 // «Имя компьютера» из самого репорта - запасной вариант
    if (!inReport.empty() && find(cands.begin(), cands.end(), inReport) == cands.end()) cands.push_back(inReport);

    // 1) точное совпадение (регистр не важен)
    for (auto& c : cands) { int idx = findByName(c); if (idx >= 0) return idx; }

    // 2) без учёта регистра и знаков «_», «-», «.», пробелов (D421_216_5 = d421-216-5), если запись одна
    for (auto& c : cands) {
        S k = normKey(c);
        if (k.empty()) continue;
        int hit = -1, cnt = 0;
        for (size_t i = 0; i < db.size(); i++) if (normKey(db[i][F_NAME]) == k) { hit = (int)i; cnt++; }
        if (cnt == 1) return hit;
    }

    // 3) короткое и полное имя (evgen и evgen.kamaz.local), если запись одна
    for (auto& c : cands) {
        S sc = shortHostName(c);
        if (sc.empty()) continue;
        int hit = -1, cnt = 0;
        for (size_t i = 0; i < db.size(); i++) {
            S dn = trim(db[i][F_NAME]);
            if (dn.find(L'.') == S::npos && c.find(L'.') == S::npos) continue;       // без точек это уже проверено выше
            if (shortHostName(dn) == sc) { hit = (int)i; cnt++; }
        }
        if (cnt == 1) return hit;
    }

    // 4) файл, уже связанный с записью при прошлом импорте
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
    for (auto& e : fs::directory_iterator(cfg.reports, ec)) {
        if (!e.is_regular_file()) continue;
        if (lower(e.path().extension().wstring()) != L".txt") continue;
        files++;
        Pc p = parseReport(e.path());
        int i = matchExistingPcForReport(e.path(), p);
        if (i < 0) { skippedNoPc++; if (unmatched.size() < 3) unmatched.push_back(extractPcNameFromReportStem(e.path().stem().wstring())); continue; }
        if (!db[i][F_DATE].empty() && p[F_DATE] < db[i][F_DATE]) continue;
        for (int f = F_DEPT; f < NF; f++) {
            if (f == F_NAME || f == F_NOTE || f == F_PING || f == F_UPTIME) continue;
            if (!p[f].empty()) db[i][f] = p[f];
        }
        upd++;
    }
    sortDbByName();
    saveDb();
    S msg = L"Импорт: файлов " + to_wstring(files) + L", обновлено " + to_wstring(upd) +
            L", без ПК в базе " + to_wstring(skippedNoPc);
    if (!unmatched.empty()) {                                  // какие имена из файлов не нашлись в столбце «Имя ПК»
        msg += L" (";
        for (size_t k = 0; k < unmatched.size(); k++) msg += (k ? L", " : L"") + unmatched[k];
        if (skippedNoPc > (int)unmatched.size()) msg += L", ...";
        msg += L")";
    }
    return msg;
}

// ---------- скрытый запуск консольной утилиты и захват вывода ----------
bool validHost(const S& h) {
    if (h.empty()) return false;
    for (wchar_t c : h) if (!(iswalnum(c) || c == L'.' || c == L'-' || c == L'_')) return false;
    return true;
}

bool runHiddenCapture(const S& cmdline, DWORD timeoutMs, UINT outCp, S& outText) {
    outText.clear();
    HANDLE rd = 0, wr = 0, nul = 0;
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, 0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul; si.hStdOutput = wr; si.hStdError = wr;
    PROCESS_INFORMATION pi{};
    vector<wchar_t> c(cmdline.begin(), cmdline.end());
    c.push_back(0);
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jl{};
    jl.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jl, sizeof jl);
    BOOL ok = CreateProcessW(nullptr, c.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    string raw;
    DWORD exitCode = 1;
    if (ok) {
        AssignProcessToJobObject(job, pi.hProcess);
        ResumeThread(pi.hThread);
        auto drain = [&]() {
            DWORD av = 0;
            char buf[2048];
            while (PeekNamedPipe(rd, 0, 0, 0, &av, 0) && av > 0) {
                DWORD n = 0;
                if (!ReadFile(rd, buf, min<DWORD>(av, sizeof buf), &n, 0) || !n) break;
                raw.append(buf, n);
            }
        };
        DWORD t0 = GetTickCount();
        for (;;) {
            drain();
            if (WaitForSingleObject(pi.hProcess, 80) == WAIT_OBJECT_0) break;
            if (GetTickCount() - t0 > timeoutMs) { TerminateJobObject(job, 1); break; }
        }
        drain();
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    CloseHandle(job);
    CloseHandle(rd);
    if (nul) CloseHandle(nul);
    if (!raw.empty()) {
        int n = MultiByteToWideChar(outCp, 0, raw.data(), (int)raw.size(), 0, 0);
        if (n > 0) {
            outText.resize(n);
            MultiByteToWideChar(outCp, 0, raw.data(), (int)raw.size(), &outText[0], n);
        }
    }
    return ok && exitCode == 0;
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

// ---- проверки по данным пользователя из AD ----
static bool kvYes(const S& v) { S l = lower(trim(v)); return l == L"да" || l == L"true" || l == L"1" || l == L"yes" || l == L"истина"; }
static bool kvNo(const S& v) { S l = lower(trim(v)); return l == L"нет" || l == L"false" || l == L"0" || l == L"no" || l == L"ложь"; }
static S kvFirst(const map<S, S>& kv, initializer_list<const wchar_t*> keys) {
    for (auto k : keys) { auto it = kv.find(k); if (it != kv.end() && !trim(it->second).empty()) return trim(it->second); }
    return L"";
}
// отключённая учётная запись: «Отключена = Да» или «Включена = Нет»
static bool adUserDisabled(const map<S, S>& kv) {
    for (auto k : {L"Отключена", L"Отключён", L"Отключен", L"Отключено", L"Disabled"}) {
        auto it = kv.find(k);
        if (it != kv.end() && kvYes(it->second)) return true;
    }
    for (auto k : {L"Включена", L"Включён", L"Включен", L"Включено", L"Enabled"}) {
        auto it = kv.find(k);
        if (it != kv.end() && kvNo(it->second)) return true;
    }
    return false;
}
// имя компьютера (или список имён), прописанное у пользователя
static S adUserComputers(const map<S, S>& kv) {
    return kvFirst(kv, {L"Имя компьютера", L"Компьютер", L"Имя ПК", L"Компьютеры", L"Рабочая станция", L"Рабочие станции", L"Computer", L"Workstation"});
}
static bool adSameComputer(const S& list, const S& comp) {
    S sc = shortHostName(comp);
    if (sc.empty()) return false;
    S cur;
    auto flush = [&]() { bool eq = !trim(cur).empty() && shortHostName(cur) == sc; cur.clear(); return eq; };
    for (wchar_t c : list) {
        if (c == L',' || c == L';' || c == L' ' || c == L'\n' || c == L'\r' || c == L'\t') { if (flush()) return true; }
        else cur += c;
    }
    return flush();
}

// Алгоритм:
//  1) по имени ПК берём из AD логин пользователя (поле «Имя пользователя» компьютера);
//  2) по логину находим пользователя; отключённые учётные записи игнорируются;
//  3) из данных пользователя берём имя компьютера: если совпадает с исходным - вносим данные в базу;
//  4) если не совпадает (или пользователя нет) - ищем пользователя (не отключённого), у которого прописано исходное имя ПК.
void enrichPcFromAd(Pc& p, S& statusNote) {
    fs::path scriptPath = resolveAdScriptPath();
    error_code ec;
    if (!fs::exists(scriptPath, ec)) {
        statusNote = L" (скрипт AD не найден: " + scriptPath.filename().wstring() + L")";
        return;
    }
    S cleanComp = trim(p[F_NAME]);
    while (!cleanComp.empty() && cleanComp[0] == L'\\') cleanComp.erase(0, 1);
    if (cleanComp.empty()) return;

    // вызов скрипта AD: -1 - ошибка запуска, 0 - пустой ответ, 1 - есть данные
    auto callAd = [&](const wchar_t* mode, const S& query, const wchar_t* endMarker, map<S, S>& out) -> int {
        S ps = L"[Console]::OutputEncoding=[System.Text.Encoding]::UTF8; & '" + escapePsSingleQuote(scriptPath.wstring()) +
               L"' -Mode " + mode + L" -Query '" + escapePsSingleQuote(query) + L"' -AsKeyValue";
        S cmd = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"" + ps + L"\"";
        S outTxt;
        if (!runHiddenCapture(cmd, 25000, CP_UTF8, outTxt)) return -1;
        out = parseAdKeyValueOutput(outTxt, endMarker);
        return out.empty() ? 0 : 1;
    };

    map<S, S> compKv;
    int rc = callAd(L"Computer", L"\\\\" + cleanComp, L"---COMP_END---", compKv);
    if (rc < 0) { statusNote = L" (ошибка вызова скрипта AD при поиске ПК)"; return; }
    if (rc == 0) { statusNote = L" (ПК не найден в AD)"; return; }
    if (p[F_IP].empty() && compKv.count(L"IPv4 адрес")) p[F_IP] = compKv[L"IPv4 адрес"];
    if (p[F_OS].empty() && compKv.count(L"ОС")) p[F_OS] = compKv[L"ОС"];

    S userName = compKv.count(L"Имя пользователя") ? trim(compKv[L"Имя пользователя"]) : L"";
    map<S, S> chosen;
    S chosenName, notes;
    bool legacy = false;                 // у найденного пользователя в AD не указан компьютер: запасной вариант
    map<S, S> legacyKv;

    // 1-3) пользователь из записи ПК
    if (!userName.empty()) {
        map<S, S> kv;
        int ru = callAd(L"User", userName, L"---USER_END---", kv);
        if (ru < 0) { statusNote = L" (ошибка вызова скрипта AD при поиске пользователя «" + userName + L"»)"; return; }
        if (ru == 0) {
            notes = L" (пользователь «" + userName + L"» не найден в AD)";
        } else if (adUserDisabled(kv)) {
            notes = L" (учётная запись «" + userName + L"» отключена и пропущена)";
        } else {
            S comps = adUserComputers(kv);
            if (comps.empty()) { legacy = true; legacyKv = kv; notes = L" (у пользователя «" + userName + L"» в AD не указан компьютер)"; }
            else if (adSameComputer(comps, cleanComp)) { chosen = kv; chosenName = userName; }
            else notes = L" (у пользователя «" + userName + L"» в AD указан другой ПК: " + comps + L")";
        }
    } else {
        notes = L" (в AD у ПК не указано «Имя пользователя»)";
    }

    // 4) поиск пользователя, у которого прописано исходное имя ПК (отключённые не учитываются)
    if (chosen.empty()) {
        map<S, S> kv;
        int rr = callAd(L"UserByComputer", cleanComp, L"---USER_END---", kv);
        if (rr == 1 && !adUserDisabled(kv)) {
            chosen = kv;
            chosenName = kvFirst(kv, {L"Логин", L"Имя пользователя", L"Учётная запись"});
            if (chosenName.empty()) chosenName = kvFirst(kv, {L"ФИО"});
            notes += L" (найден по имени ПК)";
        }
    }
    if (chosen.empty() && legacy) { chosen = legacyKv; chosenName = userName; }
    if (chosen.empty()) {
        statusNote = notes.empty() ? L" (подходящий пользователь в AD не найден)" : notes;
        return;
    }

    if (chosen.count(L"ФИО")) p[F_FIO] = chosen[L"ФИО"];
    if (chosen.count(L"Должность")) p[F_POS] = chosen[L"Должность"];
    if (chosen.count(L"Телефон")) p[F_PHONE] = chosen[L"Телефон"];
    if (chosen.count(L"Расположение")) p[F_LOC] = chosen[L"Расположение"];

    S divCode = chosen.count(L"Код подр.") ? trim(chosen[L"Код подр."]) : L"";
    S orgName = chosen.count(L"Организация") ? trim(chosen[L"Организация"]) : L"";
    if (!divCode.empty() && !orgName.empty()) p[F_DEPT] = divCode + L", " + orgName;
    else if (!divCode.empty()) p[F_DEPT] = divCode;
    else if (!orgName.empty()) p[F_DEPT] = orgName;

    statusNote = L" (данные AD заполнены по пользователю: " + chosenName + (notes.empty() ? L"" : notes) + L")";
}

// ---------- импорт / экспорт списка компьютеров (txt, csv, xls, xlsx) ----------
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
    if (is({L"ip", L"ipадрес", L"ipaddress", L"адрес", L"address"})) return F_IP;
    if (pre({L"серийный", L"serial"})) return F_SERIAL;
    if (pre({L"примечание", L"комментарий", L"заметка", L"note", L"comment"})) return F_NOTE;
    return -1;
}
struct ListImport { int added = 0, updated = 0, skipped = 0; bool header = false; vector<S> touchedNames; S err; };

bool convertExcelToTempCsv(const fs::path& excelPath, fs::path& outCsvPath, S& errMsg) {
    wchar_t tmpDir[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, tmpDir)) { errMsg = L"Не удалось получить временную папку."; return false; }
    outCsvPath = fs::path(tmpDir) / (L"pcbase_imp_" + to_wstring(GetTickCount()) + L".csv");

    S ps = L"[Console]::OutputEncoding=[System.Text.Encoding]::UTF8; "
           L"$src='" + escapePsSingleQuote(fs::absolute(excelPath).wstring()) + L"'; "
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
    S cmd = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"" + ps + L"\"";
    S out;
    bool ok = runHiddenCapture(cmd, 60000, CP_UTF8, out);
    error_code ec;
    if (!ok || !fs::exists(outCsvPath, ec)) {
        errMsg = L"Не удалось прочитать файл Excel (убедитесь, что установлен Microsoft Excel): " + clean(out);
        return false;
    }
    return true;
}

bool exportToExcelFile(const fs::path& destPath, S& errMsg) {
    wchar_t tmpDir[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, tmpDir)) { errMsg = L"Не удалось получить временную папку."; return false; }
    fs::path tmpCsv = fs::path(tmpDir) / (L"pcbase_exp_" + to_wstring(GetTickCount()) + L".csv");

    S t;
    for (int c = 0; c < NF; c++) t += (c ? L";" : L"") + S(LBL[c]);
    t += L"\r\n";
    for (auto& p : db) {
        for (int c = 0; c < NF; c++) {
            S q;
            for (wchar_t ch : p[c]) { if (ch == L'"') q += L'"'; q += ch; }
            t += (c ? L";\"" : L"\"") + q + L"\"";
        }
        t += L"\r\n";
    }
    {
        ofstream f(tmpCsv, ios::binary);
        f << "\xEF\xBB\xBF" << toUtf8(t);
    }

    S ext = lower(destPath.extension().wstring());
    int fmt = (ext == L".xls") ? 56 : 51;

    S ps = L"[Console]::OutputEncoding=[System.Text.Encoding]::UTF8; "
           L"$csv='" + escapePsSingleQuote(fs::absolute(tmpCsv).wstring()) + L"'; "
           L"$dst='" + escapePsSingleQuote(fs::absolute(destPath).wstring()) + L"'; "
           L"$fmt=" + to_wstring(fmt) + L"; "
           L"$xl=$null; $wb=$null; "
           L"try { "
           L"  $xl=New-Object -ComObject Excel.Application; $xl.Visible=$false; $xl.DisplayAlerts=$false; "
           L"  $wb=$xl.Workbooks.OpenText($csv, 65001, 1, 1, $false, $false, $false, $false, $true, $false, $false); "
           L"  if ($wb.Sheets.Count -gt 1) { $wb=$xl.Workbooks.Add(); $srcWb=$xl.Workbooks.Open($csv, 65001, 1, 1, $false, $false, $false, $false, $true, $false, $false); $srcWb.Sheets.Item(1).Copy($wb.Sheets.Item(1)); $srcWb.Close($false); } "
           L"  $wb.SaveAs($dst, $fmt); "
           L"  $wb.Close($false); $xl.Quit(); "
           L"  exit 0 "
           L"} catch { "
           L"  if ($wb) { try { $wb.Close($false) } catch {} } "
           L"  if ($xl) { try { $xl.Quit() } catch {} } "
           L"  Write-Output $_.Exception.Message; exit 1 "
           L"}";
    S cmd = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"" + ps + L"\"";
    S out;
    bool ok = runHiddenCapture(cmd, 60000, CP_UTF8, out);
    error_code ec;
    fs::remove(tmpCsv, ec);
    if (!ok || !fs::exists(destPath, ec)) {
        errMsg = L"Не удалось сохранить файл Excel (убедитесь, что установлен Microsoft Excel): " + clean(out);
        return false;
    }
    return true;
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
    if (!res.header) map = rows[0].size() >= 2 ? vector<int>{F_NAME, F_FIO, F_DEPT, F_IP, F_INV} : vector<int>{F_NAME};
    set<S> seenNames;
    for (size_t i = start; i < rows.size(); i++) {
        Pc p(NF);
        for (size_t c = 0; c < rows[i].size() && c < map.size(); c++)
            if (map[c] >= 0 && !rows[i][c].empty()) p[map[c]] = (map[c] == F_NOTE) ? cleanNote(rows[i][c]) : clean(rows[i][c]);
        S name = p[F_NAME];
        if (name.empty() || name[0] == L'#') { res.skipped++; continue; }
        S ln = lower(name);
        if (seenNames.insert(ln).second) res.touchedNames.push_back(name);
        int idx = findByName(name);
        if (idx < 0) { db.push_back(p); res.added++; continue; }
        bool changed = false;
        for (int f = 0; f < NF; f++)
            if (f != F_NAME && !p[f].empty() && db[idx][f] != p[f]) { db[idx][f] = p[f]; changed = true; }
        if (changed) res.updated++; else res.skipped++;
    }
    sortDbByName();
    saveDb();
    return res;
}

// ---------- ping (ICMP, без консольных окон) ----------
bool pingHost(const S& hostIn) {
    S host = trim(hostIn);
    while (!host.empty() && host[0] == L'\\') host.erase(0, 1);
    size_t sp = host.find_first_of(L" ,;");
    if (sp != S::npos) host = host.substr(0, sp);
    if (host.empty()) return false;
    ADDRINFOW hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    if (GetAddrInfoW(host.c_str(), nullptr, &hints, &res) != 0 || !res) return false;
    IPAddr ip = ((sockaddr_in*)res->ai_addr)->sin_addr.S_un.S_addr;
    FreeAddrInfoW(res);
    HANDLE h = IcmpCreateFile();
    if (h == INVALID_HANDLE_VALUE) return false;
    char data[32] = "pcbase";
    BYTE rep[512];
    DWORD n = IcmpSendEcho(h, ip, data, sizeof data, nullptr, rep, sizeof rep, 1000);
    bool ok = n > 0 && ((ICMP_ECHO_REPLY*)rep)->Status == IP_SUCCESS;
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

S queryPcUptime(const S& pcName) {
    S host = trim(pcName);
    while (!host.empty() && host[0] == L'\\') host.erase(0, 1);
    if (!validHost(host)) return L"ошибка: неверное имя";

    S psScript = L"[Console]::OutputEncoding=[System.Text.Encoding]::UTF8; "
                 L"$remotePC='" + escapePsSingleQuote(host) + L"'; "
                 L"$u=(Get-Date)-(Get-CimInstance Win32_OperatingSystem -ComputerName $remotePC -ErrorAction Stop).LastBootupTime; "
                 L"'{0} дн. {1:D2}:{2:D2}:{3:D2}' -f $u.Days,$u.Hours,$u.Minutes,$u.Seconds";
    S psCmd = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"" + psScript + L"\"";
    S out;
    if (runHiddenCapture(psCmd, 20000, CP_UTF8, out)) {
        S res = clean(out);
        if (!res.empty() && lower(res).find(L"error") == S::npos && lower(res).find(L"exception") == S::npos)
            return res;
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
                    if (!val.empty()) return L"загружен: " + val;
                }
            }
        }
    }
    return L"нет данных";
}

// ---------- GUI ----------
enum { ID_REPORTS = 101, ID_BROWSE_REP, ID_SCRIPT, ID_BROWSE_SCR, ID_RUN_SEL, ID_RUN_ALL, ID_IMPORT,
       ID_PING_SEL, ID_PING_ALL, ID_UPTIME_SEL, ID_AD_LOOKUP, ID_EXPORT, ID_IMPORT_FILE, ID_SEARCH, ID_LIST,
       ID_SAVE, ID_ADD, ID_DEL, ID_INFO, ID_PROG, ID_HINT, ID_EDIT0 = 200 };
enum { ID_TIMER_PERIODIC_PING = 901 };
const UINT WM_PING_PROGRESS = WM_APP + 1, WM_PING_DONE = WM_APP + 2,
           WM_REPORT_PROGRESS = WM_APP + 3, WM_REPORT_DONE = WM_APP + 4, WM_LOG = WM_APP + 5, WM_STATUS = WM_APP + 6,
           WM_UPTIME_PROGRESS = WM_APP + 7, WM_UPTIME_DONE = WM_APP + 8;
const int ID_LOGSTOP = 301, ID_LOGCLOSE = 302, ID_LOGCLEAR = 303, ID_CONSOLE = 304, ID_FOCUS_SEARCH = 401, ID_SELALL = 402,
          ID_COPY_ROW = 403, ID_COPY_CELL = 404, ID_OPEN_REPORT = 405;

static const int EDF[9] = {F_DEPT, F_FIO, F_POS, F_LOC, F_PHONE, F_INV, F_SERIAL, F_NOTE, F_NAME};
static const wchar_t* EDL[9] = {L"Подразделение, код:", L"Ф.И.О.:", L"Должность:", L"Местоположение:",
                                L"Телефон:", L"Инвентарный №:", L"Серийный №:", L"Примечание:", L"Имя ПК:"};

HWND hMain, hList, hReports, hScript, hSearch, hInfo, hStatus, hEd[9], lblEd[9];
HWND lblRep, lblScr, lblSearch, grpEdit, grpInfo, chkConsole, lblHint, hProg;
HWND btnBrRep, btnBrScr, btnRunSel, btnRunAll, btnImport, btnPingSel, btnPingAll, btnUptimeSel, btnAdLookup, btnExport, btnImportFile, btnSave, btnAdd, btnDel;
HFONT gFont;
bool busy = false, inRefresh = false, sortAsc = true;
int sortCol = 0;
vector<int> view;
S pinnedTopName;
int lastCol = 0;

bool chainUptimeAfterPing = false;
bool silentAutoPing = false;
ULONGLONG lastAutoPingTick = 0;
static const ULONGLONG AUTO_PING_INTERVAL_MS = 90ULL * 60ULL * 1000ULL; // 1:30

struct PingResult { vector<S> names; vector<char> ok; };
struct UptimeResult { vector<S> names; vector<S> uptimes; };
struct ReportResult { vector<S> failed; int okCount; };

bool isInQuietNightWindow() {
    time_t now = time(nullptr);
    tm* tmv = localtime(&now);
    if (!tmv) return false;
    // Запрет с 17:00 до 07:00 следующих суток: часы 17..23 и 0..6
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
    for (HWND h : {btnRunSel, btnRunAll, btnImport, btnPingSel, btnPingAll, btnUptimeSel, btnAdLookup, btnExport, btnImportFile, btnAdd, btnDel})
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
void refreshList() {
    S q = lower(trim(getText(hSearch)));
    vector<S> keep;
    for (int r : selectedRows())
        if (r >= 0 && r < (int)view.size() && view[r] >= 0 && view[r] < (int)db.size()) keep.push_back(db[view[r]][F_NAME]);
    view.clear();
    for (size_t i = 0; i < db.size(); i++) {
        bool ok = q.empty();
        for (int f = 0; f < NF && !ok; f++) if (lower(db[i][f]).find(q) != S::npos) ok = true;
        if (ok) view.push_back((int)i);
    }
    int f = sortCol;
    stable_sort(view.begin(), view.end(), [&](int a, int b) {
        S x = lower(db[a][f]), y = lower(db[b][f]);
        return sortAsc ? x < y : y < x;
    });

    if (!pinnedTopName.empty()) {
        int pinIdx = findByName(pinnedTopName);
        if (pinIdx >= 0) {
            auto it = find(view.begin(), view.end(), pinIdx);
            if (it != view.end()) {
                view.erase(it);
                view.insert(view.begin(), pinIdx);
            } else {
                pinnedTopName.clear();
            }
        } else {
            pinnedTopName.clear();
        }
    }

    inRefresh = true;
    SendMessageW(hList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(hList);
    for (size_t r = 0; r < view.size(); r++) {
        const Pc& p = db[view[r]];
        LVITEMW it{};
        it.mask = LVIF_TEXT;
        it.iItem = (int)r;
        it.pszText = (LPWSTR)p[0].c_str();
        ListView_InsertItem(hList, &it);
        for (int c = 1; c < NF; c++) ListView_SetItemText(hList, (int)r, c, (LPWSTR)p[c].c_str());
        if (find(keep.begin(), keep.end(), p[F_NAME]) != keep.end())
            ListView_SetItemState(hList, (int)r, LVIS_SELECTED, LVIS_SELECTED);
    }
    SendMessageW(hList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hList, nullptr, TRUE);
    inRefresh = false;
    onSelect();
    setStatus(L"Записей в базе: " + to_wstring(db.size()) + L", показано: " + to_wstring(view.size()));
}
void selectByName(const S& n) {
    for (size_t r = 0; r < view.size(); r++) {
        if (lower(db[view[r]][F_NAME]) == lower(n)) {
            inRefresh = true;
            ListView_SetItemState(hList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_SetItemState(hList, (int)r, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            inRefresh = false;
            ListView_EnsureVisible(hList, (int)r, FALSE);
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

    MoveWindow(btnRunSel, 10, 76, 155, 28, TRUE);
    MoveWindow(btnRunAll, 170, 76, 115, 28, TRUE);
    MoveWindow(btnImport, 290, 76, 120, 28, TRUE);
    MoveWindow(btnPingSel, 415, 76, 110, 28, TRUE);
    MoveWindow(btnPingAll, 530, 76, 85, 28, TRUE);
    MoveWindow(btnUptimeSel, 620, 76, 125, 28, TRUE);
    MoveWindow(btnAdLookup, 750, 76, 165, 28, TRUE);
    MoveWindow(btnImportFile, 920, 76, 175, 28, TRUE);
    MoveWindow(btnExport, 1100, 76, 105, 28, TRUE);

    MoveWindow(lblSearch, m, 114, 48, 20, TRUE);
    MoveWindow(hSearch, 60, 110, 300, 24, TRUE);
    MoveWindow(chkConsole, 375, 112, 175, 22, TRUE);
    MoveWindow(lblHint, 560, 106, w - 570, 32, TRUE);

    int panelH = 196, listY = 142, statusH = 22;
    int listH = h - listY - panelH - statusH - 14;
    if (listH < 80) listH = 80;
    MoveWindow(hList, m, listY, w - 2 * m, listH, TRUE);
    int py = listY + listH + 6;
    MoveWindow(grpEdit, m, py, 780, panelH, TRUE);

    for (int i = 0; i < 4; i++) {
        int y = py + 22 + i * 28;
        MoveWindow(lblEd[i], 20, y + 3, 145, 20, TRUE);
        MoveWindow(hEd[i], 168, y, 205, 24, TRUE);
    }
    for (int i = 4; i < 7; i++) {
        int row = i - 4;
        int y = py + 22 + row * 28;
        MoveWindow(lblEd[i], 388, y + 3, 112, 20, TRUE);
        MoveWindow(hEd[i], 504, y, 260, 24, TRUE);
    }
    int noteY = py + 22 + 3 * 28;
    MoveWindow(lblEd[7], 388, noteY + 3, 112, 20, TRUE);
    MoveWindow(hEd[7], 504, noteY, 260, 56, TRUE);

    int nameY = py + 158;
    MoveWindow(lblEd[8], 388, nameY + 3, 75, 20, TRUE);
    MoveWindow(hEd[8], 466, nameY, 298, 24, TRUE);

    MoveWindow(btnSave, 20, py + 156, 115, 28, TRUE);
    MoveWindow(btnAdd, 142, py + 156, 115, 28, TRUE);
    MoveWindow(btnDel, 264, py + 156, 109, 28, TRUE);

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

// ---- окно журнала (живой вывод report.cmd) ----
atomic<bool> stopFlag(false);
HWND hLog = 0, hLogEdit = 0, hLogStop = 0;
HFONT logFont = 0;

S timeStr() {
    time_t t = time(0);
    tm* tmv = localtime(&t);
    wchar_t b[16];
    wcsftime(b, 16, L"%H:%M:%S", tmv);
    return b;
}
void appendLog(const S& t) {
    if (!hLogEdit || !IsWindow(hLogEdit)) return;
    if (GetWindowTextLengthW(hLogEdit) > 2000000) {
        SendMessageW(hLogEdit, EM_SETSEL, 0, 1000000);
        SendMessageW(hLogEdit, EM_REPLACESEL, FALSE, (LPARAM)L"");
    }
    SendMessageW(hLogEdit, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
    SendMessageW(hLogEdit, EM_REPLACESEL, FALSE, (LPARAM)t.c_str());
    SendMessageW(hLogEdit, EM_SCROLLCARET, 0, 0);
}
LRESULT CALLBACK LogProc(HWND hw, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_CREATE: {
        hLogEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
            0, 0, 10, 10, hw, (HMENU)1, GetModuleHandleW(0), 0);
        logFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, FIXED_PITCH | FF_MODERN, L"Consolas");
        SendMessageW(hLogEdit, WM_SETFONT, (WPARAM)logFont, TRUE);
        SendMessageW(hLogEdit, EM_LIMITTEXT, 8000000, 0);
        auto b = [&](const wchar_t* t, int id) {
            HWND h = CreateWindowExW(0, L"BUTTON", t, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                                     0, 0, 10, 10, hw, (HMENU)(INT_PTR)id, GetModuleHandleW(0), 0);
            SendMessageW(h, WM_SETFONT, (WPARAM)gFont, TRUE);
            return h;
        };
        hLogStop = b(L"Остановить", ID_LOGSTOP);
        b(L"Очистить", ID_LOGCLEAR);
        b(L"Закрыть окно", ID_LOGCLOSE);
        EnableWindow(hLogStop, FALSE);
        return 0;
    }
    case WM_SIZE: {
        int w = LOWORD(lp), h = HIWORD(lp);
        MoveWindow(hLogEdit, 8, 8, w - 16, h - 56, TRUE);
        MoveWindow(GetDlgItem(hw, ID_LOGSTOP), 8, h - 40, 130, 30, TRUE);
        MoveWindow(GetDlgItem(hw, ID_LOGCLEAR), 146, h - 40, 110, 30, TRUE);
        MoveWindow(GetDlgItem(hw, ID_LOGCLOSE), 264, h - 40, 130, 30, TRUE);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == ID_LOGSTOP) {
            stopFlag = true;
            appendLog(L"\r\n>>> Остановка по запросу пользователя...\r\n");
        } else if (LOWORD(wp) == ID_LOGCLEAR) SetWindowTextW(hLogEdit, L"");
        else if (LOWORD(wp) == ID_LOGCLOSE) ShowWindow(hw, SW_HIDE);
        return 0;
    case WM_CLOSE:
        ShowWindow(hw, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(hw, m, wp, lp);
}
void showLog() {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = LogProc;
        wc.hInstance = GetModuleHandleW(0);
        wc.hCursor = LoadCursor(0, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"PcBaseLog";
        RegisterClassW(&wc);
        reg = true;
    }
    if (!hLog || !IsWindow(hLog))
        hLog = CreateWindowExW(0, L"PcBaseLog", L"Журнал report.cmd", WS_OVERLAPPEDWINDOW,
                               CW_USEDEFAULT, CW_USEDEFAULT, 960, 580, hMain, 0, GetModuleHandleW(0), 0);
    ShowWindow(hLog, SW_SHOWNORMAL);
    SetForegroundWindow(hLog);
}

struct RunRes { int code = -1; bool timeout = false, started = false, stopped = false; };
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
            if (stopFlag) { r.stopped = true; TerminateJobObject(job, 1); break; }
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

void reportWorker(HWND hw, S script, S dir, vector<S> hosts, bool console) {
    auto* res = new ReportResult{{}, 0};
    auto post = [&](const S& t) { PostMessageW(hw, WM_LOG, 0, (LPARAM)new S(t)); };
    for (size_t i = 0; i < hosts.size() && !stopFlag; i++) {
        PostMessageW(hw, WM_REPORT_PROGRESS, (WPARAM)(i * 6), (LPARAM)(hosts.size() * 6));
        PostMessageW(hw, WM_STATUS, 0, (LPARAM)new S(L"Репорт: " + hosts[i] + L" (" + to_wstring(i + 1) + L" из " + to_wstring(hosts.size()) + L")"));
        post(L"\r\n========== [" + timeStr() + L"] " + to_wstring(i + 1) + L"/" + to_wstring(hosts.size()) + L"  " + hosts[i] + L" ==========\r\n");
        if (!validHost(hosts[i])) { res->failed.push_back(hosts[i] + L": недопустимое имя"); post(L"Недопустимое имя ПК, пропуск\r\n"); continue; }
        S cmd = L"cmd.exe /s /c \"\"" + script + L"\" \"" + hosts[i] + L"\"" + (console ? L"" : L" /q") + L"\"";
        post(L"Папка: " + dir + L"\r\nКоманда: " + cmd + L"\r\n\r\n");
        string all;
        int lastStep = 0;
        auto onOut = [&](const string& b) {
            all += b;
            size_t sp = all.rfind("Step ");
            if (sp != string::npos && sp + 5 < all.size() && isdigit((unsigned char)all[sp + 5])) {
                int k = all[sp + 5] - '0';
                if (k != lastStep) { lastStep = k; PostMessageW(hw, WM_REPORT_PROGRESS, (WPARAM)(i * 6 + (k - 1)), (LPARAM)(hosts.size() * 6)); }
            }
            int n = MultiByteToWideChar(CP_OEMCP, 0, b.data(), (int)b.size(), 0, 0);
            if (n <= 0) return;
            S w(n, 0);
            MultiByteToWideChar(CP_OEMCP, 0, b.data(), (int)b.size(), &w[0], n);
            post(w);
        };
        RunRes rr = runScript(cmd, dir, 15 * 60 * 1000, console, onOut);
        S why;
        if (!rr.started) why = L"не удалось запустить скрипт";
        else if (rr.stopped) why = L"остановлено пользователем";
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
        if (why.empty()) { res->okCount++; post(L"\r\n[" + timeStr() + L"] ГОТОВО: " + hosts[i] + L"\r\n"); }
        else { res->failed.push_back(hosts[i] + L": " + why); post(L"\r\n[" + timeStr() + L"] ОШИБКА: " + hosts[i] + L" - " + why + L"\r\n"); }
    }
    PostMessageW(hw, WM_REPORT_PROGRESS, (WPARAM)(hosts.size() * 6), (LPARAM)(hosts.size() * 6));
    PostMessageW(hw, WM_REPORT_DONE, 0, (LPARAM)res);
}
void pingWorker(HWND hw, vector<S> names, vector<S> ips) {
    size_t n = names.size();
    auto* out = new PingResult{names, vector<char>(n, 0)};
    atomic<size_t> next(0), done(0);
    auto work = [&]() {
        for (;;) {
            size_t k = next++;
            if (k >= n) break;
            bool ok = pingHost(names[k]) || (!ips[k].empty() && ips[k] != names[k] && pingHost(ips[k]));
            out->ok[k] = ok ? 1 : 0;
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

void startReport(const vector<S>& hosts) {
    syncCfg();
    fs::path sp = fs::absolute(fs::path(cfg.script));
    error_code ec;
    if (!fs::exists(sp, ec)) { info(L"Скрипт не найден: " + cfg.script + L"\n\nУкажите путь к report.cmd в верхней строке."); return; }
    if (hosts.empty()) return;
    bool console = SendMessageW(chkConsole, BM_GETCHECK, 0, 0) == BST_CHECKED;
    stopFlag = false;
    setBusy(true);
    if (!console) {
        showLog();
        EnableWindow(hLogStop, TRUE);
        appendLog(L"\r\n########## [" + timeStr() + L"] Запуск: компьютеров " + to_wstring(hosts.size()) + L" ##########\r\n");
    }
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
void startPingWithOptions(const vector<S>& names, const vector<S>& ips, bool chainUptime, bool silent) {
    if (names.empty()) return;
    chainUptimeAfterPing = chainUptime;
    silentAutoPing = silent;
    setBusy(true);
    setStatus(L"Ping: 0 / " + to_wstring(names.size()));
    setProgress(0, names.size());
    thread(pingWorker, hMain, names, ips).detach();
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
    vector<S> names, ips;
    if (all) {
        for (auto& p : db) { names.push_back(p[F_NAME]); ips.push_back(p[F_IP]); }
    } else {
        for (int r : selectedRows()) { names.push_back(db[view[r]][F_NAME]); ips.push_back(db[view[r]][F_IP]); }
    }
    if (names.empty()) { info(all ? L"База пуста." : L"Выберите компьютеры в списке."); return; }
    startPingWithOptions(names, ips, false, false);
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

    int updatedCount = 0;
    S lastNote;
    for (int idx : sel) {
        S note;
        enrichPcFromAd(db[idx], note);
        lastNote = note;
        updatedCount++;
    }
    saveDb();
    refreshList();
    setStatus(L"Запрос данных из AD выполнен для ПК: " + to_wstring(updatedCount) + lastNote);
}
void doSave() {
    auto sel = selectedRows();
    if (sel.empty()) { info(L"Выберите компьютер в списке."); return; }
    int idx = view[sel[0]];
    Pc& p = db[idx];
    S newName = clean(getText(hEd[8]));
    if (newName.empty()) { info(L"Имя ПК не может быть пустым."); return; }
    if (lower(newName) != lower(p[F_NAME])) {
        int dup = findByName(newName);
        if (dup >= 0 && dup != idx) {
            info(L"Компьютер с именем «" + newName + L"» уже существует в базе.");
            return;
        }
        p[F_NAME] = newName;
    }
    for (int i = 0; i < 7; i++) p[EDF[i]] = clean(getText(hEd[i]));
    p[F_NOTE] = cleanNote(getText(hEd[7]));
    sortDbByName();
    saveDb();
    refreshList();
    selectByName(newName);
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
        pinnedTopName = db[ex][F_NAME];
        SetWindowTextW(hSearch, L"");
        refreshList();
        selectByName(db[ex][F_NAME]);
        info(L"Компьютер «" + db[ex][F_NAME] + L"» уже есть в базе.");
        return;
    }

    Pc p(NF);
    p[F_NAME] = n;
    S adNote;
    setStatus(L"Добавлен: " + n + L". Запрос данных из AD...");
    enrichPcFromAd(p, adNote);

    db.push_back(p);
    sortDbByName();
    saveDb();
    pinnedTopName = n;

    SetWindowTextW(hSearch, L"");
    refreshList();
    SetFocus(hEd[1]);
    selectByName(n);
    setStatus(L"Добавлен: " + n + adNote + L". Проверяется ping...");
    startPingWithOptions({n}, {p[F_IP]}, true, false);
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
    auto sel = selectedDb();
    for (int i : sel) {
        for (int f = 0; f < NF; f++) t += (f ? L"\t" : L"") + clean(db[i][f]);
        t += L"\r\n";
    }
    if (sel.empty()) return;
    if (setClipboard(t)) setStatus(L"Скопировано строк: " + to_wstring(sel.size()));
}
void doCopyCell() {
    int col = (lastCol >= 0 && lastCol < NF) ? lastCol : 0;
    S t;
    auto sel = selectedDb();
    for (size_t k = 0; k < sel.size(); k++) t += (k ? L"\r\n" : L"") + db[sel[k]][col];
    if (sel.empty()) return;
    if (setClipboard(t)) setStatus(L"Скопировано: «" + S(LBL[col]) + L"»");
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
        if (col >= 0 && col < NF) lastCol = col;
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
    int c = (lastCol >= 0 && lastCol < NF) ? lastCol : 0;
    HMENU mn = CreatePopupMenu();
    UINT dis = sel.empty() ? MF_GRAYED : 0;
    S cellText = L"Скопировать содержимое ячейки «" + S(LBL[c]) + L"»\tCtrl+C";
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
    SetWindowTextW(hSearch, L"");
    refreshList();
    S msg = L"Из файла: добавлено " + to_wstring(r.added) + L", обновлено " + to_wstring(r.updated) +
            L", пропущено " + to_wstring(r.skipped) + (r.header ? L" (поля заполнены по заголовкам столбцов)" : L"");
    setStatus(msg);

    if (!r.touchedNames.empty()) {
        vector<S> ips;
        ips.reserve(r.touchedNames.size());
        for (const auto& nm : r.touchedNames) {
            int idx = findByName(nm);
            ips.push_back(idx >= 0 ? db[idx][F_IP] : S());
        }
        startPingWithOptions(r.touchedNames, ips, true, false);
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
void doExport() {
    wchar_t fn[MAX_PATH] = L"pcbase.xlsx";
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = hMain;
    o.lpstrFilter = L"Excel (*.xlsx)\0*.xlsx\0Excel 97-2003 (*.xls)\0*.xls\0CSV (*.csv)\0*.csv\0";
    o.lpstrFile = fn; o.nMaxFile = MAX_PATH;
    o.lpstrDefExt = L"xlsx";
    o.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&o)) return;

    fs::path dest(fn);
    S ext = lower(dest.extension().wstring());
    if (ext == L".xlsx" || ext == L".xls") {
        S err;
        if (!exportToExcelFile(dest, err)) { info(err); return; }
        setStatus(L"Экспорт в Excel сохранён: " + S(fn));
        return;
    }

    S t;
    for (int c = 0; c < NF; c++) t += (c ? L";" : L"") + S(LBL[c]);
    t += L"\r\n";
    for (auto& p : db) {
        for (int c = 0; c < NF; c++) {
            S q;
            for (wchar_t ch : p[c]) { if (ch == L'"') q += L'"'; q += ch; }
            t += (c ? L";\"" : L"\"") + q + L"\"";
        }
        t += L"\r\n";
    }
    ofstream f{dest, ios::binary};
    f << "\xEF\xBB\xBF" << toUtf8(t);
    setStatus(L"Экспорт сохранён: " + S(fn));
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
        chkConsole = mk(L"BUTTON", L"Репорт в окне консоли", BS_AUTOCHECKBOX | WS_TABSTOP, ID_CONSOLE);
        lblSearch = mkLbl(L"Поиск:");
        hSearch = mkEdit(ID_SEARCH);
        lblHint = mk(L"STATIC", L"Del удалить · Ins/Ctrl+N добавить · Ctrl+F поиск · Ctrl+S сохранить · Ctrl+R репорт · Ctrl+P ping · F5 импорт · Ctrl+C копировать ячейку · Ctrl+Shift+C строку · Ctrl+Enter или двойной щелчок - открыть репорт · правая кнопка - меню", SS_RIGHT, ID_HINT);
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
        for (int i = 0; i < NF; i++) {
            LVCOLUMNW c{};
            c.mask = LVCF_TEXT | LVCF_WIDTH;
            c.pszText = (LPWSTR)LBL[i];
            c.cx = COLW[i];
            ListView_InsertColumn(hList, i, &c);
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
                vector<S> names, ips;
                names.reserve(db.size());
                ips.reserve(db.size());
                for (const auto& p : db) { names.push_back(p[F_NAME]); ips.push_back(p[F_IP]); }
                startPingWithOptions(names, ips, false, true);
            }
        }
        return 0;
    case WM_SIZE:
        layout(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize.x = 1250;
        mm->ptMinTrackSize.y = 640;
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (id == ID_SEARCH) { if (code == EN_CHANGE && !inRefresh) refreshList(); return 0; }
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
            if (hitCell(pt, r, c) && c >= 0 && c < NF) lastCol = c;
            if (nm->code == NM_DBLCLK && r >= 0) PostMessageW(hw, WM_COMMAND, MAKEWPARAM(ID_OPEN_REPORT, 0), 0);
        } else if (nm->code == LVN_KEYDOWN) {
            WORD vk = ((NMLVKEYDOWN*)lp)->wVKey;
            if (vk == VK_DELETE) PostMessageW(hw, WM_COMMAND, MAKEWPARAM(ID_DEL, 0), 0);
            else if (vk == VK_INSERT) PostMessageW(hw, WM_COMMAND, MAKEWPARAM(ID_ADD, 0), 0);
            else if (vk == VK_RETURN && !selectedRows().empty()) SetFocus(hEd[1]);
        } else if (nm->code == LVN_COLUMNCLICK) {
            pinnedTopName.clear();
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
            if (i >= 0) db[i][F_PING] = (r->ok[k] ? L"online " : L"offline ") + t;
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
            setStatus(L"Авто-ping (1:30): доступно " + to_wstring(on) + L", недоступно " + to_wstring(off) + L" [" + timeStr() + L"]");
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
    case WM_LOG: {
        auto* t = (S*)lp;
        appendLog(*t);
        delete t;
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
        if (hLogStop) EnableWindow(hLogStop, FALSE);
        S msg = importReports();
        refreshList();
        S sum = L"Репорты: успешно " + to_wstring(r->okCount) + L", ошибок " + to_wstring(r->failed.size());
        appendLog(L"\r\n########## [" + timeStr() + L"] " + sum + L". " + msg + L" ##########\r\n");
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
        openMonitorDb();
        Pc p = parseReport(argv[2]);
        S t;
        for (int f = 0; f < NF; f++) t += S(LBL[f]) + L": " + p[f] + L"\r\n";
        ofstream o(argv[3], ios::binary);
        o << toUtf8(t);
        if (gsdb) sqlite3_close(gsdb);
        if (gmdb) sqlite3_close(gmdb);
        return 0;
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
    if (!openMonitorDb())
        MessageBoxW(0, L"Не удалось открыть справочник мониторов monitors.sqlite3: названия моделей мониторов брать будет неоткуда.",
                    L"pcbase", MB_ICONWARNING);
    if (!openDb()) {
        MessageBoxW(0, L"Не удалось открыть базы данных pcbase.sqlite3 и users.sqlite3 рядом с программой.\nПроверьте права на запись в папку.",
                    L"pcbase", MB_ICONERROR);
        if (gsdb) sqlite3_close(gsdb);
        if (gmdb) sqlite3_close(gmdb);
        return 1;
    }
    loadDb();
    migrateOldTsv();

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(0, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PcBaseWnd";
    wc.hIcon = LoadIcon(0, IDI_APPLICATION);
    RegisterClassW(&wc);

    int x = CW_USEDEFAULT, y = CW_USEDEFAULT, w = 1320, h = 760;
    if (cfg.winW >= 1250 && cfg.winH >= 640) {
        w = cfg.winW; h = cfg.winH;
        RECT rc = {cfg.winX, cfg.winY, cfg.winX + cfg.winW, cfg.winY + cfg.winH};
        if (MonitorFromRect(&rc, MONITOR_DEFAULTTONULL)) { x = cfg.winX; y = cfg.winY; }
    }
    HWND hw = CreateWindowExW(0, wc.lpszClassName, L"База компьютеров (AIDA64)", WS_OVERLAPPEDWINDOW,
                              x, y, w, h, 0, 0, hi, 0);
    ShowWindow(hw, cfg.winMax ? SW_SHOWMAXIMIZED : show);
    refreshList();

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
    if (gmdb) sqlite3_close(gmdb);
    sqlite3_close(gdb);
    return 0;
}
