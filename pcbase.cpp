// pcbase.cpp - база компьютеров из репортов AIDA64, графический интерфейс (Win32, C++17)
// Сборка: см. .github/workflows/build.yml
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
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
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <sqlite3.h>

using namespace std;
namespace fs = std::filesystem;
typedef wstring S;

enum { F_DEPT, F_FIO, F_POS, F_LOC, F_PHONE, F_INV, F_SERIAL,          // вводятся вручную
       F_NAME, F_CPU, F_SOCKET, F_MB, F_RAMTYPE, F_RAMSIZE, F_RAMFREQ, F_RAMSLOTS,
       F_DISKCNT, F_DISKIF, F_DISKMODEL, F_DISKSIZE, F_GPU, F_VRAM,
       F_MONMODEL, F_MONDIAG, F_MONSN, F_OS,                           // из репорта
       F_IP, F_PING, F_DATE, F_FILE, NF };
static const wchar_t* LBL[NF] = {L"Подразделение, код", L"Ф.И.О.", L"Должность", L"Местоположение",
    L"Телефон", L"Инв. №", L"Серийный №", L"Имя ПК", L"Процессор", L"Сокет", L"Материнская плата",
    L"ОЗУ: тип", L"ОЗУ: объём", L"ОЗУ: частота", L"ОЗУ: занято слотов", L"Диски: кол-во", L"Диски: подключение",
    L"Диски: модель", L"Диски: объём", L"Видеокарта: модель", L"Видеокарта: память",
    L"Монитор: модель", L"Монитор: диагональ", L"Монитор: сер. №", L"ОС",
    L"IP-адрес", L"Последний ping", L"Дата репорта", L"Файл репорта"};
static const int COLW[NF] = {170, 150, 120, 140, 110, 90, 100, 110, 200, 80, 220, 70, 80, 90, 90, 80, 150,
    300, 150, 200, 100, 150, 90, 120, 220, 110, 150, 120, 220};
typedef vector<S> Pc;

struct Config { S reports = L"report", script = L"report.cmd", db = L"pcbase.sqlite"; } cfg;
static const wchar_t* INI = L"pcbase.ini";
vector<Pc> db;

// ---------- утилиты ----------
S lower(S s) { if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size()); return s; }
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
        else if (k == L"db") cfg.db = v;
    }
}
void saveCfg() {
    S t = L"reports=" + cfg.reports + L"\nscript=" + cfg.script + L"\ndb=" + cfg.db + L"\n";
    ofstream f(INI, ios::binary);
    f << toUtf8(t);
}

// ---------- база SQLite ----------
static const wchar_t* DBMARK = L"#pcbase v3";
// SQLite-файл всегда располагается рядом с исполняемым файлом pcbase.exe.
// Если в pcbase.ini задан относительный путь к БД, он также считается
// относительно каталога программы, а не текущего рабочего каталога.
fs::path executableDirectory() {
    vector<wchar_t> path(32768);
    DWORD length = GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size());
    if (length == 0 || length >= path.size()) return fs::current_path();
    return fs::path(wstring(path.data(), length)).parent_path();
}
fs::path databasePath() {
    fs::path path(cfg.db);
    if (path.is_relative()) path = executableDirectory() / path;
    return path.lexically_normal();
}
string dbPathUtf8() { return toUtf8(databasePath().wstring()); }
void loadDb() {
    db.clear(); sqlite3* sql=nullptr;
    if(sqlite3_open(dbPathUtf8().c_str(), &sql)!=SQLITE_OK) { if(sql) sqlite3_close(sql); return; }
    string create="CREATE TABLE IF NOT EXISTS computers (id INTEGER PRIMARY KEY AUTOINCREMENT";
    for(int i=0;i<NF;i++) create += ", f"+to_string(i)+" TEXT NOT NULL DEFAULT ''";
    create += ")"; sqlite3_exec(sql,create.c_str(),nullptr,nullptr,nullptr);
    string query="SELECT "; for(int i=0;i<NF;i++){if(i)query+=",";query+="f"+to_string(i);} query+=" FROM computers ORDER BY id";
    sqlite3_stmt* st=nullptr;
    if(sqlite3_prepare_v2(sql,query.c_str(),-1,&st,nullptr)==SQLITE_OK){
      while(sqlite3_step(st)==SQLITE_ROW){Pc p(NF);for(int i=0;i<NF;i++){const unsigned char* v=sqlite3_column_text(st,i);if(v)p[i]=decode(string((const char*)v));}db.push_back(p);}
      sqlite3_finalize(st);
    }
    sqlite3_close(sql);
}
void saveDb() {
    sqlite3* sql=nullptr; if(sqlite3_open(dbPathUtf8().c_str(),&sql)!=SQLITE_OK){if(sql)sqlite3_close(sql);return;}
    string create="CREATE TABLE IF NOT EXISTS computers (id INTEGER PRIMARY KEY AUTOINCREMENT";
    for(int i=0;i<NF;i++)create+=", f"+to_string(i)+" TEXT NOT NULL DEFAULT ''"; create+=")";
    sqlite3_exec(sql,create.c_str(),nullptr,nullptr,nullptr); sqlite3_exec(sql,"BEGIN IMMEDIATE",nullptr,nullptr,nullptr);
    sqlite3_exec(sql,"DELETE FROM computers",nullptr,nullptr,nullptr);
    string q="INSERT INTO computers ("; for(int i=0;i<NF;i++){if(i)q+=",";q+="f"+to_string(i);} q+=") VALUES (";for(int i=0;i<NF;i++){if(i)q+=",";q+="?";}q+=")";
    sqlite3_stmt* st=nullptr; if(sqlite3_prepare_v2(sql,q.c_str(),-1,&st,nullptr)==SQLITE_OK){
      for(auto&p:db){sqlite3_reset(st);sqlite3_clear_bindings(st);for(int i=0;i<NF;i++){string v=toUtf8(clean(p[i]));sqlite3_bind_text(st,i+1,v.c_str(),-1,SQLITE_TRANSIENT);}sqlite3_step(st);}sqlite3_finalize(st);}
    sqlite3_exec(sql,"COMMIT",nullptr,nullptr,nullptr);sqlite3_close(sql);
}
int findByName(const S& n) { S ln=lower(n);for(size_t i=0;i<db.size();i++)if(lower(db[i][F_NAME])==ln)return (int)i;return -1; }
void sortDbByName() { sort(db.begin(),db.end(),[](const Pc&a,const Pc&b){return lower(a[F_NAME])<lower(b[F_NAME]);}); }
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
bool has(const S& hay, const wchar_t* needle) { return lower(hay).find(lower(needle)) != S::npos; }
S joinList(const vector<S>& v) {
    S r;
    for (auto& x : v) if (!x.empty()) r += (r.empty() ? L"" : L"; ") + x;
    return r;
}
S ramGb(const S& v) {   // "16128 МБ" -> "16 ГБ"
    double n = wcstod(v.c_str(), nullptr);
    if (has(v, L"МБ") || has(v, L"MB")) return to_wstring((long)((n + 512) / 1024)) + L" ГБ";
    return v;
}
S diskIface(const S& part) {
    if (has(part, L"nvme") || has(part, L"pci")) return L"M.2 (NVMe)";
    if (has(part, L"sata")) return L"SATA";
    return part;
}
struct Mon { S model, name, diag, sn; };

Pc parseReport(const fs::path& path) {
    Pc r(NF);
    wistringstream ss(decode(readFile(path))); S line;
    S sect, sub, grp;
    int ramSlots = 0;
    vector<S> gpuM, gpuV, dM, dS, dI;
    vector<Mon> mons;
    while (getline(ss, line)) {
        S t = trim(line);
        if (t.empty()) continue;
        if (t.rfind(L"--------[", 0) == 0) {                        // раздел
            size_t a = t.find(L"[ "), b = t.find(L" ]");
            sect = (a != S::npos && b != S::npos) ? t.substr(a + 2, b - a - 2) : L"";
            sub.clear();
            grp.clear();
            continue;
        }
        if (t[0] == L'[' && t.back() == L']') {                       // подраздел
            sub = trim(t.substr(1, t.size() - 2));
            if (sect == L"Монитор") mons.push_back(Mon());
            continue;
        }
        size_t a = line.find_first_not_of(L" \t|");
        S l2 = trim(line.substr(a));
        size_t g = l2.find(L'\t'), g2 = l2.find(L"  ");
        if (g == S::npos || (g2 != S::npos && g2 < g)) g = g2;
        if (g == S::npos) {                                         // заголовок группы вида «Физическая информация о ЦП:»
            if (!l2.empty() && l2.back() == L':') grp = trim(l2.substr(0, l2.size() - 1));
            continue;
        }
        S key = lower(trim(l2.substr(0, g))), val = clean(l2.substr(g));
        if (val.empty()) continue;
        auto K = [&](const wchar_t* k) { return key == lower(k); };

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
                r[F_RAMTYPE] = sp == S::npos ? d : d.substr(0, sp);     // "DDR5 SDRAM" -> "DDR5"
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
                dM.push_back(n); dS.push_back(size); dI.push_back(iface);
            }
        } else if (sect == L"DMI") {
            if (sub.rfind(L"Устройства памяти /", 0) == 0 && K(L"Текущая частота") && r[F_RAMFREQ].empty()) r[F_RAMFREQ] = val;
            if (sub.rfind(L"Устройства памяти /", 0) == 0 && K(L"Размер") && wcstod(val.c_str(), nullptr) > 0) ramSlots++;   // занятый слот
        } else if (sect == L"ЦП") {                                  // сокет: «Физическая информация о ЦП» / «Тип корпуса»
            if (grp.rfind(L"Физическая информация", 0) == 0 && K(L"Тип корпуса") && r[F_SOCKET].empty()) r[F_SOCKET] = val;
        } else if (sect == L"Монитор" && !mons.empty()) {
            Mon& m = mons.back();
            if (K(L"Модель")) m.model = val;
            else if (K(L"Имя монитора")) m.name = val;
            else if (K(L"Серийный номер")) m.sn = val;
            else if (K(L"Макс. видимая область экрана")) {
                size_t p = val.rfind(L'(');
                if (p != S::npos && val.back() == L')') m.diag = val.substr(p + 1, val.size() - p - 2);
            }
        }
    }
    vector<S> mm, md, ms;
    for (auto& m : mons) { mm.push_back(m.model.empty() ? m.name : m.model); md.push_back(m.diag); ms.push_back(m.sn); }
    if (ramSlots > 0) r[F_RAMSLOTS] = to_wstring(ramSlots);
    r[F_GPU] = joinList(gpuM);
    r[F_VRAM] = joinList(gpuV);
    r[F_DISKCNT] = dM.empty() ? L"" : to_wstring(dM.size());
    r[F_DISKMODEL] = joinList(dM);
    r[F_DISKSIZE] = joinList(dS);
    r[F_DISKIF] = joinList(dI);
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
            if (f != F_PING && !p[f].empty()) db[i][f] = p[f];
        upd++;
    }
    sortDbByName();
    saveDb();
    return L"Импорт: файлов " + to_wstring(files) + L", добавлено " + to_wstring(added) +
           L", обновлено " + to_wstring(upd);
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

// ---------- GUI ----------
enum { ID_REPORTS = 101, ID_BROWSE_REP, ID_SCRIPT, ID_BROWSE_SCR, ID_RUN_SEL, ID_RUN_ALL, ID_IMPORT,
       ID_PING_SEL, ID_PING_ALL, ID_EXPORT, ID_SEARCH, ID_LIST, ID_SAVE, ID_ADD, ID_DEL, ID_INFO, ID_IMPORT_LIST,
       ID_EDIT0 = 200 };   // ID_EDIT0 + номер поля ввода
const UINT WM_PING_PROGRESS = WM_APP + 1, WM_PING_DONE = WM_APP + 2,
           WM_REPORT_PROGRESS = WM_APP + 3, WM_REPORT_DONE = WM_APP + 4, WM_LOG = WM_APP + 5;
const int ID_LOGSTOP = 301, ID_LOGCLOSE = 302, ID_LOGCLEAR = 303, ID_CONSOLE = 304;

// поля, вводимые руками (7 штук) + имя ПК: порядок = порядок в окне
static const int EDF[8] = {F_DEPT, F_FIO, F_POS, F_LOC, F_PHONE, F_INV, F_SERIAL, F_NAME};
static const wchar_t* EDL[8] = {L"Подразделение, код:", L"Ф.И.О.:", L"Должность:", L"Местоположение:",
                                L"Телефон:", L"Инвентарный №:", L"Серийный №:", L"Имя ПК:"};

HWND hMain, hList, hReports, hScript, hSearch, hInfo, hStatus, hEd[8], lblEd[8];
HWND lblRep, lblScr, lblSearch, grpEdit, grpInfo, chkConsole;
HWND btnBrRep, btnBrScr, btnRunSel, btnRunAll, btnImport, btnPingSel, btnPingAll, btnExport, btnSave, btnAdd, btnDel, btnImportList;
HFONT gFont;
bool busy = false, inRefresh = false, sortAsc = true;
int sortCol = 0;
vector<int> view;   // строка списка -> индекс в db

struct PingResult { vector<S> names; vector<char> ok; };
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
void setBusy(bool b) {
    busy = b;
    for (HWND h : {btnRunSel, btnRunAll, btnImport, btnPingSel, btnPingAll, btnExport, btnAdd, btnDel, btnImportList})
        EnableWindow(h, !b);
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
    for (int r : selectedRows()) keep.push_back(db[view[r]][F_NAME]);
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
    MoveWindow(btnRunAll, 185, 76, 140, 28, TRUE);
    MoveWindow(btnImport, 330, 76, 140, 28, TRUE);
    MoveWindow(btnPingSel, 475, 76, 130, 28, TRUE);
    MoveWindow(btnPingAll, 610, 76, 100, 28, TRUE);
    MoveWindow(btnExport, 715, 76, 110, 28, TRUE);
    MoveWindow(btnImportList, 830, 76, 150, 28, TRUE);
    MoveWindow(chkConsole, 985, 80, 170, 22, TRUE);
    MoveWindow(lblSearch, w - 250, 82, 45, 20, TRUE);
    MoveWindow(hSearch, w - 200, 78, 190, 24, TRUE);
    int panelH = 172, listY = 112, statusH = 22;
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
    MoveWindow(hStatus, m, h - statusH - 2, w - 2 * m, statusH, TRUE);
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
bool validHost(const S& h) {
    if (h.empty()) return false;
    for (wchar_t c : h) if (!(iswalnum(c) || c == L'.' || c == L'-' || c == L'_')) return false;
    return true;
}

void reportWorker(HWND hw, S script, S dir, vector<S> hosts, bool console) {
    auto* res = new ReportResult{{}, 0};
    auto post = [&](const S& t) { PostMessageW(hw, WM_LOG, 0, (LPARAM)new S(t)); };
    for (size_t i = 0; i < hosts.size() && !stopFlag; i++) {
        PostMessageW(hw, WM_REPORT_PROGRESS, (WPARAM)i, (LPARAM)hosts.size());
        post(L"\r\n========== [" + timeStr() + L"] " + to_wstring(i + 1) + L"/" + to_wstring(hosts.size()) + L"  " + hosts[i] + L" ==========\r\n");
        if (!validHost(hosts[i])) { res->failed.push_back(hosts[i] + L": недопустимое имя"); post(L"Недопустимое имя ПК, пропуск\r\n"); continue; }
        // в режиме журнала передаём /q: скрипт не делает pause
        S cmd = L"cmd.exe /s /c \"\"" + script + L"\" \"" + hosts[i] + L"\"" + (console ? L"" : L" /q") + L"\"";
        post(L"Папка: " + dir + L"\r\nКоманда: " + cmd + L"\r\n\r\n");
        string all;
        auto onOut = [&](const string& b) {
            all += b;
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
            case 3: why = L"не удалось скопировать папку aida64"; break;
            case 4: why = L"не найден PsE.exe"; break;
            case 5: why = L"репорт не появился на ПК"; break;
            default: why = L"ошибка, код " + to_wstring(rr.code);
        }
        if (why.empty() && all.find("PING ERROR") != string::npos) why = L"нет ответа на ping";      // старый report.cmd
        if (why.empty() && all.find("SHARE ERROR") != string::npos) why = L"нет доступа к admin$";
        if (why.empty()) { res->okCount++; post(L"\r\n[" + timeStr() + L"] ГОТОВО: " + hosts[i] + L"\r\n"); }
        else { res->failed.push_back(hosts[i] + L": " + why); post(L"\r\n[" + timeStr() + L"] ОШИБКА: " + hosts[i] + L" - " + why + L"\r\n"); }
    }
    PostMessageW(hw, WM_REPORT_DONE, 0, (LPARAM)res);
}
void pingWorker(HWND hw, vector<S> names, vector<S> ips) {
    size_t n = names.size();
    auto* out = new PingResult{names, vector<char>(n, 0)};
    for (size_t a = 0; a < n; a += 16) {
        size_t b = min(n, a + 16);
        vector<future<bool>> fu;
        for (size_t k = a; k < b; k++)
            fu.push_back(async(launch::async, [&names, &ips, k]() {
                return pingHost(names[k]) || (!ips[k].empty() && pingHost(ips[k]));
            }));
        for (size_t k = a; k < b; k++) out->ok[k] = fu[k - a].get();
        PostMessageW(hw, WM_PING_PROGRESS, (WPARAM)b, (LPARAM)n);
    }
    PostMessageW(hw, WM_PING_DONE, 0, (LPARAM)out);
}

// ---- действия ----
bool validHost(const S& h);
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
// Импорт списка hostname из TXT/CSV: допускается заголовок, разделитель ; , или таб.
vector<S> parseCsvLine(const S& line, wchar_t delim) { vector<S> out; S cell; bool quote=false; for(size_t i=0;i<line.size();i++){wchar_t c=line[i];if(c==L'"'){if(quote&&i+1<line.size()&&line[i+1]==L'"'){cell+=c;i++;}else quote=!quote;}else if(c==delim&&!quote){out.push_back(trim(cell));cell.clear();}else cell+=c;}out.push_back(trim(cell));return out; }
void doImportList(){
 OPENFILENAMEW o{}; wchar_t fn[MAX_PATH]=L"";
 o.lStructSize=sizeof o; o.hwndOwner=hMain;
 o.lpstrFilter=L"Списки ПК (*.txt;*.csv)\0*.txt;*.csv\0Все файлы\0*.*\0";
 o.lpstrFile=fn; o.nMaxFile=MAX_PATH; o.Flags=OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR;
 if(!GetOpenFileNameW(&o)) return;
 S content=decode(readFile(fn)); wistringstream ss(content); S line;
 int added=0, updated=0, skipped=0; bool first=true, hasHeader=false;
 wchar_t delim=L';'; vector<int> mapping(NF,-1); int namecol=0;
 auto norm=[](S x){ x=lower(trim(x)); for(auto&c:x) if(c==L'_'||c==L'-') c=L' '; return x; };
 auto aliases=[&](int field)->vector<S>{
   switch(field){
    case F_DEPT:return {L"подразделение",L"подразделение код",L"department",L"dept"};
    case F_FIO:return {L"фио",L"ф и о",L"сотрудник",L"employee",L"name person"};
    case F_POS:return {L"должность",L"position",L"job",L"title"};
    case F_LOC:return {L"местоположение",L"место",L"location",L"room"};
    case F_PHONE:return {L"телефон",L"phone",L"telephone"};
    case F_INV:return {L"инв №",L"инв. №",L"инвентарный номер",L"inventory",L"inventory number",L"inv"};
    case F_SERIAL:return {L"серийный №",L"серийный номер",L"serial",L"serial number"};
    case F_NAME:return {L"имя пк",L"имя компьютера",L"hostname",L"computer",L"computer name",L"pc",L"host"};
    case F_IP:return {L"ip",L"ip адрес",L"ip address",L"адрес ip",L"ip-адрес"};
    default:return {};
   }
 };
 while(getline(ss,line)){
   line=trim(line); if(line.empty())continue;
   if(first){
     first=false;
     int commas=count(line.begin(),line.end(),L','), semis=count(line.begin(),line.end(),L';'), tabs=count(line.begin(),line.end(),L'\t');
     delim=(tabs>semis&&tabs>commas)?L'\t':(commas>semis?L',':L';');
     auto cols=parseCsvLine(line,delim); bool recognized=false;
     for(size_t k=0;k<cols.size();k++){
       S h=norm(cols[k]);
       for(int f:{F_DEPT,F_FIO,F_POS,F_LOC,F_PHONE,F_INV,F_SERIAL,F_NAME,F_IP}){
         for(auto a:aliases(f)) if(h==norm(a)){mapping[f]=(int)k;recognized=true;break;}
       }
     }
     hasHeader=recognized;
     if(hasHeader){namecol=mapping[F_NAME]>=0?mapping[F_NAME]:0; if(mapping[F_NAME]<0) mapping[F_NAME]=namecol; continue;}
     mapping[F_NAME]=0; namecol=0;
   }
   auto cols=parseCsvLine(line,delim); if(cols.empty())continue;
   Pc p(NF); bool bad=false;
   for(int f:{F_DEPT,F_FIO,F_POS,F_LOC,F_PHONE,F_INV,F_SERIAL,F_NAME,F_IP}){
     int col=hasHeader?mapping[f]:(f==F_NAME?0:-1);
     if(col>=0){if((size_t)col>=cols.size()){if(f==F_NAME)bad=true;continue;}p[f]=clean(cols[col]);}
   }
   if(p[F_NAME].empty()||!validHost(p[F_NAME])){skipped++;continue;}
   int ix=findByName(p[F_NAME]);
   if(ix>=0){
     // При повторном импорте обновляем только непустые значения из CSV.
     bool changed=false; for(int f:{F_DEPT,F_FIO,F_POS,F_LOC,F_PHONE,F_INV,F_SERIAL,F_NAME,F_IP})
       if(!p[f].empty()&&db[ix][f]!=p[f]){db[ix][f]=p[f];changed=true;}
     if(changed)updated++;else skipped++;
   }else{db.push_back(p);added++;}
 }
 sortDbByName(); saveDb(); SetWindowTextW(hSearch,L""); refreshList();
 info(L"Импорт CSV/TXT завершён. Добавлено: "+to_wstring(added)+L", обновлено: "+to_wstring(updated)+L", пропущено: "+to_wstring(skipped));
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
    thread(pingWorker, hMain, names, ips).detach();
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
void doDel() {
    auto sel = selectedRows();
    if (sel.empty()) { info(L"Выберите компьютеры в списке."); return; }
    S q = L"Удалить записей: " + to_wstring(sel.size()) + L"?";
    if (MessageBoxW(hMain, q.c_str(), L"pcbase", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    vector<int> idx;
    for (int r : sel) idx.push_back(view[r]);
    sort(idx.rbegin(), idx.rend());
    for (int i : idx) db.erase(db.begin() + i);
    saveDb();
    refreshList();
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
        btnExport = mkBtn(L"Экспорт CSV", ID_EXPORT);
        btnImportList = mkBtn(L"Импорт списка TXT/CSV", ID_IMPORT_LIST);
        chkConsole = mk(L"BUTTON", L"Репорт в окне консоли", BS_AUTOCHECKBOX | WS_TABSTOP, ID_CONSOLE);
        lblSearch = mkLbl(L"Поиск:");
        hSearch = mkEdit(ID_SEARCH);
        for (int i = 0; i < 8; i++) { lblEd[i] = mkLbl(EDL[i]); hEd[i] = mkEdit(ID_EDIT0 + i); }
        SendMessageW(hEd[7], EM_SETREADONLY, TRUE, 0);   // имя меняется только через «Добавить ПК...»
        btnSave = mkBtn(L"Сохранить", ID_SAVE);
        btnAdd = mkBtn(L"Добавить ПК...", ID_ADD);
        btnDel = mkBtn(L"Удалить", ID_DEL);
        hInfo = mk(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, ID_INFO, WS_EX_CLIENTEDGE);
        hStatus = mkLbl(L"");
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
        if (code != BN_CLICKED) break;
        if (busy && id != ID_BROWSE_REP && id != ID_BROWSE_SCR && id != ID_SAVE) return 0;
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
        case ID_EXPORT: doExport(); break;
        case ID_IMPORT_LIST: doImportList(); break;
        case ID_SAVE: doSave(); break;
        case ID_ADD: doAdd(); break;
        case ID_DEL: doDel(); break;
        }
        return 0;
    }
    case WM_NOTIFY: {
        auto* nm = (NMHDR*)lp;
        if (nm->idFrom != ID_LIST) break;
        if (nm->code == LVN_ITEMCHANGED) {
            auto* lv = (NMLISTVIEW*)lp;
            if (!inRefresh && (lv->uChanged & LVIF_STATE) && ((lv->uNewState ^ lv->uOldState) & LVIS_SELECTED)) onSelect();
        } else if (nm->code == LVN_COLUMNCLICK) {
            int c = ((NMLISTVIEW*)lp)->iSubItem;
            if (c == sortCol) sortAsc = !sortAsc; else { sortCol = c; sortAsc = true; }
            refreshList();
        } else if (nm->code == NM_CUSTOMDRAW) {
            auto* cd = (NMLVCUSTOMDRAW*)lp;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                size_t r = (size_t)cd->nmcd.dwItemSpec;
                if (r < view.size()) {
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
    case WM_LOG: {
        auto* t = (S*)lp;
        appendLog(*t);
        delete t;
        return 0;
    }
    case WM_REPORT_PROGRESS:
        setStatus(L"Репорт: " + to_wstring((size_t)wp + 1) + L" / " + to_wstring((size_t)lp) + L" ...");
        return 0;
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
    case WM_CLOSE:
        syncCfg();
        DestroyWindow(hw);
        return 0;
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
    INITCOMMONCONTROLSEX ic{sizeof ic, ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&ic);
    loadCfg(); loadDb();

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(0, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PcBaseWnd";
    wc.hIcon = LoadIcon(0, IDI_APPLICATION);
    RegisterClassW(&wc);
    HWND hw = CreateWindowExW(0, wc.lpszClassName, L"База компьютеров (AIDA64)", WS_OVERLAPPEDWINDOW,
                              CW_USEDEFAULT, CW_USEDEFAULT, 1320, 760, 0, 0, hi, 0);
    ShowWindow(hw, show);
    refreshList();
    MSG m;
    while (GetMessageW(&m, 0, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
