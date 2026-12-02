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
       F_NAME, F_CPU, F_SOCKET, F_MB, F_RAMTYPE, F_RAMSIZE, F_RAMFREQ, F_RAMSLOTS,
       F_DISKCNT, F_DISKIF, F_DISKMODEL, F_DISKSIZE, F_GPU, F_VRAM,
       F_MONMODEL, F_MONDIAG, F_MONSN, F_OS, F_OSBUILD,                           // из репорта
       F_IP, F_PING, F_DATE, F_FILE, NF };
static const wchar_t* LBL[NF] = {L"Подразделение, код", L"Ф.И.О.", L"Должность", L"Местоположение",
    L"Телефон", L"Инв. №", L"Серийный №", L"Имя ПК", L"Процессор", L"Сокет", L"Материнская плата",
    L"ОЗУ: тип", L"ОЗУ: объём", L"ОЗУ: частота", L"ОЗУ: занято слотов", L"Диски: кол-во", L"Диски: подключение",
    L"Диски: модель", L"Диски: объём", L"Видеокарта: модель", L"Видеокарта: память",
    L"Монитор: модель", L"Монитор: диагональ", L"Монитор: сер. №", L"ОС", L"Версия и сборка ОС",
    L"IP-адрес", L"Последний ping", L"Дата репорта", L"Файл репорта"};
static const int COLW[NF] = {170, 150, 120, 140, 110, 90, 100, 110, 200, 80, 220, 70, 80, 90, 90, 80, 150,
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
static const char* COLN[NF] = {"dept", "fio", "pos", "loc", "phone", "inv", "serial", "name", "cpu", "socket",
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
        auto addOsBuild = [&](const Pc& q) {               // v3 -> текущий формат: новый столбец после «ОС»
            Pc n(NF);
            for (int k = 0; k < NF - 1; k++) n[k <= F_OS ? k : k + 1] = q[k];
            return n;
        };
        if (ver == 3) { p.resize(NF - 1); out.push_back(addOsBuild(p)); continue; }
        if (ver == 2) {
            p.resize(NF - 2);
            Pc q(NF - 1);
            for (int k = 0; k < NF - 2; k++) q[k <= F_RAMFREQ ? k : k + 1] = p[k];
            out.push_back(addOsBuild(q));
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
