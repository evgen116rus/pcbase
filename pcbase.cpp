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

enum { F_DEPT, F_FIO, F_POS, F_LOC, F_PHONE, F_INV, F_SERIAL,          // вводятся вручную
       F_NAME, F_UPTIME, F_CPU, F_SOCKET, F_MB, F_RAMTYPE, F_RAMSIZE, F_RAMFREQ, F_RAMSLOTS,
       F_DISKCNT, F_DISKIF, F_DISKMODEL, F_DISKSIZE, F_GPU, F_VRAM,
       F_MONMODEL, F_MONDIAG, F_MONSN, F_OS, F_OSBUILD,                           // из репорта
       F_IP, F_PING, F_DATE, F_FILE, NF };
static const wchar_t* LBL[NF] = {L"Подразделение, код", L"Ф.И.О.", L"Должность", L"Местоположение",
    L"Телефон", L"Инв. №", L"Серийный №", L"Имя ПК", L"Время работы ПК", L"Процессор", L"Сокет", L"Материнская плата",
    L"ОЗУ: тип", L"ОЗУ: объём", L"ОЗУ: частота", L"ОЗУ: занято слотов", L"Диски: кол-во", L"Диски: подключение",
    L"Диски: модель", L"Диски: объём", L"Видеокарта: модель", L"Видеокарта: память",
    L"Монитор: модель", L"Монитор: диагональ", L"Монитор: сер. №", L"ОС", L"Версия и сборка ОС",
    L"IP-адрес", L"Последний ping", L"Дата репорта", L"Файл репорта"};
static const int COLW[NF] = {170, 150, 120, 140, 110, 90, 100, 110, 145, 200, 80, 220, 70, 80, 90, 90, 80, 150,
    300, 150, 200, 100, 150, 90, 120, 220, 190, 110, 150, 120, 220};
typedef vector<S> Pc;

struct Config {
    S reports = L"report", script = L"report.cmd";
    int winX = 0, winY = 0, winW = 0, winH = 0;      // положение и размер окна на момент закрытия
    bool winMax = false;
} cfg;
static const wchar_t* INI = L"pcbase.ini";
static const wchar_t* DBFILE = L"pcbase.sqlite3";    // база SQLite лежит рядом с программой
static const wchar_t* OLD_TSV = L"pcbase.tsv";       // старая текстовая база (переносится автоматически)
sqlite3* gdb = nullptr;
vector<Pc> db;

// ---------- утилиты ----------
S lower(S s) { if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size()); return s; }
S upper(S s) { if (!s.empty()) CharUpperBuffW(&s[0], (DWORD)s.size()); return s; }
S trim(const S& s) {
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == S::npos) return L"";
    return s.substr(a, s.find_last_not_of(L" \t\r\n") - a + 1);
}
S clean(S s) { for (auto& c : s) if (c == L'\t' || c == L'\r' || c == L'\n') c = L' '; return trim(s); }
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
S decode(string b) {   // UTF-16 LE (BOM) / UTF-8 / cp1251 (AIDA64 обычно пишет ANSI)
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
        else if (k == L"winx") cfg.winX = _wtoi(v.c_str());
        else if (k == L"winy") cfg.winY = _wtoi(v.c_str());
        else if (k == L"winw") cfg.winW = _wtoi(v.c_str());
        else if (k == L"winh") cfg.winH = _wtoi(v.c_str());
        else if (k == L"winmax") cfg.winMax = (v == L"1");
    }
}
void saveCfg() {
    S t = L"reports=" + cfg.reports + L"\nscript=" + cfg.script + L"\n";
    t += L"winx=" + to_wstring(cfg.winX) + L"\nwiny=" + to_wstring(cfg.winY) + L"\n";
    t += L"winw=" + to_wstring(cfg.winW) + L"\nwinh=" + to_wstring(cfg.winH) + L"\n";
    t += L"winmax=" + S(cfg.winMax ? L"1" : L"0") + L"\n";
    ofstream f(INI, ios::binary);
    f << toUtf8(t);
}

// ---------- база данных SQLite ----------
static const char* COLN[NF] = {"dept", "fio", "pos", "loc", "phone", "inv", "serial", "name", "uptime", "cpu", "socket",
    "mb", "ramtype", "ramsize", "ramfreq", "ramslots", "diskcnt", "diskif", "diskmodel", "disksize", "gpu",
    "vram", "monmodel", "mondiag", "monsn", "os", "osbuild", "ip", "ping", "date", "file"};

bool dbExec(const char* sql) {
    char* err = nullptr;
    int rc = sqlite3_exec(gdb, sql, 0, 0, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}
bool openDb() {
    error_code ec;
    if (!fs::exists(DBFILE, ec) && fs::exists(L"pcbase.db", ec))      // файл из предыдущей версии
        fs::rename(L"pcbase.db", DBFILE, ec);
    if (sqlite3_open16(DBFILE, &gdb) != SQLITE_OK) return false;    // текущая папка = папка программы
    sqlite3_busy_timeout(gdb, 3000);
    string sql = "CREATE TABLE IF NOT EXISTS pc (";
    for (int i = 0; i < NF; i++) {
        sql += COLN[i];
        sql += " TEXT NOT NULL DEFAULT ''";
        if (i == F_NAME) sql += " PRIMARY KEY COLLATE NOCASE";
        sql += (i + 1 < NF) ? ", " : ")";
    }
    if (!dbExec(sql.c_str())) return false;
    set<string> have;                                       // столбцы, которых нет в старой базе, добавляются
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
// вся база записывается одной транзакцией: при ошибке изменения откатываются
bool saveDb() {
    if (!gdb) return false;
    if (!dbExec("BEGIN IMMEDIATE")) return false;
    bool ok = dbExec("DELETE FROM pc");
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
        auto fromPrevFormat = [&](const Pc& q) {           // перенос в текущий формат (добавлены F_OSBUILD и F_UPTIME)
            Pc n(NF);
            for (int k = 0; k < (int)q.size(); k++) {
                int dst = k;
                if (dst >= F_UPTIME) dst++;
                if (dst >= F_OSBUILD) dst++;
                if (dst < NF) n[dst] = q[k];
            }
            return n;
        };
        if (ver == 3) { p.resize(NF - 2); out.push_back(fromPrevFormat(p)); continue; }
        if (ver == 2) {
            p.resize(NF - 3);
            Pc q(NF - 2);
            const int oldRamFreq = F_RAMFREQ - 1;
            for (int k = 0; k < NF - 3; k++) q[k <= oldRamFreq ? k : k + 1] = p[k];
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
    if (saveDb()) fs::rename(OLD_TSV, fs::path(OLD_TSV).wstring() + L".bak", ec);   // чтобы не переносить повторно
}
int findByName(const S& n) {
    S ln = lower(n);
    for (size_t i = 0; i < db.size(); i++) if (lower(db[i][F_NAME]) == ln) return (int)i;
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
// "Название  (подробности)" -> название и подробности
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
vector<S> splitGaps(const S& v) {              // разбивает по пробелам, идущим подряд (2 и больше)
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
S normKey(const S& s) {                        // нижний регистр без пробелов и знаков препинания
    S r;
    for (wchar_t c : lower(s))
        if (!wcschr(L" \t.,;:-_/\\()[]\"'#\u2116", c)) r += c;
    return r;
}
S ramGb(const S& v) {   // "16128 МБ" -> "16 ГБ"
    double n = wcstod(v.c_str(), nullptr);
    if (has(v, L"МБ") || has(v, L"MB")) return to_wstring((long)((n + 512) / 1024)) + L" ГБ";
    return v;
}
// Поиск токенов вида DDR3 / DDR4 / DDR5 / LPDDR4 / LPDDR5 / DDR* в произвольной строке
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
// интерфейс по полю «Тип устройства» из раздела ATA: "SATA-III", "NVMe v1.4.0"...
S ataIface(const S& v) {
    if (has(v, L"nvme")) return L"M.2 (NVMe)";
    if (has(v, L"sata")) return L"SATA";
    if (has(v, L"pata") || has(v, L"ide") || has(v, L"ata/atapi")) return L"IDE";
    return v;
}
// интерфейс по модели диска, если репорт его не указал
S guessIface(const S& model) {
    S m = lower(model);
    auto in = [&](const wchar_t* k) { return m.find(k) != S::npos; };
    if (in(L"nvme")) return L"M.2 (NVMe)";
    // WD/SanDisk: WDS500G2B0C - последняя буква: A = SATA 2.5", B = M.2 SATA, C/D/E = M.2 NVMe (SN350, SN550, SN570, SN750...)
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
    for (size_t k = 0; k + 4 < m.size(); k++)     // WD SN350 / SN550 / SN770 ...: "sn" + 3 цифры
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
bool validSock(const S& v) {
    S t = trim(v);
    if (t.empty()) return false;
    if (has(t, L"cache") || has(t, L"кэш")) return false;
    for (auto k : {L"unknown", L"неизвест", L"other", L"none", L"n/a", L"не определ", L"not specified", L"<out of spec>"})
        if (has(t, k)) return false;
    return true;
}
// запасной вариант: сокет по модели процессора (когда в репорте его нет)
S socketFromCpu(const S& cpuIn) {
    S c = lower(cpuIn);
    auto run = [&](size_t p, S& dg, S& suf) {
        size_t i = p;
        dg.clear(); suf.clear();
        while (i < c.size() && iswdigit(c[i])) dg += c[i++];
        while (i < c.size() && iswalpha(c[i])) suf += c[i++];
    };
    auto mobile = [](const S& suf) { return !suf.empty() && wcschr(L"uyhpgc", suf[0]) != nullptr; };
    S dg, suf;
    for (auto k : {L"i3-", L"i5-", L"i7-", L"i9-"}) {
        size_t p = c.find(k);
        if (p == S::npos) continue;
        run(p + 3, dg, suf);
        if (mobile(suf)) return L"BGA";
        int gen = dg.size() == 4 ? dg[0] - L'0' : dg.size() == 5 ? (dg[0] - L'0') * 10 + (dg[1] - L'0') : 0;
        if (gen == 2 || gen == 3) return L"LGA1155";
        if (gen == 4 || gen == 5) return L"LGA1150";
        if (gen >= 6 && gen <= 9) return L"LGA1151";
        if (gen == 10 || gen == 11) return L"LGA1200";
        if (gen >= 12 && gen <= 14) return L"LGA1700";
        return L"";
    }
    size_t p = c.find(L"ryzen");
    if (p != S::npos) {
        for (size_t i = p + 5; i < c.size(); i++) {
            if (!iswdigit(c[i])) continue;
            run(i, dg, suf);
            if (dg.size() < 4) { i += dg.size(); continue; }       // «5» в «Ryzen 5» - это линейка
            if (mobile(suf)) return L"BGA";
            if (dg[0] >= L'1' && dg[0] <= L'5') return L"AM4";
            if (dg[0] >= L'7' && dg[0] <= L'9') return L"AM5";
            return L"";
        }
    }
    if (c.find(L"athlon") != S::npos) {
        for (size_t i = 0; i < c.size(); i++)
            if (iswdigit(c[i])) { run(i, dg, suf); if (!suf.empty() && suf[0] == L'g') return L"AM4"; break; }
    }
    if (c.find(L"pentium") != S::npos || c.find(L"celeron") != S::npos) {
        for (size_t i = 0; i + 4 < c.size(); i++)
            if (c[i] == L'g' && iswdigit(c[i + 1]) && iswdigit(c[i + 2]) && iswdigit(c[i + 3]) && iswdigit(c[i + 4])) {
                wchar_t d0 = c[i + 1], d1 = c[i + 2];
                if (d0 == L'3') return L"LGA1150";
                if (d0 == L'4') return L"LGA1151";
                if (d0 == L'5') return d1 == L'9' ? L"LGA1200" : L"LGA1151";
                if (d0 == L'6') return L"LGA1200";
                if (d0 == L'7') return L"LGA1700";
            }
    }
    return L"";
}
// "Microsoft Windows 11 Enterprise 10.0.26200.8655 (Win11 25H2 2025 Update)" -> "Windows 11 25H2 26200.8655"
S osVersionBuild(const S& full, const S& productHint = L"") {
    size_t n = full.size();
    S build, before;
    for (size_t i = 0; i < n && build.empty(); i++) {            // номер сборки: четыре числа через точку, берём два последних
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
    S ver;                                                         // версия вида 25H2, 22H2, 21H1
    for (size_t i = 0; i + 3 < n && ver.empty(); i++)
        if (iswdigit(full[i]) && iswdigit(full[i + 1]) && towlower(full[i + 2]) == L'h' && iswdigit(full[i + 3]) &&
            (i == 0 || !iswalnum(full[i - 1])) && (i + 4 == n || !iswalnum(full[i + 4])))
            ver = full.substr(i, 4);
    for (auto& c : ver) c = towupper(c);
    S name = before.empty() ? trim(productHint) : before;          // «Windows 11» без «Microsoft» и редакции (Enterprise, Pro...)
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
    map<S, S> ataType;                       // нормализованная модель -> интерфейс из раздела ATA
    S sock1, sock2, sock3, sockAny, ataModel, osFull, osAlt;
    bool ataGot = false;
    while (getline(ss, line)) {
        S t = trim(line);
        if (t.empty()) continue;
        collectDdrTokens(t, ddrFound);                               // ищем DDR* во всех местах файла
        if (t.rfind(L"--------[", 0) == 0) {                        // раздел
            size_t a = t.find(L"[ "), b = t.find(L" ]");
            sect = (a != S::npos && b != S::npos) ? t.substr(a + 2, b - a - 2) : L"";
            sub.clear();
            continue;
        }
        if (t[0] == L'[' && t.back() == L']') {                       // подраздел
            sub = trim(t.substr(1, t.size() - 2));
            if (sect == L"Монитор") mons.push_back(Mon());
            ataModel.clear(); ataGot = false;
            if (sect == L"ATA") { S n, d; splitParen(sub, n, d); ataModel = normKey(n); }
            continue;
        }
        if (sect == L"ASPI") {                                        // "02  00  00  Дисковый накопитель  NVMe  Samsung SSD 980  FXO7"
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

        if (K(L"Тип разъёма") && sockAny.empty() && validSock(val)) sockAny = val;       // строка «Тип разъёма» в любом разделе

        // версия и сборка ОС: строка «Операционная система ... 10.0.26200.8655 (Win11 25H2 ...)» в любом разделе
        if (K(L"Операционная система") && osFull.empty() && !osVersionBuild(val).empty()) osFull = val;
        if (sect.rfind(L"Операционная система", 0) == 0 && osAlt.empty() && (K(L"Версия ОС") || K(L"Версия Windows") || K(L"Версия")) &&
            !osVersionBuild(val, L"x").empty()) osAlt = val;

        if (sect.rfind(L"Суммарная информация", 0) == 0) {
            if (K(L"Имя компьютера") && r[F_NAME].empty()) r[F_NAME] = val;
            else if (K(L"Операционная система") && r[F_OS].empty()) r[F_OS] = val;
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
            if (sub.rfind(L"Процессоры /", 0) == 0) {
                if (K(L"Тип разъёма") && sock2.empty() && validSock(val)) sock2 = val;
                if (K(L"Установка") && sock3.empty() && lower(val).rfind(L"socket", 0) == 0 && validSock(val.substr(6)))
                    sock3 = trim(val.substr(6));
            }
            if (sub.rfind(L"Устройства памяти /", 0) == 0) {
                if (K(L"Текущая частота") && r[F_RAMFREQ].empty()) r[F_RAMFREQ] = val;
                if (K(L"Размер") && wcstod(val.c_str(), nullptr) > 0) ramSlots++;          // занятый слот
            }
        } else if (sect.rfind(L"ЦП", 0) == 0) {                      // «Физическая информация о ЦП» / «Тип корпуса»
            if (K(L"Тип разъёма") && sock2.empty() && validSock(val)) sock2 = val;
            if (K(L"Тип корпуса") && sock1.empty() && validSock(val)) sock1 = val;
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
    for (auto& m : mons) { mm.push_back(m.model.empty() ? m.name : m.model); md.push_back(m.diag); ms.push_back(m.sn); }
    for (auto& d : disks) { dm.push_back(d.model); ds.push_back(d.size); di.push_back(resolveIface(d.iface, d.model, ataType, aspiNvme)); }
    r[F_OSBUILD] = osVersionBuild(!osFull.empty() ? osFull : osAlt, r[F_OS]);
    // Для всех процессоров приоритет отдаётся строке «Тип разъёма» (в подразделе процессора или в любом месте отчёта)
    r[F_SOCKET] = !sock2.empty() ? sock2 : !sockAny.empty() ? sockAny : !sock1.empty() ? sock1 : !sock3.empty() ? sock3 : socketFromCpu(r[F_CPU]);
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
S importReports() {
    error_code ec;
    if (!fs::is_directory(cfg.reports, ec)) return L"Папка репортов не найдена: " + cfg.reports;
    int added = 0, upd = 0, files = 0;
    for (auto& e : fs::directory_iterator(cfg.reports, ec)) {
        if (!e.is_regular_file()) continue;
        if (lower(e.path().extension().wstring()) != L".txt") continue;
        files++;
        Pc p = parseReport(e.path());
        if (p[F_NAME].empty()) {            // имя из файла report_ИМЯ_дата_время.txt
            S st = e.path().stem().wstring();
            auto parts = splitBy(st, L'_');
            p[F_NAME] = parts.size() >= 2 ? parts[1] : st;
        }
        int i = findByName(p[F_NAME]);
        if (i < 0) { db.push_back(p); added++; continue; }
        if (p[F_DATE] < db[i][F_DATE]) continue;
        for (int f = F_NAME + 1; f < NF; f++)
            if (f != F_PING && f != F_UPTIME && !p[f].empty()) db[i][f] = p[f];
        upd++;
    }
    sortDbByName();
    saveDb();
    return L"Импорт: файлов " + to_wstring(files) + L", добавлено " + to_wstring(added) +
           L", обновлено " + to_wstring(upd);
}

// ---------- импорт списка компьютеров из txt/csv ----------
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
int headerField(const S& h) {                        // заголовок столбца -> поле базы (или -1)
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
    return -1;
}
struct ListImport { int added = 0, updated = 0, skipped = 0; bool header = false; vector<S> newNames; };
// txt: по одному имени на строку. csv: если есть строка заголовков (Имя ПК, Ф.И.О., Подразделение, IP, Инв. номер...),
// то поля заполняются по заголовкам; без заголовков порядок столбцов: Имя ПК; Ф.И.О.; Подразделение; IP; Инв. номер.
ListImport importListFile(const fs::path& path) {
    ListImport res;
    S text = decode(readFile(path));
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
    for (size_t i = start; i < rows.size(); i++) {
        Pc p(NF);
        for (size_t c = 0; c < rows[i].size() && c < map.size(); c++)
            if (map[c] >= 0 && !rows[i][c].empty()) p[map[c]] = clean(rows[i][c]);
        S name = p[F_NAME];
        if (name.empty() || name[0] == L'#') { res.skipped++; continue; }
        int idx = findByName(name);
        if (idx < 0) { db.push_back(p); res.added++; res.newNames.push_back(name); continue; }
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

// Разбор даты/времени загрузки из строки "Время загрузки системы: 02.12.2026, 08:15:30" (или EN формата)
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
    if (nums[0] > 31) { year = nums[0]; mon = nums[1]; day = nums[2]; }            // YYYY-MM-DD
    else if (nums[1] > 12) { mon = nums[0]; day = nums[1]; year = nums[2]; }       // MM/DD/YYYY (EN)
    else { day = nums[0]; mon = nums[1]; year = nums[2]; }                         // DD.MM.YYYY (RU)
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

// Определение времени работы ПК:
// 1) PowerShell: $remotePC='<Имя ПК>'; (Get-Date) - (Get-CimInstance Win32_OperatingSystem -ComputerName $remotePC).LastBootupTime
// 2) Резервно через systeminfo /s <Имя ПК> по строке "Время загрузки системы:"
S queryPcUptime(const S& pcName) {
    S host = trim(pcName);
    if (!validHost(host)) return L"ошибка: неверное имя";

    // 1. PowerShell Get-CimInstance Win32_OperatingSystem
    S psScript = L"[Console]::OutputEncoding=[System.Text.Encoding]::UTF8; "
                 L"$remotePC='" + host + L"'; "
                 L"$u=(Get-Date)-(Get-CimInstance Win32_OperatingSystem -ComputerName $remotePC -ErrorAction Stop).LastBootupTime; "
                 L"'{0} дн. {1:D2}:{2:D2}:{3:D2}' -f $u.Days,$u.Hours,$u.Minutes,$u.Seconds";
    S psCmd = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"" + psScript + L"\"";
    S out;
    if (runHiddenCapture(psCmd, 20000, CP_UTF8, out)) {
        S res = clean(out);
        if (!res.empty() && lower(res).find(L"error") == S::npos && lower(res).find(L"exception") == S::npos)
            return res;
    }

    // 2. Поиск строки "Время загрузки системы:" в systeminfo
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
       ID_PING_SEL, ID_PING_ALL, ID_UPTIME_SEL, ID_EXPORT, ID_IMPORT_FILE, ID_SEARCH, ID_LIST, ID_SAVE, ID_ADD, ID_DEL, ID_INFO, ID_PROG, ID_HINT,
       ID_EDIT0 = 200 };   // ID_EDIT0 + номер поля ввода
const UINT WM_PING_PROGRESS = WM_APP + 1, WM_PING_DONE = WM_APP + 2,
           WM_REPORT_PROGRESS = WM_APP + 3, WM_REPORT_DONE = WM_APP + 4, WM_LOG = WM_APP + 5, WM_STATUS = WM_APP + 6,
           WM_UPTIME_PROGRESS = WM_APP + 7, WM_UPTIME_DONE = WM_APP + 8;
const int ID_LOGSTOP = 301, ID_LOGCLOSE = 302, ID_LOGCLEAR = 303, ID_CONSOLE = 304, ID_FOCUS_SEARCH = 401, ID_SELALL = 402,
          ID_COPY_ROW = 403, ID_COPY_CELL = 404, ID_OPEN_REPORT = 405;

// поля, вводимые руками (7 штук) + имя ПК: порядок = порядок в окне
static const int EDF[8] = {F_DEPT, F_FIO, F_POS, F_LOC, F_PHONE, F_INV, F_SERIAL, F_NAME};
static const wchar_t* EDL[8] = {L"Подразделение, код:", L"Ф.И.О.:", L"Должность:", L"Местоположение:",
                                L"Телефон:", L"Инвентарный №:", L"Серийный №:", L"Имя ПК:"};

HWND hMain, hList, hReports, hScript, hSearch, hInfo, hStatus, hEd[8], lblEd[8];
HWND lblRep, lblScr, lblSearch, grpEdit, grpInfo, chkConsole, lblHint, hProg;
HWND btnBrRep, btnBrScr, btnRunSel, btnRunAll, btnImport, btnPingSel, btnPingAll, btnUptimeSel, btnExport, btnImportFile, btnSave, btnAdd, btnDel;
HFONT gFont;
bool busy = false, inRefresh = false, sortAsc = true;
int sortCol = 0;
vector<int> view;   // строка списка -> индекс в db
int lastCol = 0;    // столбец ячейки, на которую нажимали последний раз

struct PingResult { vector<S> names; vector<char> ok; };
struct UptimeResult { vector<S> names; vector<S> uptimes; };
struct ReportResult { vector<S> failed; int okCount; };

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
    for (HWND h : {btnRunSel, btnRunAll, btnImport, btnPingSel, btnPingAll, btnUptimeSel, btnExport, btnImportFile, btnAdd, btnDel})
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
void onSelect() {
    auto sel = selectedRows();
    if (sel.empty()) {
        for (int i = 0; i < 8; i++) SetWindowTextW(hEd[i], L"");
        SetWindowTextW(hInfo, L"");
        return;
    }
    if (view[sel[0]] < 0 || view[sel[0]] >= (int)db.size()) return;
    const Pc& p = db[view[sel[0]]];
    for (int i = 0; i < 8; i++) SetWindowTextW(hEd[i], p[EDF[i]].c_str());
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
    for (size_t r = 0; r < view.size(); r++)
        if (lower(db[view[r]][F_NAME]) == lower(n)) {
            ListView_SetItemState(hList, (int)r, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(hList, (int)r, FALSE);
            return;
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
    MoveWindow(btnRunSel, 10, 76, 170, 28, TRUE);
    MoveWindow(btnRunAll, 185, 76, 130, 28, TRUE);
    MoveWindow(btnImport, 320, 76, 130, 28, TRUE);
    MoveWindow(btnPingSel, 455, 76, 125, 28, TRUE);
    MoveWindow(btnPingAll, 585, 76, 95, 28, TRUE);
    MoveWindow(btnUptimeSel, 685, 76, 135, 28, TRUE);
    MoveWindow(btnImportFile, 825, 76, 180, 28, TRUE);
    MoveWindow(btnExport, 1010, 76, 100, 28, TRUE);
    MoveWindow(lblSearch, m, 114, 48, 20, TRUE);
    MoveWindow(hSearch, 60, 110, 300, 24, TRUE);
    MoveWindow(chkConsole, 375, 112, 175, 22, TRUE);
    MoveWindow(lblHint, 560, 106, w - 570, 32, TRUE);
    int panelH = 172, listY = 142, statusH = 22;
    int listH = h - listY - panelH - statusH - 14;
    if (listH < 80) listH = 80;
    MoveWindow(hList, m, listY, w - 2 * m, listH, TRUE);
    int py = listY + listH + 6;
    MoveWindow(grpEdit, m, py, 740, panelH, TRUE);
    for (int i = 0; i < 8; i++) {
        int col = i / 4, row = i % 4;
        int y = py + 22 + row * 28;
        int lx = col ? 395 : 22, lw = col ? 105 : 150, exx = col ? 505 : 175, ew2 = col ? 235 : 195;
        MoveWindow(lblEd[i], lx, y + 3, lw, 20, TRUE);
        MoveWindow(hEd[i], exx, y, ew2, 24, TRUE);
    }
    MoveWindow(btnSave, 22, py + 136, 130, 28, TRUE);
    MoveWindow(btnAdd, 160, py + 136, 130, 28, TRUE);
    MoveWindow(btnDel, 298, py + 136, 130, 28, TRUE);
    MoveWindow(grpInfo, 760, py, w - 770, panelH, TRUE);
    MoveWindow(hInfo, 770, py + 18, w - 790, panelH - 28, TRUE);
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
    if (GetWindowTextLengthW(hLogEdit) > 2000000) {          // не даём журналу расти бесконечно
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
        ShowWindow(hw, SW_HIDE);      // содержимое сохраняется до следующего запуска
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

// ---- запуск скрипта: окно журнала (stdout через pipe, stdin = NUL) или обычное окно консоли ----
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
    CloseHandle(job);   // добивает оставшиеся процессы (PsE, aida64 и т.д.)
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
        // в режиме журнала передаём /q: скрипт не делает pause
        S cmd = L"cmd.exe /s /c \"\"" + script + L"\" \"" + hosts[i] + L"\"" + (console ? L"" : L" /q") + L"\"";
        post(L"Папка: " + dir + L"\r\nКоманда: " + cmd + L"\r\n\r\n");
        string all;
        int lastStep = 0;
        auto onOut = [&](const string& b) {
            all += b;
            size_t sp = all.rfind("Step ");               // «Step 3/6» из report.cmd -> прогресс внутри ПК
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
        if (why.empty() && all.find("PING ERROR") != string::npos) why = L"нет ответа на ping";      // старый report.cmd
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
    S msg = importReports();
    refreshList();
    setStatus(msg);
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
    setBusy(true);
    setStatus(L"Ping: 0 / " + to_wstring(names.size()));
    setProgress(0, names.size());
    thread(pingWorker, hMain, names, ips).detach();
}
void doUptime() {
    vector<S> names;
    for (int r : selectedRows()) names.push_back(db[view[r]][F_NAME]);
    if (names.empty()) { info(L"Выберите компьютеры в списке."); return; }
    setBusy(true);
    setStatus(L"Время работы ПК: 0 / " + to_wstring(names.size()));
    setProgress(0, names.size());
    thread(uptimeWorker, hMain, names).detach();
}
void doSave() {
    auto sel = selectedRows();
    if (sel.empty()) { info(L"Выберите компьютер в списке."); return; }
    Pc& p = db[view[sel[0]]];
    for (int i = 0; i < 7; i++) p[EDF[i]] = clean(getText(hEd[i]));
    saveDb();
    S n = p[F_NAME];
    refreshList();
    selectByName(n);
    setStatus(L"Сохранено: " + n);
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
        mk2(L"STATIC", L"Имя компьютера (hostname):", 0, 12, 12, 300, 20, 0);
        c->edit = mk2(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 12, 36, 300, 24, 100, WS_EX_CLIENTEDGE);   // id не должен совпадать с IDOK/IDCANCEL
        mk2(L"BUTTON", L"Добавить", BS_DEFPUSHBUTTON | WS_TABSTOP, 60, 74, 120, 28, IDOK);
        mk2(L"BUTTON", L"Отмена", BS_PUSHBUTTON | WS_TABSTOP, 192, 74, 120, 28, IDCANCEL);
        SetFocus(c->edit);
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wp) != BN_CLICKED) return 0;          // уведомления поля ввода (фокус, изменение) игнорируем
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
    int ex = findByName(n);
    if (ex >= 0) {
        SetWindowTextW(hSearch, L"");
        refreshList();
        selectByName(db[ex][F_NAME]);
        info(L"Компьютер «" + db[ex][F_NAME] + L"» уже есть в базе.");
        return;
    }
    Pc p(NF);
    p[F_NAME] = n;
    db.push_back(p);
    sortDbByName();
    saveDb();
    SetWindowTextW(hSearch, L"");
    refreshList();
    selectByName(n);
    SetFocus(hEd[1]);                       // сразу можно вводить Ф.И.О. и остальные данные
    setStatus(L"Добавлен: " + n + L". Снимается репорт...");
    startReport({n});                       // репорт запускается сразу после добавления
}
// ---- контекстное меню списка и равноценные действия (Ctrl+C - ячейка, Ctrl+Shift+C - строка, Ctrl+P, Ctrl+Enter, двойной щелчок) ----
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
vector<int> selectedDb() {                          // индексы выбранных записей в db
    vector<int> v;
    for (int r : selectedRows())
        if (r >= 0 && r < (int)view.size() && view[r] >= 0 && view[r] < (int)db.size()) v.push_back(view[r]);
    return v;
}
bool hitCell(POINT screenPt, int& row, int& col) {   // какая ячейка списка под точкой
    LVHITTESTINFO ht{};
    ht.pt = screenPt;
    ScreenToClient(hList, &ht.pt);
    ListView_SubItemHitTest(hList, &ht);
    row = ht.iItem;
    col = ht.iSubItem;
    return row >= 0;
}
void doCopyRow() {                                   // вся строка: значения всех столбцов через табуляцию (вставляется в Excel)
    S t;
    auto sel = selectedDb();
    for (int i : sel) {
        for (int f = 0; f < NF; f++) t += (f ? L"\t" : L"") + clean(db[i][f]);
        t += L"\r\n";
    }
    if (sel.empty()) return;
    if (setClipboard(t)) setStatus(L"Скопировано строк: " + to_wstring(sel.size()));
}
void doCopyCell() {                                  // содержимое ячейки выбранного столбца (по одной строке на запись)
    int col = (lastCol >= 0 && lastCol < NF) ? lastCol : 0;
    S t;
    auto sel = selectedDb();
    for (size_t k = 0; k < sel.size(); k++) t += (k ? L"\r\n" : L"") + db[sel[k]][col];
    if (sel.empty()) return;
    if (setClipboard(t)) setStatus(L"Скопировано: «" + S(LBL[col]) + L"»");
}
void doOpenReport() {                                // открыть файл репорта в программе по умолчанию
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
    if (pt.x == -1 && pt.y == -1) {                  // вызвано клавишей «меню» / Shift+F10
        int r = ListView_GetNextItem(hList, -1, LVNI_SELECTED);
        RECT rc{};
        if (r >= 0 && ListView_GetItemRect(hList, r, &rc, LVIR_BOUNDS)) { pt.x = rc.left + 20; pt.y = rc.bottom; ClientToScreen(hList, &pt); }
        else GetCursorPos(&pt);
    } else if (hitCell(pt, row, col)) {
        if (col >= 0 && col < NF) lastCol = col;
        if (!(ListView_GetItemState(hList, row, LVIS_SELECTED) & LVIS_SELECTED)) {   // щелчок вне выделения - выбираем эту строку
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
    AppendMenuW(mn, MF_STRING | (hasFile ? 0 : MF_GRAYED), ID_OPEN_REPORT, L"Открыть файл репорта\tCtrl+Enter");
    UINT cmd = (UINT)TrackPopupMenu(mn, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hMain, nullptr);
    DestroyMenu(mn);
    if (cmd) SendMessageW(hMain, WM_COMMAND, MAKEWPARAM(cmd, 0), 0);
}
void doImportFile() {
    wchar_t fn[MAX_PATH] = L"";
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = hMain;
    o.lpstrFilter = L"Списки компьютеров (*.txt;*.csv)\0*.txt;*.csv\0Все файлы\0*.*\0";
    o.lpstrFile = fn; o.nMaxFile = MAX_PATH;
    o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return;
    ListImport r = importListFile(fn);
    SetWindowTextW(hSearch, L"");
    refreshList();
    S msg = L"Из файла: добавлено " + to_wstring(r.added) + L", обновлено " + to_wstring(r.updated) +
            L", пропущено " + to_wstring(r.skipped) + (r.header ? L" (поля заполнены по заголовкам столбцов)" : L"");
    setStatus(msg);
    if (r.newNames.empty()) { info(msg); return; }
    S q = msg + L"\n\nСнять репорт для новых компьютеров (" + to_wstring(r.newNames.size()) + L") сейчас?";
    if (MessageBoxW(hMain, q.c_str(), L"pcbase", MB_YESNO | MB_ICONQUESTION) == IDYES) startReport(r.newNames);
}
void doDel() {
    auto sel = selectedRows();
    if (sel.empty()) { info(L"Выберите компьютеры в списке."); return; }
    S q = L"Удалить записей: " + to_wstring(sel.size()) + L"?";
    if (MessageBoxW(hMain, q.c_str(), L"pcbase", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    set<S> names;                                  // запоминаем имена, а не индексы
    for (int r : sel)
        if (r >= 0 && r < (int)view.size() && view[r] >= 0 && view[r] < (int)db.size()) names.insert(lower(db[view[r]][F_NAME]));
    inRefresh = true;                              // индексы списка устареют - сначала очищаем его
    ListView_DeleteAllItems(hList);
    view.clear();
    inRefresh = false;
    db.erase(remove_if(db.begin(), db.end(), [&](const Pc& p) { return names.count(lower(p[F_NAME])) > 0; }), db.end());
    saveDb();
    refreshList();
    setStatus(L"Удалено записей: " + to_wstring(names.size()));
}
void doExport() {
    wchar_t fn[MAX_PATH] = L"pcbase.csv";
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = hMain;
    o.lpstrFilter = L"CSV (*.csv)\0*.csv\0";
    o.lpstrFile = fn; o.nMaxFile = MAX_PATH;
    o.lpstrDefExt = L"csv";
    o.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&o)) return;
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
    ofstream f{fs::path(fn), ios::binary};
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
        grpEdit = mk(L"BUTTON", L"Данные, вводимые вручную", BS_GROUPBOX, 0);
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
        btnExport = mkBtn(L"Экспорт CSV", ID_EXPORT);
        btnImportFile = mkBtn(L"Импорт списка (txt/csv)...", ID_IMPORT_FILE);
        chkConsole = mk(L"BUTTON", L"Репорт в окне консоли", BS_AUTOCHECKBOX | WS_TABSTOP, ID_CONSOLE);
        lblSearch = mkLbl(L"Поиск:");
        hSearch = mkEdit(ID_SEARCH);
        lblHint = mk(L"STATIC", L"Del удалить · Ins/Ctrl+N добавить · Ctrl+F поиск · Ctrl+S сохранить · Ctrl+R репорт · Ctrl+P ping · F5 импорт · Ctrl+C копировать ячейку · Ctrl+Shift+C строку · Ctrl+Enter или двойной щелчок - открыть репорт · правая кнопка - меню", SS_RIGHT, ID_HINT);
        for (int i = 0; i < 8; i++) { lblEd[i] = mkLbl(EDL[i]); hEd[i] = mkEdit(ID_EDIT0 + i); }
        SendMessageW(hEd[7], EM_SETREADONLY, TRUE, 0);   // имя меняется только через «Добавить ПК...»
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
        return 0;
    }
    case WM_SIZE:
        layout(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize.x = 1250;
        mm->ptMinTrackSize.y = 620;
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (id == ID_SEARCH) { if (code == EN_CHANGE && !inRefresh) refreshList(); return 0; }
        if (code != BN_CLICKED && code != 1) break;            // 0 = кнопка, 1 = горячая клавиша
        if (busy && id != ID_BROWSE_REP && id != ID_BROWSE_SCR && id != ID_SAVE && id != IDOK && id != IDCANCEL &&
            id != ID_FOCUS_SEARCH && id != ID_SELALL && id != ID_COPY_ROW && id != ID_COPY_CELL && id != ID_OPEN_REPORT) return 0;
        switch (id) {
        case ID_BROWSE_REP: { S s = browseFolder(); if (!s.empty()) SetWindowTextW(hReports, s.c_str()); break; }
        case ID_BROWSE_SCR: {
            S s = browseScript();
            if (s.empty()) break;
            SetWindowTextW(hScript, s.c_str());
            // скрипт копирует репорты в папку report рядом с собой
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
        case ID_EXPORT: doExport(); break;
        case ID_IMPORT_FILE: doImportFile(); break;
        case ID_COPY_CELL: {                           // Ctrl+C: в списке - ячейка, в полях ввода - обычное копирование текста
            HWND f = GetFocus();
            if (f && f != hList) SendMessageW(f, WM_COPY, 0, 0); else doCopyCell();
            break;
        }
        case ID_COPY_ROW: doCopyRow(); break;                    // Ctrl+Shift+C: вся строка
        case ID_OPEN_REPORT: doOpenReport(); break;
        case ID_FOCUS_SEARCH: SetFocus(hSearch); SendMessageW(hSearch, EM_SETSEL, 0, -1); break;
        case ID_SELALL: {
            HWND f = GetFocus();
            if (f == hList) { inRefresh = true; ListView_SetItemState(hList, -1, LVIS_SELECTED, LVIS_SELECTED); inRefresh = false; onSelect(); }
            else if (f) SendMessageW(f, EM_SETSEL, 0, -1);
            break;
        }
        case IDOK: {                                   // Enter
            HWND f = GetFocus();
            if (f == hList) { if (!selectedRows().empty()) SetFocus(hEd[1]); }
            else if (f == hSearch) SetFocus(hList);
            else for (int i = 0; i < 7; i++) if (f == hEd[i]) { doSave(); break; }
            break;
        }
        case IDCANCEL:                                 // Esc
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
            if (hitCell(pt, r, c) && c >= 0 && c < NF) lastCol = c;                 // запоминаем ячейку для «Скопировать ячейку»
            if (nm->code == NM_DBLCLK && r >= 0) PostMessageW(hw, WM_COMMAND, MAKEWPARAM(ID_OPEN_REPORT, 0), 0);   // двойной щелчок - открыть репорт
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
        for (size_t k = 0; k < r->names.size(); k++) {
            int i = findByName(r->names[k]);
            if (i >= 0) db[i][F_PING] = (r->ok[k] ? L"online " : L"offline ") + t;
            (r->ok[k] ? on : off)++;
        }
        delete r;
        saveDb();
        setBusy(false);
        refreshList();
        setStatus(L"Ping завершён. Доступно: " + to_wstring(on) + L", недоступно: " + to_wstring(off));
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
        setStatus(L"Время работы ПК обновлено: " + to_wstring(total));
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
        WINDOWPLACEMENT pl{};
        pl.length = sizeof pl;
        if (GetWindowPlacement(hw, &pl)) {                // размер/положение в обычном (не развёрнутом) состоянии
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
    SetCurrentDirectoryW(fs::path(exe).parent_path().c_str());   // ini и база лежат рядом с exe

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc >= 4 && S(argv[1]) == L"--dump") {                  // отладка: pcbase.exe --dump репорт.txt вывод.txt
        Pc p = parseReport(argv[2]);
        S t;
        for (int f = 0; f < NF; f++) t += S(LBL[f]) + L": " + p[f] + L"\r\n";
        ofstream o(argv[3], ios::binary);
        o << toUtf8(t);
        return 0;
    }

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    CoInitializeEx(0, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX ic{sizeof ic, ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&ic);
    loadCfg();
    if (!openDb()) {
        MessageBoxW(0, L"Не удалось открыть базу данных pcbase.sqlite3 рядом с программой.\nПроверьте права на запись в папку.",
                    L"pcbase", MB_ICONERROR);
        return 1;
    }
    loadDb();
    migrateOldTsv();            // перенос данных из старого pcbase.tsv, если он есть

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(0, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PcBaseWnd";
    wc.hIcon = LoadIcon(0, IDI_APPLICATION);
    RegisterClassW(&wc);

    int x = CW_USEDEFAULT, y = CW_USEDEFAULT, w = 1320, h = 760;     // размер окна как при последнем закрытии
    if (cfg.winW >= 1250 && cfg.winH >= 620) {
        w = cfg.winW; h = cfg.winH;
        RECT rc = {cfg.winX, cfg.winY, cfg.winX + cfg.winW, cfg.winY + cfg.winH};
        if (MonitorFromRect(&rc, MONITOR_DEFAULTTONULL)) { x = cfg.winX; y = cfg.winY; }   // не выходим за пределы экранов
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
        if (GetActiveWindow() == hw && TranslateAcceleratorW(hw, hAcc, &m)) continue;   // Ctrl+..., F5
        if (IsDialogMessageW(hw, &m)) continue;                                         // Tab, Shift+Tab, Enter, Esc
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    sqlite3_close(gdb);
    return 0;
}
