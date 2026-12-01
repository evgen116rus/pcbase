// pcbase.cpp - база компьютеров из репортов AIDA64, графический интерфейс (Win32, C++17)
// Сборка: см. .github/workflows/build.yml
#define UNICODE
#define _UNICODE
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
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace std;
namespace fs = std::filesystem;
typedef wstring S;

enum { F_NAME, F_USER, F_INV, F_LOC, F_IP, F_OS, F_CPU, F_MB, F_RAM, F_GPU, F_DISK, F_DATE, F_FILE, F_PING, NF };
static const wchar_t* LBL[NF] = {L"Имя ПК", L"Пользователь", L"Инв. номер", L"Местоположение",
    L"IP-адрес", L"ОС", L"Процессор", L"Мат. плата", L"Память", L"Видеоадаптер", L"Диски",
    L"Дата репорта", L"Файл репорта", L"Последний ping"};
typedef vector<S> Pc;

struct Config { S reports = L"reports", script = L"report.cmd", db = L"pcbase.tsv"; } cfg;
static const wchar_t* INI = L"pcbase.ini";
vector<Pc> db;
map<int, vector<S>> rules;
map<S, int> ids = {{L"name", F_NAME}, {L"ip", F_IP}, {L"os", F_OS}, {L"cpu", F_CPU},
                   {L"mb", F_MB}, {L"ram", F_RAM}, {L"gpu", F_GPU}, {L"disk", F_DISK}};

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
void initRules() {
    rules[F_NAME] = {L"Имя компьютера", L"Computer Name"};
    rules[F_IP]   = {L"Основной адрес IP", L"Первичный адрес IP", L"Primary IP Address"};
    rules[F_OS]   = {L"Операционная система", L"Operating System"};
    rules[F_CPU]  = {L"Тип ЦП", L"CPU Type"};
    rules[F_MB]   = {L"Системная плата", L"Motherboard"};
    rules[F_RAM]  = {L"Системная память", L"System Memory"};
    rules[F_GPU]  = {L"Видеоадаптер", L"Video Adapter"};
    rules[F_DISK] = {L"Дисковый накопитель", L"Disk Drive"};
}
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
        else if (k.rfind(L"key_", 0) == 0) {
            auto it = ids.find(k.substr(4));
            if (it == ids.end()) continue;
            vector<S> ks; wistringstream kk(v); S x;
            while (getline(kk, x, L'|')) if (!trim(x).empty()) ks.push_back(trim(x));
            if (!ks.empty()) rules[it->second] = ks;
        }
    }
}
void saveCfg() {
    S t = L"reports=" + cfg.reports + L"\nscript=" + cfg.script + L"\ndb=" + cfg.db + L"\n";
    for (auto& id : ids) {
        t += L"key_" + id.first + L"=";
        auto& ks = rules[id.second];
        for (size_t i = 0; i < ks.size(); i++) t += (i ? L"|" : L"") + ks[i];
        t += L"\n";
    }
    ofstream f(INI, ios::binary);
    f << toUtf8(t);
}

// ---------- база ----------
void loadDb() {
    db.clear();
    wistringstream ss(decode(readFile(cfg.db))); S l;
    while (getline(ss, l)) {
        if (!l.empty() && l.back() == L'\r') l.pop_back();
        if (l.empty()) continue;
        Pc p; size_t a = 0;
        while (true) {
            size_t b = l.find(L'\t', a);
            p.push_back(l.substr(a, b == S::npos ? S::npos : b - a));
            if (b == S::npos) break;
            a = b + 1;
        }
        p.resize(NF);
        db.push_back(p);
    }
}
void saveDb() {
    S t;
    for (auto& p : db) {
        for (int i = 0; i < NF; i++) t += (i ? L"\t" : L"") + clean(p[i]);
        t += L"\n";
    }
    ofstream f(cfg.db.c_str(), ios::binary);
    f << toUtf8(t);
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
Pc parseReport(const fs::path& path) {
    Pc r(NF);
    wistringstream ss(decode(readFile(path))); S line;
    while (getline(ss, line)) {
        size_t a = line.find_first_not_of(L" \t|");
        if (a == S::npos) continue;
        line = line.substr(a);
        size_t g = line.find(L'\t'), g2 = line.find(L"  ");
        if (g == S::npos || (g2 != S::npos && g2 < g)) g = g2;
        if (g == S::npos) continue;
        S key = lower(trim(line.substr(0, g))), val = clean(line.substr(g));
        if (val.empty()) continue;
        for (auto& rl : rules)
            for (auto& k : rl.second)
                if (key == lower(k)) {
                    int f = rl.first;
                    if (f == F_GPU || f == F_DISK) {
                        if (r[f].find(val) == S::npos) r[f] += (r[f].empty() ? L"" : L"; ") + val;
                    } else if (r[f].empty()) r[f] = val;
                }
    }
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
        if (p[F_NAME].empty()) p[F_NAME] = e.path().stem().wstring();
        int i = findByName(p[F_NAME]);
        if (i < 0) { db.push_back(p); added++; continue; }
        if (p[F_DATE] < db[i][F_DATE]) continue;
        for (int f : {F_IP, F_OS, F_CPU, F_MB, F_RAM, F_GPU, F_DISK, F_DATE, F_FILE})
            if (!p[f].empty()) db[i][f] = p[f];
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
enum { ID_REPORTS = 101, ID_BROWSE_REP, ID_SCRIPT, ID_BROWSE_SCR, ID_RUN, ID_IMPORT, ID_PING_SEL,
       ID_PING_ALL, ID_EXPORT, ID_SEARCH, ID_LIST, ID_NAME, ID_USER, ID_INV, ID_LOC, ID_SAVE,
       ID_ADD, ID_DEL, ID_INFO, ID_STATUS };
const UINT WM_PING_PROGRESS = WM_APP + 1, WM_PING_DONE = WM_APP + 2, WM_SCRIPT_DONE = WM_APP + 3;

struct Col { int f; const wchar_t* t; int w; };
static const Col COLS[] = {{F_NAME, L"Имя ПК", 130}, {F_USER, L"Пользователь", 150}, {F_INV, L"Инв. №", 90},
    {F_LOC, L"Местоположение", 140}, {F_IP, L"IP", 110}, {F_CPU, L"Процессор", 250},
    {F_RAM, L"Память", 110}, {F_OS, L"ОС", 170}, {F_PING, L"Ping", 150}, {F_DATE, L"Дата репорта", 120}};
const int NCOLS = sizeof(COLS) / sizeof(COLS[0]);

HWND hMain, hList, hReports, hScript, hSearch, hName, hUser, hInv, hLoc, hInfo, hStatus;
HWND lblRep, lblScr, lblSearch, lblName, lblUser, lblInv, lblLoc, grpEdit, grpInfo;
HWND btnBrRep, btnBrScr, btnRun, btnImport, btnPingSel, btnPingAll, btnExport, btnSave, btnAdd, btnDel;
HFONT gFont;
bool busy = false, inRefresh = false, sortAsc = true;
int sortCol = 0;
vector<int> view;   // строка списка -> индекс в db

struct PingResult { vector<S> names; vector<char> ok; };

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
    if (cfg.reports.empty()) cfg.reports = L"reports";
    if (cfg.script.empty()) cfg.script = L"report.cmd";
    saveCfg();
}
void setBusy(bool b) {
    busy = b;
    for (HWND h : {btnRun, btnImport, btnPingSel, btnPingAll, btnExport, btnSave, btnAdd, btnDel})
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
        for (HWND h : {hName, hUser, hInv, hLoc, hInfo}) SetWindowTextW(h, L"");
        return;
    }
    const Pc& p = db[view[sel[0]]];
    SetWindowTextW(hName, p[F_NAME].c_str());
    SetWindowTextW(hUser, p[F_USER].c_str());
    SetWindowTextW(hInv, p[F_INV].c_str());
    SetWindowTextW(hLoc, p[F_LOC].c_str());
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
    int f = COLS[sortCol].f;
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
        it.pszText = (LPWSTR)p[COLS[0].f].c_str();
        ListView_InsertItem(hList, &it);
        for (int c = 1; c < NCOLS; c++) ListView_SetItemText(hList, (int)r, c, (LPWSTR)p[COLS[c].f].c_str());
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
    MoveWindow(btnRun, m, 76, 160, 28, TRUE);
    MoveWindow(btnImport, 175, 76, 150, 28, TRUE);
    MoveWindow(btnPingSel, 330, 76, 130, 28, TRUE);
    MoveWindow(btnPingAll, 465, 76, 110, 28, TRUE);
    MoveWindow(btnExport, 580, 76, 110, 28, TRUE);
    MoveWindow(lblSearch, w - 300, 82, 55, 20, TRUE);
    MoveWindow(hSearch, w - 242, 78, 232 , 24, TRUE);
    int panelH = 172, listY = 112, statusH = 22;
    int listH = h - listY - panelH - statusH - 14;
    if (listH < 80) listH = 80;
    MoveWindow(hList, m, listY, w - 2 * m, listH, TRUE);
    int py = listY + listH + 6;
    MoveWindow(grpEdit, m, py, 440, panelH, TRUE);
    int rows[4] = {py + 22, py + 50, py + 78, py + 106};
    HWND lb[4] = {lblName, lblUser, lblInv, lblLoc}, ed[4] = {hName, hUser, hInv, hLoc};
    for (int i = 0; i < 4; i++) {
        MoveWindow(lb[i], m + 12, rows[i] + 3, 130, 20, TRUE);
        MoveWindow(ed[i], m + 145, rows[i], 280, 24, TRUE);
    }
    MoveWindow(btnSave, m + 12, py + 136, 130, 28, TRUE);
    MoveWindow(btnAdd, m + 150, py + 136, 130, 28, TRUE);
    MoveWindow(btnDel, m + 288, py + 136, 137, 28, TRUE);
    MoveWindow(grpInfo, 460, py, w - 470, panelH, TRUE);
    MoveWindow(hInfo, 470, py + 18, w - 490, panelH - 28, TRUE);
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

// ---- потоки ----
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
void scriptWorker(HWND hw, S cmdline) {
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    vector<wchar_t> c(cmdline.begin(), cmdline.end());
    c.push_back(0);
    DWORD code = (DWORD)-1;
    if (CreateProcessW(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    PostMessageW(hw, WM_SCRIPT_DONE, (WPARAM)code, 0);
}

// ---- действия ----
void doRun() {
    syncCfg();
    fs::path sp(cfg.script);
    error_code ec;
    if (!fs::exists(sp, ec)) { info(L"Скрипт не найден: " + cfg.script); return; }
    S dir = sp.parent_path().wstring();
    if (dir.empty()) dir = L".";
    S cmd = L"cmd.exe /c \"cd /d \"" + dir + L"\" && \"" + sp.filename().wstring() + L"\"\"";
    setBusy(true);
    setStatus(L"Выполняется " + cfg.script + L" ...");
    thread(scriptWorker, hMain, cmd).detach();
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
    thread(pingWorker, hMain, names, ips).detach();
}
void doSave() {
    auto sel = selectedRows();
    if (sel.empty()) { info(L"Выберите компьютер в списке."); return; }
    Pc& p = db[view[sel[0]]];
    p[F_USER] = clean(getText(hUser));
    p[F_INV] = clean(getText(hInv));
    p[F_LOC] = clean(getText(hLoc));
    saveDb();
    S n = p[F_NAME];
    refreshList();
    selectByName(n);
    setStatus(L"Сохранено: " + n);
}
void doAdd() {
    S n = clean(getText(hName));
    if (n.empty()) { info(L"Введите имя компьютера в поле «Имя ПК»."); return; }
    if (findByName(n) >= 0) { info(L"Компьютер с таким именем уже есть в базе."); return; }
    Pc p(NF);
    p[F_NAME] = n;
    p[F_USER] = clean(getText(hUser));
    p[F_INV] = clean(getText(hInv));
    p[F_LOC] = clean(getText(hLoc));
    db.push_back(p);
    sortDbByName();
    saveDb();
    SetWindowTextW(hSearch, L"");
    refreshList();
    selectByName(n);
    setStatus(L"Добавлено: " + n);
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
        grpInfo = mk(L"BUTTON", L"Характеристики (из репорта AIDA64)", BS_GROUPBOX, 0);
        lblRep = mkLbl(L"Папка репортов:");
        hReports = mkEdit(ID_REPORTS);
        btnBrRep = mkBtn(L"Обзор...", ID_BROWSE_REP);
        lblScr = mkLbl(L"Скрипт report.cmd:");
        hScript = mkEdit(ID_SCRIPT);
        btnBrScr = mkBtn(L"Обзор...", ID_BROWSE_SCR);
        btnRun = mkBtn(L"Запустить report.cmd", ID_RUN);
        btnImport = mkBtn(L"Импорт репортов", ID_IMPORT);
        btnPingSel = mkBtn(L"Ping выбранных", ID_PING_SEL);
        btnPingAll = mkBtn(L"Ping всех", ID_PING_ALL);
        btnExport = mkBtn(L"Экспорт CSV", ID_EXPORT);
        lblSearch = mkLbl(L"Поиск:");
        hSearch = mkEdit(ID_SEARCH);
        lblName = mkLbl(L"Имя ПК:");
        lblUser = mkLbl(L"Пользователь:");
        lblInv = mkLbl(L"Инвентарный номер:");
        lblLoc = mkLbl(L"Местоположение:");
        hName = mkEdit(ID_NAME);
        hUser = mkEdit(ID_USER);
        hInv = mkEdit(ID_INV);
        hLoc = mkEdit(ID_LOC);
        btnSave = mkBtn(L"Сохранить", ID_SAVE);
        btnAdd = mkBtn(L"Добавить ПК", ID_ADD);
        btnDel = mkBtn(L"Удалить", ID_DEL);
        hInfo = mk(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, ID_INFO, WS_EX_CLIENTEDGE);
        hStatus = mkLbl(L"");
        hList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS,
                                0, 0, 10, 10, hw, (HMENU)(INT_PTR)ID_LIST, GetModuleHandleW(0), 0);
        SendMessageW(hList, WM_SETFONT, (WPARAM)gFont, TRUE);
        ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
        for (int i = 0; i < NCOLS; i++) {
            LVCOLUMNW c{};
            c.mask = LVCF_TEXT | LVCF_WIDTH;
            c.pszText = (LPWSTR)COLS[i].t;
            c.cx = COLS[i].w;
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
        mm->ptMinTrackSize.x = 1000;
        mm->ptMinTrackSize.y = 620;
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (id == ID_SEARCH) { if (code == EN_CHANGE && !inRefresh) refreshList(); return 0; }
        if (code != BN_CLICKED) break;
        if (busy && id != ID_BROWSE_REP && id != ID_BROWSE_SCR) return 0;
        switch (id) {
        case ID_BROWSE_REP: { S s = browseFolder(); if (!s.empty()) SetWindowTextW(hReports, s.c_str()); break; }
        case ID_BROWSE_SCR: { S s = browseScript(); if (!s.empty()) SetWindowTextW(hScript, s.c_str()); break; }
        case ID_RUN: doRun(); break;
        case ID_IMPORT: doImport(); break;
        case ID_PING_SEL: doPing(false); break;
        case ID_PING_ALL: doPing(true); break;
        case ID_EXPORT: doExport(); break;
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
    case WM_SCRIPT_DONE: {
        setBusy(false);
        S msg = importReports();
        refreshList();
        setStatus(L"Скрипт завершён (код " + to_wstring((int)wp) + L"). " + msg);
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
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    CoInitializeEx(0, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX ic{sizeof ic, ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&ic);
    initRules(); loadCfg(); loadDb();

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(0, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PcBaseWnd";
    wc.hIcon = LoadIcon(0, IDI_APPLICATION);
    RegisterClassW(&wc);
    HWND hw = CreateWindowExW(0, wc.lpszClassName, L"База компьютеров (AIDA64)", WS_OVERLAPPEDWINDOW,
                              CW_USEDEFAULT, CW_USEDEFAULT, 1180, 740, 0, 0, hi, 0);
    ShowWindow(hw, show);
    refreshList();
    MSG m;
    while (GetMessageW(&m, 0, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
