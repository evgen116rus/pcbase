#include "common.h"
#include "db.h"
#include "report.h"
#include "sysinfo.h"
#include "io.h"
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <uxtheme.h>
#include <set>
#include <map>
#include <cerrno>
#include <cctype>

#pragma comment(lib, "comctl32.lib")

#define IDC_REPDIR        1001
#define IDC_BROWSE_DIR    1002
#define IDC_SCRIPT        1003
#define IDC_BROWSE_SCRIPT 1004
#define IDC_SETTINGS      1005
#define IDC_BTN_BASE      1100
#define IDC_REP_SEL       (IDC_BTN_BASE + 0)
#define IDC_REP_ALL       (IDC_BTN_BASE + 1)
#define IDC_IMP_REPORTS   (IDC_BTN_BASE + 2)
#define IDC_PING_SEL      (IDC_BTN_BASE + 3)
#define IDC_PING_ALL      (IDC_BTN_BASE + 4)
#define IDC_UPTIME        (IDC_BTN_BASE + 5)
#define IDC_AD            (IDC_BTN_BASE + 6)
#define IDC_IMPORT        (IDC_BTN_BASE + 7)
#define IDC_EXPORT        (IDC_BTN_BASE + 8)
#define IDC_REF_SOCK      (IDC_BTN_BASE + 9)
#define IDC_REF_DRIVE     (IDC_BTN_BASE + 10)
#define IDC_REF_MON       (IDC_BTN_BASE + 11)
#define IDC_OPEN_REPORT   (IDC_BTN_BASE + 12)
#define IDC_SHOW_REPORT   (IDC_BTN_BASE + 13)
#define IDC_CONSOLE       (IDC_BTN_BASE + 14)
#define IDC_SEARCH        1006
#define IDC_FILTER1       1007
#define IDC_FILTER2       1008
#define IDC_FILTER3       1009
#define IDC_RESET         1010
#define IDC_FVAL1         1051
#define IDC_FVAL2         1052
#define IDC_FVAL3         1053
#define IDC_LIST          1011
#define IDC_SAVE          1012
#define IDC_ADD           1013
#define IDC_DEL           1014
#define IDC_STATUS        1015
#define IDC_DETAILS       1016
#define IDC_PROGRESS      1017
#define IDC_E_DEPT        1030
#define IDC_E_FIO         1031
#define IDC_E_POS         1032
#define IDC_E_LOC         1033
#define IDC_E_NAME        1034
#define IDC_E_PHONE       1035
#define IDC_E_INV         1036
#define IDC_E_SERIAL      1037
#define IDC_E_NOTE        1038
#define IDC_GRP_MANUAL    1039
#define IDC_GRP_DETAILS   1040

DWORD g_uiThreadId = 0;
volatile LONG g_busy = 0;

// Blocks a second long action while one is already running.
struct BusyGuard {
    BusyGuard() { InterlockedIncrement(&g_busy); }
    ~BusyGuard() { InterlockedDecrement(&g_busy); }
};

static HINSTANCE g_inst;
static HWND g_main, g_list, g_status, g_details, g_progress;
static HWND g_edits[9];
static HWND g_filter[3];
static HWND g_filterBtn[3];
static int g_filterCol[3] = { -1, -1, -1 };
static std::vector<std::set<std::string>> g_filterVals(3);
static HWND g_search;
static Settings g_set;
static std::vector<Row> g_rows;
static std::vector<int> g_view;
static int g_lastSubItem = 0;
static int g_sortCol = -1;
static bool g_sortAsc = true;
static bool g_dark = false;
static HBRUSH g_bgBrush = nullptr, g_editBrush = nullptr;
static HFONT g_font = nullptr, g_fontBold = nullptr;
static const int g_filterCols[3] = { COL_DEPT, COL_POS, COL_LOC };

// ---- hourly auto check (ping + uptime) ----
#define IDT_AUTO           1
#define WM_APP_AUTO_DONE   (WM_APP + 1)
static const int AUTO_FROM_HOUR = 7;   // first check 07:00
static const int AUTO_TO_HOUR   = 17;  // last check 17:00, night is skipped
#define IDT_PROG 2
static int g_autoLastHour = -1;

static void status(const std::wstring& text) { SetWindowTextW(g_status, text.c_str()); }
static void progressShow(bool show) {
    if (!g_progress) return;
    ShowWindow(g_progress, show ? SW_SHOW : SW_HIDE);
    if (!show) SendMessageW(g_progress, PBM_SETPOS, 0, 0);
}
static void progressSet(int done, int total, const wchar_t* what) {
    if (!g_progress) return;
    if (total < 1) total = 1;
    if (done < 0) done = 0;
    if (done > total) done = total;
    SendMessageW(g_progress, PBM_SETRANGE32, 0, (LPARAM)total);
    SendMessageW(g_progress, PBM_SETPOS, (WPARAM)done, 0);
    wchar_t b[300];
    swprintf(b, 300, L"%ls: обработано %d из %d", what, done, total);
    status(b);
}
static std::wstring getText(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring s((size_t)n + 1, L'\0');
    GetWindowTextW(h, &s[0], n + 1);
    s.resize((size_t)n);
    return s;
}
static void setText(HWND h, const std::string& s) { SetWindowTextW(h, u8w(s).c_str()); }

static std::wstring defaultReportDir() {
    std::wstring d = joinPath(exeDir(), L"reports");
    if (!dirExists(d)) return exeDir();
    return d;
}

static void copyToClipboard(const std::wstring& text) {
    if (!OpenClipboard(g_main)) { status(L"Буфер обмена недоступен"); return; }
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (h) {
        void* p = GlobalLock(h);
        if (p) {
            memcpy(p, text.c_str(), bytes);
            GlobalUnlock(h);
            if (!SetClipboardData(CF_UNICODETEXT, h)) { status(L"Ошибка SetClipboardData"); GlobalFree(h); }
        } else { GlobalFree(h); status(L"Ошибка GlobalLock"); }
    } else status(L"Ошибка GlobalAlloc");
    CloseClipboard();
}

static std::string cellText(const Row& r, int col, int displayIndex) {
    if (col == COL_NR && r[COL_NR].empty()) return std::to_string(displayIndex + 1);
    return r[col];
}

static bool rowMatchesFilters(const Row& r) {
    std::wstring q = trimW(getText(g_search));
    if (!q.empty()) {
        bool found = false;
        for (int c = 0; c < COL_COUNT && !found; c++)
            if (icontains(r[c], w8(q))) found = true;
        if (!found) return false;
    }
    for (int i = 0; i < 3; i++) {
        int col = g_filterCol[i];
        if (col < 0 || col >= COL_COUNT) continue;
        if (g_filterVals[i].empty()) continue;
        if (!g_filterVals[i].count(r[col])) return false;
    }
    return true;
}

static int selectedRow() {
    int idx = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
    if (idx < 0 || idx >= (int)g_view.size()) return -1;
    return g_view[(size_t)idx];
}

static void filterPickValues(int slot);
static void updateFilterButtons() {
    for (int i = 0; i < 3; i++) {
        std::wstring t = L"\x25BE";
        if (!g_filterVals[i].empty()) t += L" " + std::to_wstring(g_filterVals[i].size());
        SetWindowTextW(g_filterBtn[i], t.c_str());
    }
}
static void fillFilterCombos() {
    for (int i = 0; i < 3; i++) {
        SendMessageW(g_filter[i], CB_RESETCONTENT, 0, 0);
        int restore = 0;
        SendMessageW(g_filter[i], CB_ADDSTRING, 0, (LPARAM)L"—");
        for (int c = 0; c < COL_COUNT; c++) {
            int n = (int)SendMessageW(g_filter[i], CB_ADDSTRING, 0, (LPARAM)u8w(g_cols[c].title).c_str());
            if (c == g_filterCol[i]) restore = n;
        }
        SendMessageW(g_filter[i], CB_SETCURSEL, restore, 0);
    }
    updateFilterButtons();
}

static bool tryParseNumber(const std::string& s, long long& out) {
    if (s.empty()) return false;
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i == s.size()) return false;
    char* end = nullptr;
    errno = 0;
    long long v = strtoll(s.c_str() + i, &end, 10);
    if (errno != 0 || end == s.c_str() + i) return false;
    while (*end == ' ' || *end == '\t') end++;
    if (*end != '\0') return false;
    out = v;
    return true;
}

static bool parseUptimeSeconds(const std::string& s, long long& out) {
    std::string t = trim(s);
    if (t.empty()) return false;
    long long days = 0, h = 0, m = 0, sec = 0;
    bool haveDays = false, haveTime = false;
    size_t dnPos = t.find("дн");
    if (dnPos == std::string::npos) dnPos = t.find("д.");
    if (dnPos != std::string::npos) {
        size_t i = dnPos;
        while (i > 0 && (t[i-1] == ' ' || t[i-1] == '\t')) i--;
        size_t start = i;
        while (start > 0 && std::isdigit((unsigned char)t[start-1])) start--;
        if (start < i) { days = std::strtoll(t.c_str() + start, nullptr, 10); haveDays = true; }
    }
    for (size_t i = 0; i < t.size();) {
        if (std::isdigit((unsigned char)t[i])) {
            char* end = nullptr;
            long long hh = std::strtoll(t.c_str() + i, &end, 10);
            if (end && *end == ':') {
                long long mm = std::strtoll(end + 1, &end, 10);
                if (end && *end == ':') {
                    long long ss = std::strtoll(end + 1, &end, 10);
                    h = hh; m = mm; sec = ss; haveTime = true;
                    break;
                }
            }
            i = (size_t)(end ? end - t.c_str() : i + 1);
            if (i == (size_t)(t.c_str() - t.c_str())) i++;
        } else i++;
    }
    if (!haveDays && !haveTime) return false;
    out = days * 86400LL + h * 3600LL + m * 60LL + sec;
    return true;
}

static void sortView() {
    if (g_sortCol < 0 || g_sortCol >= COL_COUNT) return;
    std::stable_sort(g_view.begin(), g_view.end(), [&](int a, int b) {
        const std::string& sa = g_rows[(size_t)a][g_sortCol];
        const std::string& sb = g_rows[(size_t)b][g_sortCol];
        long long na = 0, nb = 0;
        bool an = false, bn = false;
        if (g_sortCol == COL_UPTIME) {
            an = parseUptimeSeconds(sa, na);
            bn = parseUptimeSeconds(sb, nb);
        } else {
            an = tryParseNumber(sa, na);
            bn = tryParseNumber(sb, nb);
        }
        int res = 0;
        if (an && bn) {
            if (na < nb) res = -1; else if (na > nb) res = 1;
        } else {
            std::wstring wa = u8w(sa), wb = u8w(sb);
            res = _wcsicmp(wa.c_str(), wb.c_str());
        }
        if (!g_sortAsc) res = -res;
        if (res != 0) return res < 0;
        return a < b;
    });
    HWND header = ListView_GetHeader(g_list);
    if (header) {
        int count = Header_GetItemCount(header);
        for (int c = 0; c < count; c++) {
            HDITEMW hdi{};
            hdi.mask = HDI_FORMAT;
            Header_GetItem(header, c, &hdi);
            hdi.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
            if (c == g_sortCol) hdi.fmt |= (g_sortAsc ? HDF_SORTUP : HDF_SORTDOWN);
            Header_SetItem(header, c, &hdi);
        }
    }
    ListView_SetItemCountEx(g_list, (int)g_view.size(), LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    InvalidateRect(g_list, nullptr, TRUE);
}

static void applyFilter() {
    g_view.clear();
    for (int i = 0; i < (int)g_rows.size(); i++)
        if (rowMatchesFilters(g_rows[(size_t)i])) g_view.push_back(i);
    if (g_sortCol >= 0) sortView();
    else {
        ListView_SetItemCountEx(g_list, (int)g_view.size(), LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
        InvalidateRect(g_list, nullptr, TRUE);
    }
    wchar_t buf[256];
    swprintf(buf, 256, L"Записей в базе: %d, показано: %d", (int)g_rows.size(), (int)g_view.size());
    status(buf);
}

static void updateDetails(const Row& r) {
    static const int show[] = { COL_NAME, COL_PING, COL_IP, COL_UPTIME, COL_CPU, COL_SOCKET, COL_MB,
        COL_RAMTYPE, COL_RAMSIZE, COL_RAMFREQ, COL_RAMSLOTS, COL_DISKMODEL, COL_DISKTYPE, COL_DISKIF,
        COL_DISKSIZE, COL_DISKCNT, COL_GPU, COL_VRAM, COL_MONMODEL, COL_MONDIAG, COL_MONSN,
        COL_OS, COL_OSBUILD, COL_OSBIT, COL_DATE, COL_FILE, COL_DEPT, COL_FIO, COL_POS, COL_LOC,
        COL_PHONE, COL_INV, COL_SERIAL, COL_NOTE, COL_NR };
    std::wstring text;
    for (int c : show) {
        std::wstring title = u8w(g_cols[c].title);
        std::wstring val = u8w(r[c]);
        text += title + L": " + val + L"\r\n";
    }
    SetWindowTextW(g_details, text.c_str());
}

static void loadRowIntoFields(const Row& r) {
    for (int i = 0; i < 9; i++) {
        int map[9] = { COL_DEPT, COL_FIO, COL_POS, COL_LOC, COL_NAME, COL_PHONE, COL_INV, COL_SERIAL, COL_NOTE };
        setText(g_edits[i], r[map[i]]);
    }
}

static void clearFields() {
    for (auto h : g_edits) SetWindowTextW(h, L"");
}

static void onSelectionChanged() {
    int idx = selectedRow();
    if (idx < 0) { clearFields(); SetWindowTextW(g_details, L""); return; }
    loadRowIntoFields(g_rows[(size_t)idx]);
    updateDetails(g_rows[(size_t)idx]);
}

static void refreshListKeepSelection(int keepRow) {
    fillFilterCombos();
    applyFilter();
    if (keepRow >= 0) {
        for (int i = 0; i < (int)g_view.size(); i++) {
            if (g_view[(size_t)i] == keepRow) {
                ListView_SetItemState(g_list, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                ListView_EnsureVisible(g_list, i, FALSE);
                break;
            }
        }
    }
    onSelectionChanged();
}

static void reloadAll() {
    g_rows = dbLoadAll();
    // Assign sequential numbers to rows that have none yet.
    bool changed = false;
    for (auto& r : g_rows) {
        if (r[COL_NR].empty()) {
            r[COL_NR] = std::to_string(dbNextNumber());
            dbSaveUser(r);
            changed = true;
        }
    }
    if (changed) g_rows = dbLoadAll();
    refreshListKeepSelection(-1);
}

static int findRow(const std::string& name) {
    for (int i = 0; i < (int)g_rows.size(); i++)
        if (iequals(g_rows[(size_t)i][COL_NAME], name)) return i;
    return -1;
}

static void importReport(const std::wstring& path, bool quiet) {
    Row r;
    std::string err;
    if (!parseReportFile(path, r, err)) {
        if (!quiet) { std::wstring m = L"Не удалось прочитать отчёт:\n" + path + L"\n\n" + u8w(err); MessageBoxW(g_main, m.c_str(), L"Импорт репорта", MB_ICONWARNING); }
        return;
    }
    int idx = findRow(r[COL_NAME]);
    if (idx >= 0) {
        Row& dst = g_rows[(size_t)idx];
        for (int c = COL_PING; c <= COL_FILE; c++) {
            if (c == COL_PING) continue;
            if (!r[c].empty()) dst[c] = r[c];
        }
        if (dst[COL_DATE].empty()) dst[COL_DATE] = r[COL_DATE];
        applyReferenceLookups(dst);
        dbSaveRow(dst);
    } else {
        r[COL_NR] = std::to_string(dbNextNumber());
        applyReferenceLookups(r);
        dbSaveRow(r);
        g_rows.push_back(r);
    }
}

static void importReportsFromDir() {
    BusyGuard guard;
    std::wstring dir = g_set.reportDir.empty() ? defaultReportDir() : g_set.reportDir;
    std::wstring pattern = joinPath(dir, L"report_*.txt");
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        MessageBoxW(g_main, L"В папке репортов нет файлов report_*.txt", L"Импорт репортов", MB_ICONINFORMATION);
        return;
    }
    std::vector<std::wstring> files;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        files.push_back(joinPath(dir, fd.cFileName));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    int count = 0;
    progressShow(true);
    progressSet(0, (int)files.size(), L"Импорт репортов");
    for (size_t k = 0; k < files.size(); k++) {
        Row probe;
        std::string err;
        if (parseReportFile(files[k], probe, err)) { importReport(files[k], true); count++; }
        progressSet((int)k + 1, (int)files.size(), L"Импорт репортов");
    }
    progressShow(false);
    reloadAll();
    status(L"Импортировано репортов: " + std::to_wstring(count));
    MessageBoxW(g_main, (L"Импортировано отчётов: " + std::to_wstring(count)).c_str(), L"Импорт репортов", MB_ICONINFORMATION);
}

static std::wstring pickReportFile() {
    std::wstring dir = g_set.reportDir.empty() ? defaultReportDir() : g_set.reportDir;
    wchar_t file[MAX_PATH * 2] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_main;
    ofn.lpstrInitialDir = dir.c_str();
    ofn.lpstrFilter = L"AIDA64 отчёты (*.txt)\0*.txt\0Все файлы (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return L"";
    return file;
}

// ---------- modal input dialog ----------
struct PromptState {
    std::wstring title, label, value;
    bool done = false, ok = false;
    HWND edit = nullptr, hwnd = nullptr;
    HFONT font = nullptr;
};
static PromptState g_prompt;
static LRESULT CALLBACK PromptProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        auto st = &g_prompt;
        st->hwnd = h;
        CreateWindowW(L"STATIC", st->label.c_str(), WS_CHILD | WS_VISIBLE, 14, 14, 380, 20, h, nullptr, g_inst, nullptr);
        st->edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", st->value.c_str(),
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 14, 40, 380, 24, h, (HMENU)4001, g_inst, nullptr);
        CreateWindowW(L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 220, 78, 80, 26, h, (HMENU)IDOK, g_inst, nullptr);
        CreateWindowW(L"BUTTON", L"Отмена", WS_CHILD | WS_VISIBLE, 310, 78, 84, 26, h, (HMENU)IDCANCEL, g_inst, nullptr);
        EnumChildWindows(h, [](HWND c, LPARAM) -> BOOL {
            SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE); return TRUE; }, 0);
        SetFocus(st->edit);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(w) == IDOK) { g_prompt.value = getText(g_prompt.edit); g_prompt.ok = true; g_prompt.done = true; DestroyWindow(h); return 0; }
        if (LOWORD(w) == IDCANCEL) { g_prompt.done = true; DestroyWindow(h); return 0; }
        break;
    case WM_CLOSE: g_prompt.done = true; DestroyWindow(h); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static bool promptText(const std::wstring& title, const std::wstring& label, std::wstring& value) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = PromptProc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"PcPrompt";
        RegisterClassW(&wc);
        registered = true;
    }
    g_prompt.title = title;
    g_prompt.label = label;
    g_prompt.value = value;
    g_prompt.done = false;
    g_prompt.ok = false;
    g_prompt.font = g_font;
    RECT r{ 0, 0, 410, 145 };
    AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU, FALSE);
    HWND h = CreateWindowExW(WS_EX_DLGMODALFRAME, L"PcPrompt", title.c_str(),
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE, 0, 0, r.right - r.left, r.bottom - r.top,
        nullptr, nullptr, g_inst, nullptr);
    if (!h) return false;
    RECT mr;
    GetWindowRect(g_main, &mr);
    SetWindowPos(h, nullptr, (mr.left + mr.right) / 2 - (r.right - r.left) / 2,
        (mr.top + mr.bottom) / 2 - (r.bottom - r.top) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    EnableWindow(g_main, FALSE);
    MSG msg;
    while (!g_prompt.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(g_main, TRUE);
    SetActiveWindow(g_main);
    if (g_prompt.ok) value = g_prompt.value;
    return g_prompt.ok;
}

// ---------- filter values dialog ----------
struct FilterState {
    int slot = 0;
    std::vector<std::string> values;
    bool done = false, ok = false;
    HWND hwnd = nullptr, list = nullptr;
};
static FilterState g_filterState;
static LRESULT CALLBACK FilterProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        g_filterState.hwnd = h;
        CreateWindowW(L"STATIC", L"Отметьте значения (клик по строке включает или выключает её):",
            WS_CHILD | WS_VISIBLE, 12, 10, 400, 20, h, nullptr, g_inst, nullptr);
        g_filterState.list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_MULTIPLESEL | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            12, 34, 400, 300, h, (HMENU)4001, g_inst, nullptr);
        for (auto& v : g_filterState.values)
            SendMessageW(g_filterState.list, LB_ADDSTRING, 0, (LPARAM)u8w(v).c_str());
        CreateWindowW(L"BUTTON", L"Все", WS_CHILD | WS_VISIBLE, 12, 344, 80, 26, h, (HMENU)4002, g_inst, nullptr);
        CreateWindowW(L"BUTTON", L"Ничего", WS_CHILD | WS_VISIBLE, 98, 344, 80, 26, h, (HMENU)4003, g_inst, nullptr);
        CreateWindowW(L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 246, 344, 80, 26, h, (HMENU)IDOK, g_inst, nullptr);
        CreateWindowW(L"BUTTON", L"Отмена", WS_CHILD | WS_VISIBLE, 332, 344, 80, 26, h, (HMENU)IDCANCEL, g_inst, nullptr);
        EnumChildWindows(h, [](HWND c, LPARAM) -> BOOL { SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE); return TRUE; }, 0);
        return 0;
    }
    case WM_MEASUREITEM: {
        auto mi = (MEASUREITEMSTRUCT*)l;
        if (mi->CtlID == 4001) { mi->itemHeight = 20; return TRUE; }
        break;
    }
    case WM_DRAWITEM: {
        auto di = (DRAWITEMSTRUCT*)l;
        if (di->CtlID != 4001) break;
        if (di->itemID == (UINT)-1) return TRUE;
        bool checked = (SendMessageW(di->hwndItem, LB_GETSEL, di->itemID, 0) > 0);
        wchar_t text[512] = L"";
        SendMessageW(di->hwndItem, LB_GETTEXT, di->itemID, (LPARAM)text);
        COLORREF bg = (di->itemState & ODS_SELECTED) ? GetSysColor(COLOR_HIGHLIGHT) : RGB(255, 255, 255);
        COLORREF fg = (di->itemState & ODS_SELECTED) ? GetSysColor(COLOR_HIGHLIGHTTEXT) : RGB(0, 0, 0);
        HBRUSH br = CreateSolidBrush(bg);
        FillRect(di->hDC, &di->rcItem, br);
        DeleteObject(br);
        SetBkMode(di->hDC, TRANSPARENT);
        SetTextColor(di->hDC, fg);
        RECT rc = di->rcItem;
        rc.left += 4;
        std::wstring s = (checked ? L"\x2611 " : L"\x2610 ") + std::wstring(text);
        DrawTextW(di->hDC, s.c_str(), -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case 4002: SendMessageW(g_filterState.list, LB_SETSEL, TRUE, -1); InvalidateRect(g_filterState.list, nullptr, TRUE); return 0;
        case 4003: SendMessageW(g_filterState.list, LB_SETSEL, FALSE, -1); InvalidateRect(g_filterState.list, nullptr, TRUE); return 0;
        case IDOK: {
            std::set<std::string> vals;
            int n = (int)SendMessageW(g_filterState.list, LB_GETCOUNT, 0, 0);
            for (int i = 0; i < n && i < (int)g_filterState.values.size(); i++)
                if (SendMessageW(g_filterState.list, LB_GETSEL, i, 0) > 0) vals.insert(g_filterState.values[(size_t)i]);
            g_filterVals[(size_t)g_filterState.slot] = vals;
            g_filterState.ok = true;
            g_filterState.done = true;
            DestroyWindow(h);
            return 0;
        }
        case IDCANCEL:
            g_filterState.done = true;
            DestroyWindow(h);
            return 0;
        }
        if (LOWORD(w) == 4001 && HIWORD(w) == LBN_SELCHANGE) {
            InvalidateRect(g_filterState.list, nullptr, TRUE);
            return 0;
        }
        break;
    case WM_CLOSE: g_filterState.done = true; DestroyWindow(h); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void filterPickValues(int slot) {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = FilterProc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"PcFilterVals";
        RegisterClassW(&wc);
        reg = true;
    }
    int col = g_filterCol[slot];
    if (col < 0 || col >= COL_COUNT) return;
    g_filterState = FilterState();
    g_filterState.slot = slot;
    std::set<std::string> vals;
    for (auto& r : g_rows)
        if (!r[col].empty()) vals.insert(r[col]);
    g_filterState.values.assign(vals.begin(), vals.end());
    RECT r{ 0, 0, 424, 380 };
    AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU, FALSE);
    std::wstring title = L"Фильтр: " + u8w(g_cols[col].title);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"PcFilterVals", title.c_str(),
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
        r.right - r.left, r.bottom - r.top, g_main, nullptr, g_inst, nullptr);
    if (!dlg) return;
    RECT mr;
    GetWindowRect(g_main, &mr);
    SetWindowPos(dlg, nullptr, (mr.left + mr.right) / 2 - (r.right - r.left) / 2,
        (mr.top + mr.bottom) / 2 - (r.bottom - r.top) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    // Preselect values that are already checked.
    int n = (int)SendMessageW(g_filterState.list, LB_GETCOUNT, 0, 0);
    for (int i = 0; i < n && i < (int)g_filterState.values.size(); i++)
        if (g_filterVals[(size_t)slot].count(g_filterState.values[(size_t)i]))
            SendMessageW(g_filterState.list, LB_SETSEL, TRUE, i);
    EnableWindow(g_main, FALSE);
    MSG msg;
    while (!g_filterState.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(dlg, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(g_main, TRUE);
    SetActiveWindow(g_main);
    if (g_filterState.ok) { updateFilterButtons(); applyFilter(); }
}

// ---------- settings dialog ----------
struct SettingsState { bool done = false, ok = false; HWND hwnd = nullptr; HWND rep, script, ad, tc, themeLight, themeDark, console, autoChk; };
static SettingsState g_setState;
static void settingsBrowse(HWND owner, HWND edit, bool folder) {
    wchar_t buf[MAX_PATH * 2];
    GetWindowTextW(edit, buf, MAX_PATH * 2);
    if (folder) {
        BROWSEINFOW bi{};
        bi.hwndOwner = owner;
        bi.lpszTitle = L"Выберите папку с репортами";
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        LPITEMIDLIST idl = SHBrowseForFolderW(&bi);
        if (idl) {
            SHGetPathFromIDListW(idl, buf);
            SetWindowTextW(edit, buf);
            CoTaskMemFree(idl);
        }
    } else {
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = owner;
        ofn.lpstrFilter = L"Все файлы (*.*)\0*.*\0";
        ofn.lpstrFile = buf;
        ofn.nMaxFile = MAX_PATH * 2;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameW(&ofn)) SetWindowTextW(edit, buf);
    }
}
static LRESULT CALLBACK SettingsProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        auto st = &g_setState;
        st->hwnd = h;
        int y = 14;
        auto label = [&](const wchar_t* t, int yy) {
            CreateWindowW(L"STATIC", t, WS_CHILD | WS_VISIBLE, 14, yy + 4, 150, 20, h, nullptr, g_inst, nullptr);
        };
        auto edit = [&](const wchar_t* val, int yy, int id) {
            HWND e = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", val, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                170, yy, 380, 24, h, (HMENU)(INT_PTR)id, g_inst, nullptr);
            return e;
        };
        label(L"Папка репортов:", y); st->rep = edit(g_set.reportDir.c_str(), y, 2001);
        CreateWindowW(L"BUTTON", L"Обзор...", WS_CHILD | WS_VISIBLE, 560, y, 90, 24, h, (HMENU)2011, g_inst, nullptr);
        y += 34;
        label(L"Скрипт report2.cmd:", y); st->script = edit(g_set.scriptPath.c_str(), y, 2002);
        CreateWindowW(L"BUTTON", L"Обзор...", WS_CHILD | WS_VISIBLE, 560, y, 90, 24, h, (HMENU)2012, g_inst, nullptr);
        y += 34;
        label(L"Скрипт ad_lookup.ps1:", y); st->ad = edit(g_set.adScript.c_str(), y, 2003);
        CreateWindowW(L"BUTTON", L"Обзор...", WS_CHILD | WS_VISIBLE, 560, y, 90, 24, h, (HMENU)2013, g_inst, nullptr);
        y += 34;
        label(L"Total Commander:", y); st->tc = edit(g_set.tcPath.c_str(), y, 2004);
        CreateWindowW(L"BUTTON", L"Обзор...", WS_CHILD | WS_VISIBLE, 560, y, 90, 24, h, (HMENU)2014, g_inst, nullptr);
        y += 38;
        CreateWindowW(L"STATIC", L"Тема программы:", WS_CHILD | WS_VISIBLE, 14, y + 4, 150, 20, h, nullptr, g_inst, nullptr);
        st->themeLight = CreateWindowW(L"BUTTON", L"Светлая", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
            170, y, 100, 22, h, (HMENU)2021, g_inst, nullptr);
        st->themeDark = CreateWindowW(L"BUTTON", L"Тёмная", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
            280, y, 100, 22, h, (HMENU)2022, g_inst, nullptr);
        SendMessageW(g_set.theme == 1 ? st->themeDark : st->themeLight, BM_SETCHECK, BST_CHECKED, 0);
        y += 34;
        st->console = CreateWindowW(L"BUTTON", L"Показывать окно консоли при запуске скриптов",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 170, y, 360, 22, h, (HMENU)2023, g_inst, nullptr);
        if (g_set.showConsole) SendMessageW(st->console, BM_SETCHECK, BST_CHECKED, 0);
        y += 30;
        st->autoChk = CreateWindowW(L"BUTTON", L"Каждый час с 7:00 до 17:00 проверять пинг и время работы всех ПК",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 170, y, 460, 22, h, (HMENU)2024, g_inst, nullptr);
        if (g_set.autoCheck) SendMessageW(st->autoChk, BM_SETCHECK, BST_CHECKED, 0);
        y += 40;
        CreateWindowW(L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 480, y, 80, 28, h, (HMENU)IDOK, g_inst, nullptr);
        CreateWindowW(L"BUTTON", L"Отмена", WS_CHILD | WS_VISIBLE, 570, y, 80, 28, h, (HMENU)IDCANCEL, g_inst, nullptr);
        EnumChildWindows(h, [](HWND c, LPARAM) -> BOOL { SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE); return TRUE; }, 0);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case 2011: settingsBrowse(h, g_setState.rep, true); return 0;
        case 2012: settingsBrowse(h, g_setState.script, false); return 0;
        case 2013: settingsBrowse(h, g_setState.ad, false); return 0;
        case 2014: settingsBrowse(h, g_setState.tc, false); return 0;
        case IDOK: {
            g_set.reportDir = getText(g_setState.rep);
            g_set.scriptPath = getText(g_setState.script);
            g_set.adScript = getText(g_setState.ad);
            g_set.tcPath = getText(g_setState.tc);
            g_set.theme = SendMessageW(g_setState.themeDark, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0;
            g_set.showConsole = SendMessageW(g_setState.console, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g_set.autoCheck = SendMessageW(g_setState.autoChk, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (g_set.autoCheck) g_autoLastHour = -1;
            g_setState.ok = true;
            g_setState.done = true;
            DestroyWindow(h);
            return 0;
        }
        case IDCANCEL:
            g_setState.done = true;
            DestroyWindow(h);
            return 0;
        }
        break;
    case WM_CLOSE: g_setState.done = true; DestroyWindow(h); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// ---------- theme ----------
static void applyTheme(HWND main) {
    g_dark = g_set.theme == 1;
    if (g_bgBrush) DeleteObject(g_bgBrush);
    if (g_editBrush) DeleteObject(g_editBrush);
    g_bgBrush = CreateSolidBrush(g_dark ? RGB(45, 45, 48) : GetSysColor(COLOR_BTNFACE));
    g_editBrush = CreateSolidBrush(g_dark ? RGB(30, 30, 30) : RGB(255, 255, 255));
    ListView_SetBkColor(g_list, g_dark ? RGB(30, 30, 30) : RGB(255, 255, 255));
    ListView_SetTextBkColor(g_list, g_dark ? RGB(30, 30, 30) : RGB(255, 255, 255));
    ListView_SetTextColor(g_list, g_dark ? RGB(240, 240, 240) : RGB(0, 0, 0));
    InvalidateRect(main, nullptr, TRUE);
    InvalidateRect(g_list, nullptr, TRUE);
}

static HBRUSH onCtlColor(HDC dc, HWND h, UINT msg) {
    if (msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX) {
        SetTextColor(dc, g_dark ? RGB(240, 240, 240) : GetSysColor(COLOR_WINDOWTEXT));
        SetBkColor(dc, g_dark ? RGB(30, 30, 30) : RGB(255, 255, 255));
        return g_editBrush;
    }
    if (msg == WM_CTLCOLORSTATIC && h == g_details) {
        SetTextColor(dc, g_dark ? RGB(240, 240, 240) : GetSysColor(COLOR_WINDOWTEXT));
        SetBkColor(dc, g_dark ? RGB(30, 30, 30) : RGB(255, 255, 255));
        return g_editBrush;
    }
    if (msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLORBTN) {
        SetTextColor(dc, g_dark ? RGB(240, 240, 240) : GetSysColor(COLOR_WINDOWTEXT));
        SetBkColor(dc, g_dark ? RGB(45, 45, 48) : GetSysColor(COLOR_BTNFACE));
        return g_bgBrush;
    }
    return nullptr;
}

// ---------- list view ----------
static int subItemFromPoint(int item, POINT pt, bool* onItem) {
    RECT rc;
    ListView_GetItemRect(g_list, item, &rc, LVIR_BOUNDS);
    *onItem = PtInRect(&rc, pt) != 0;
    // Try 0: accumulate column widths from LVM_GETCOLUMNWIDTH (most reliable).
    {
        int scrollPos = 0;
        SCROLLINFO si{};
        si.cbSize = sizeof(si);
        si.fMask = SIF_POS;
        if (GetScrollInfo(g_list, SB_HORZ, &si)) scrollPos = si.nPos;
        int x = pt.x + scrollPos;
        int acc = 0;
        for (int c = 0; c < COL_COUNT; c++) {
            int w = (int)SendMessageW(g_list, LVM_GETCOLUMNWIDTH, c, 0);
            if (w <= 0) break;
            if (x >= acc && x < acc + w) return c;
            acc += w;
        }
    }
    // Try 1: LVM_SUBITEMHITTEST.
    {
        LVHITTESTINFO hti{};
        hti.pt = pt;
        int idx = (int)SendMessageW(g_list, LVM_SUBITEMHITTEST, 0, (LPARAM)&hti);
        if (idx >= 0 && hti.iSubItem >= 0 && hti.iSubItem < COL_COUNT) {
            return hti.iSubItem;
        }
    }
    // Try 2: ListView_GetSubItemRect with LVIR_BOUNDS.
    for (int c = 0; c < COL_COUNT; c++) {
        RECT sr{};
        if (ListView_GetSubItemRect(g_list, item, c, LVIR_BOUNDS, &sr)) {
            if (PtInRect(&sr, pt)) return c;
        }
    }
    return 0;
}

static void copyCell() {
    int idx = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
    if (idx < 0) return;
    int r = g_view[(size_t)idx];
    int col = g_lastSubItem;
    if (col < 0 || col >= COL_COUNT) col = 0;
    copyToClipboard(u8w(cellText(g_rows[(size_t)r], col, idx)));
    status(L"Ячейка скопирована: " + u8w(g_cols[col].title));
}
static void copyRow() {
    int idx = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
    if (idx < 0) return;
    int r = g_view[(size_t)idx];
    std::wstring text;
    for (int c = 0; c < COL_COUNT; c++) {
        if (c) text += L"\t";
        text += u8w(cellText(g_rows[(size_t)r], c, idx));
    }
    copyToClipboard(text);
    status(L"Строка скопирована");
}

static LRESULT CALLBACK ListProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MOUSEMOVE: {
        // Track which column the mouse is over.
        POINT pt{ GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        LVHITTESTINFO hti{};
        hti.pt = pt;
        int hit = (int)SendMessageW(h, LVM_SUBITEMHITTEST, 0, (LPARAM)&hti);
        if (hit >= 0 && hti.iSubItem >= 0 && hti.iSubItem < COL_COUNT) {
            g_lastSubItem = hti.iSubItem;
        } else {
            bool onItem = false;
            int sub = subItemFromPoint(hit >= 0 ? hit : 0, pt, &onItem);
            if (sub >= 0 && sub < COL_COUNT) g_lastSubItem = sub;
        }
        break;
    }
    case WM_KEYDOWN: {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (ctrl && (w == 'C' || w == 'c')) {
            if (shift) copyRow(); else copyCell();
            return 0;
        }
        if (w == VK_DELETE) { SendMessageW(g_main, WM_COMMAND, IDC_DEL, 0); return 0; }
        if (w == VK_F5) { reloadAll(); return 0; }
        if (w == VK_RETURN) { SendMessageW(g_main, WM_COMMAND, IDC_OPEN_REPORT, 0); return 0; }
        if (ctrl && (w == 'A' || w == 'a')) {
            for (int i = 0; i < (int)g_view.size(); i++)
                ListView_SetItemState(g_list, i, LVIS_SELECTED, LVIS_SELECTED);
            return 0;
        }
        break;
    }
    case WM_CONTEXTMENU: {
        POINT pt{ GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        if (pt.x != -1) {
            POINT cpt = pt;
            ScreenToClient(g_list, &cpt);
            // Use LVM_SUBITEMHITTEST which returns the subitem directly.
            LVHITTESTINFO hti{};
            hti.pt = cpt;
            int hit = (int)SendMessageW(g_list, LVM_SUBITEMHITTEST, 0, (LPARAM)&hti);
            if (hit < 0) {
                // Fallback to regular hit test.
                LVHITTESTINFO hti2{};
                hti2.pt = cpt;
                hit = ListView_HitTest(g_list, &hti2);
                if (hit >= 0) hti = hti2;
            }
            if (hit < 0) {
                // Last resort: find item by y coordinate using item height.
                RECT rc0{};
                if (ListView_GetItemRect(g_list, 0, &rc0, LVIR_BOUNDS)) {
                    int itemH = rc0.bottom - rc0.top;
                    if (itemH > 0) {
                        int idx = (cpt.y - rc0.top) / itemH;
                        // adjust for first visible item
                        int topIdx = ListView_GetTopIndex(g_list);
                        idx += topIdx;
                        if (idx >= 0 && idx < (int)g_view.size()) hit = idx;
                    }
                }
            }
            if (hit >= 0) {
                bool onItem = false;
                // Always use subItemFromPoint; hti.iSubItem is unreliable for virtual lists.
                int sub = subItemFromPoint(hit, cpt, &onItem);
                g_lastSubItem = (sub >= 0 && sub < COL_COUNT) ? sub : 0;
                ListView_SetItemState(g_list, hit, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            } else {
                // hit < 0: try to determine item from y coordinate
                status(L"ПКМ: позиция вне строк");
            }
        }
        int item = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
        if (item < 0) break;
        if (pt.x == -1) {
            RECT rc;
            ListView_GetItemRect(g_list, item, &rc, LVIR_BOUNDS);
            pt.x = rc.left + 10;
            pt.y = rc.bottom;
            ClientToScreen(g_list, &pt);
        }
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 4001, L"Копировать ячейку");
        AppendMenuW(menu, MF_STRING, 4002, L"Копировать строку");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 4003, L"Открыть выбранный репорт");
        AppendMenuW(menu, MF_STRING, 4004, L"Показать репорт в Total Commander");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 4005, L"Удалить из базы");
        int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, h, nullptr);
        DestroyMenu(menu);
        if (cmd == 4001) copyCell();
        else if (cmd == 4002) copyRow();
        else if (cmd == 4003) SendMessageW(g_main, WM_COMMAND, IDC_OPEN_REPORT, 0);
        else if (cmd == 4004) SendMessageW(g_main, WM_COMMAND, IDC_SHOW_REPORT, 0);
        else if (cmd == 4005) SendMessageW(g_main, WM_COMMAND, IDC_DEL, 0);
        return 0;
    }
    }
    return CallWindowProcW((WNDPROC)GetWindowLongPtrW(h, GWLP_USERDATA), h, m, w, l);
}

// ---------- actions ----------
static void saveFields() {
    int idx = selectedRow();
    if (idx < 0) { MessageBoxW(g_main, L"Выберите строку в таблице", L"Сохранение", MB_ICONINFORMATION); return; }
    Row& r = g_rows[(size_t)idx];
    int map[9] = { COL_DEPT, COL_FIO, COL_POS, COL_LOC, COL_NAME, COL_PHONE, COL_INV, COL_SERIAL, COL_NOTE };
    for (int i = 0; i < 9; i++) r[map[i]] = w8(getText(g_edits[i]));
    if (r[COL_NAME].empty()) {
        MessageBoxW(g_main, L"Имя ПК не может быть пустым", L"Сохранение", MB_ICONWARNING);
        return;
    }
    if (r[COL_NR].empty()) r[COL_NR] = std::to_string(dbNextNumber());
    dbSaveRow(r);
    refreshListKeepSelection(idx);
    status(L"Сохранено: " + u8w(r[COL_NAME]));
}

static void addPc() {
    std::wstring name;
    if (!promptText(L"Добавить ПК", L"Введите имя компьютера:", name)) return;
    std::string n = trim(w8(name));
    if (n.empty()) return;
    if (findRow(n) >= 0) {
        MessageBoxW(g_main, L"Такой ПК уже есть в базе", L"Добавить ПК", MB_ICONINFORMATION);
        return;
    }
    Row r;
    r[COL_NAME] = n;
    r[COL_NR] = std::to_string(dbNextNumber());
    dbInsertPcIfMissing(n);
    dbSaveRow(r);
    g_rows.push_back(r);
    int idx = (int)g_rows.size() - 1;
    // Сбросить поиск и фильтры, иначе новая строка может быть скрыта.
    SetWindowTextW(g_search, L"");
    for (int i = 0; i < 3; i++) {
        g_filterVals[(size_t)i].clear();
        g_filterCol[i] = -1;
        SendMessageW(g_filter[i], CB_SETCURSEL, 0, 0);
    }
    updateFilterButtons();
    refreshListKeepSelection(idx);
    for (int i = 0; i < (int)g_view.size(); i++) {
        if (g_view[(size_t)i] == idx) {
            ListView_SetItemState(g_list, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(g_list, i, FALSE);
            SetFocus(g_list);
            break;
        }
    }
    status(L"Добавлен ПК: " + u8w(n));
}

static void deleteSelected() {
    std::vector<std::string> names;
    int i = -1;
    while ((i = ListView_GetNextItem(g_list, i, LVNI_SELECTED)) >= 0)
        if (i < (int)g_view.size()) names.push_back(g_rows[(size_t)g_view[(size_t)i]][COL_NAME]);
    if (names.empty()) return;
    std::wstring msg = L"Удалить из базы: " + std::to_wstring(names.size()) + L" запись(ей)?";
    if (MessageBoxW(g_main, msg.c_str(), L"Удаление", MB_ICONQUESTION | MB_YESNO) != IDYES) return;
    for (auto& n : names) {
        dbDeletePc(n);
        for (size_t k = 0; k < g_rows.size(); k++)
            if (iequals(g_rows[k][COL_NAME], n)) { g_rows.erase(g_rows.begin() + (long)k); break; }
    }
    refreshListKeepSelection(-1);
}

static void openSelectedReport() {
    int idx = selectedRow();
    if (idx < 0) return;
    const Row& r = g_rows[(size_t)idx];
    std::wstring dir = g_set.reportDir.empty() ? defaultReportDir() : g_set.reportDir;
    std::wstring path = findReportForPc(dir, r[COL_NAME], r[COL_FILE]);
    if (path.empty()) {
        MessageBoxW(g_main, L"Репорт для этого ПК не найден в папке репортов", L"Репорт", MB_ICONINFORMATION);
        return;
    }
    ShellExecuteW(g_main, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

static void showReportInTotalCommander() {
    int idx = selectedRow();
    if (idx < 0) return;
    const Row& r = g_rows[(size_t)idx];
    std::wstring dir = g_set.reportDir.empty() ? defaultReportDir() : g_set.reportDir;
    std::wstring path = findReportForPc(dir, r[COL_NAME], r[COL_FILE]);
    std::wstring tc = g_set.tcPath;
    if (tc.empty() || !fileExists(tc)) {
        const wchar_t* candidates[] = {
            L"C:\\Program Files\\totalcmd\\TOTALCMD64.EXE",
            L"C:\\Program Files\\totalcmd\\TOTALCMD.EXE",
            L"C:\\Program Files (x86)\\totalcmd\\TOTALCMD.EXE",
            L"C:\\totalcmd\\TOTALCMD64.EXE",
            L"C:\\Total Commander\\TOTALCMD64.EXE" };
        for (auto c : candidates) if (fileExists(c)) { tc = c; break; }
    }
    if (tc.empty() || !fileExists(tc)) {
        MessageBoxW(g_main, L"Total Commander не найден. Укажите путь в настройках.", L"Total Commander", MB_ICONINFORMATION);
        return;
    }
    std::wstring cmd = quoteArg(tc) + L" /O /T /R=" + quoteArg(dir);
    runProcess(cmd, false, nullptr, 5000);
    if (!path.empty()) {
        copyToClipboard(fileNameOf(path));
        status(L"Имя файла скопировано: " + fileNameOf(path));
    }
}

// ---------- background checks: ping / uptime, the window stays alive ----------
struct CheckJob {
    std::vector<std::string> names;      // hosts to check
    std::vector<LONG> doneFlag;          // 1 = worker finished this host
    std::vector<LONG> appliedFlag;       // 1 = window thread stored the result
    std::vector<char> pingOk;
    std::vector<std::string> uptime;
    LONG total = 0, next = 0, online = 0, uptimeCount = 0;
    int applied = 0;
    bool withUptime = false, autoMode = false, running = false;
    int threadCount = 0;
};
static CheckJob g_job;
static HANDLE g_jobThread[16] = {};
static int g_jobThreads = 0;
static int g_jobShown = -1;

static DWORD WINAPI checkWorkerProc(LPVOID) {
    for (;;) {
        LONG i = InterlockedIncrement(&g_job.next) - 1;
        if (i >= g_job.total) break;
        std::string name = g_job.names[(size_t)i];
        bool ok = pingHost(name);
        if (ok) {
            InterlockedIncrement(&g_job.online);
            if (g_job.withUptime) {
                std::string up = uptimeOfHost(name);
                if (!up.empty()) {
                    g_job.uptime[(size_t)i] = up;
                    InterlockedIncrement(&g_job.uptimeCount);
                }
            }
        }
        g_job.pingOk[(size_t)i] = ok ? 1 : 0;
        InterlockedExchange(&g_job.doneFlag[(size_t)i], 1);
    }
    return 0;
}

static void startCheckJob(std::vector<std::string> names, bool withUptime, bool autoMode, int threads) {
    if (names.empty()) return;
    if (g_job.running) return;
    g_job = CheckJob();
    g_job.names = std::move(names);
    size_t n = g_job.names.size();
    g_job.doneFlag.assign(n, 0);
    g_job.appliedFlag.assign(n, 0);
    g_job.pingOk.assign(n, 0);
    g_job.uptime.assign(n, std::string());
    g_job.total = (LONG)n;
    g_job.withUptime = withUptime;
    g_job.autoMode = autoMode;
    if (threads > 16) threads = 16;
    if (threads < 1) threads = 1;
    g_job.threadCount = threads;
    g_jobThreads = 0;
    for (int i = 0; i < threads; i++) {
        HANDLE t = CreateThread(nullptr, 0, checkWorkerProc, nullptr, 0, nullptr);
        if (!t) break;
        g_jobThread[g_jobThreads++] = t;
    }
    if (g_jobThreads == 0) return;
    g_job.running = true;
    g_jobShown = -1;
    progressShow(true);
    progressSet(0, (int)n, withUptime ? L"Проверка пинга и времени работы" : L"Пинг");
    SetTimer(g_main, IDT_PROG, 250, nullptr);
}

static void stopCheckJob() {
    KillTimer(g_main, IDT_PROG);
    for (int i = 0; i < g_jobThreads; i++) {
        if (g_jobThread[i]) { WaitForSingleObject(g_jobThread[i], 2000); CloseHandle(g_jobThread[i]); g_jobThread[i] = nullptr; }
    }
    g_jobThreads = 0;
    g_job.running = false;
    progressShow(false);
    wchar_t b[300];
    if (g_job.autoMode)
        swprintf(b, 300, L"Автопроверка: доступно %ld из %ld, время работы получено %ld",
            (long)g_job.online, (long)g_job.total, (long)g_job.uptimeCount);
    else if (g_job.withUptime)
        swprintf(b, 300, L"Время работы получено для %ld из %ld", (long)g_job.uptimeCount, (long)g_job.total);
    else
        swprintf(b, 300, L"Пинг: доступно %ld из %ld", (long)g_job.online, (long)g_job.total);
    status(b);
    InvalidateRect(g_list, nullptr, TRUE);
}

// Paints finished results and the progress bar; runs on the window thread.
static void jobTick() {
    if (!g_job.running) { KillTimer(g_main, IDT_PROG); return; }
    int budget = 100;
    for (LONG i = 0; i < g_job.total && budget > 0; i++) {
        if (g_job.appliedFlag[(size_t)i]) continue;
        if (InterlockedCompareExchange(&g_job.doneFlag[(size_t)i], 1, 1) != 1) continue;
        int row = findRow(g_job.names[(size_t)i]);
        if (row >= 0) {
            Row& r = g_rows[(size_t)row];
            r[COL_PING] = g_job.pingOk[(size_t)i] ? "доступен" : "недоступен";
            dbUpdatePc(r[COL_NAME], "ping", r[COL_PING]);
            if (g_job.withUptime && !g_job.uptime[(size_t)i].empty()) {
                r[COL_UPTIME] = g_job.uptime[(size_t)i];
                dbUpdatePc(r[COL_NAME], "uptime", r[COL_UPTIME]);
            }
        }
        g_job.appliedFlag[(size_t)i] = 1;
        g_job.applied++;
        budget--;
    }
    if (g_job.applied != g_jobShown) {
        g_jobShown = g_job.applied;
        progressSet(g_job.applied, (int)g_job.total, g_job.withUptime ? L"Проверка пинга и времени работы" : L"Пинг");
        InvalidateRect(g_list, nullptr, TRUE);
    }
    if (g_job.applied >= (int)g_job.total) stopCheckJob();
}

static void pingRows(const std::vector<int>& rows) {
    std::vector<std::string> names;
    for (int idx : rows)
        if (!g_rows[(size_t)idx][COL_NAME].empty()) names.push_back(g_rows[(size_t)idx][COL_NAME]);
    startCheckJob(std::move(names), false, false, 8);
}

static void runReports(bool all) {
    BusyGuard guard;
    std::vector<std::string> names;
    if (all) for (auto& r : g_rows) names.push_back(r[COL_NAME]);
    else {
        int i = -1;
        while ((i = ListView_GetNextItem(g_list, i, LVNI_SELECTED)) >= 0)
            if (i < (int)g_view.size()) names.push_back(g_rows[(size_t)g_view[(size_t)i]][COL_NAME]);
    }
    if (names.empty()) { MessageBoxW(g_main, L"Выберите ПК в таблице", L"Репорт", MB_ICONINFORMATION); return; }
    if (g_set.scriptPath.empty() || !fileExists(g_set.scriptPath)) {
        MessageBoxW(g_main, L"Не найден скрипт report2.cmd. Укажите путь в настройках.", L"Репорт", MB_ICONWARNING);
        return;
    }
    int done = 0;
    std::wstring scriptDir = dirNameOf(g_set.scriptPath);
    std::wstring failed;
    progressShow(true);
    progressSet(0, (int)names.size(), L"Репорты");
    for (size_t k = 0; k < names.size(); k++) {
        std::string& n = names[k];
        // cmd /c: report2.cmd (bat) must run through the command processor,
        // and its folder is the working directory (the script may use relative paths)
        std::wstring cmd = L"cmd.exe /c call " + quoteArg(g_set.scriptPath) + L" " + quoteArg(u8w(n));
        int code = -1;
        std::string out = runProcess(cmd, g_set.showConsole, &code, 300000, scriptDir.c_str());
        std::wstring dir = g_set.reportDir.empty() ? defaultReportDir() : g_set.reportDir;
        std::wstring path = findReportForPc(dir, n, "");
        if (!path.empty()) {
            importReport(path, true);
            done++;
        } else {
            wchar_t b[512];
            swprintf(b, 512, L"%ls — нет файла отчёта, код %d\n%ls", u8w(n).c_str(), code, u8w(trim(out)).c_str());
            failed += std::wstring(b) + L"\n";
        }
        progressSet((int)k + 1, (int)names.size(), L"Репорты");
    }
    progressShow(false);
    reloadAll();
    std::wstring msg = L"Собрано отчётов: " + std::to_wstring(done);
    if (!failed.empty()) msg += L"\nНе получилось:\n" + failed.substr(0, 1200);
    MessageBoxW(g_main, msg.c_str(), L"Репорт", MB_ICONINFORMATION);
}

static void uptimeSelected() {
    std::vector<int> rows;
    int i = -1;
    while ((i = ListView_GetNextItem(g_list, i, LVNI_SELECTED)) >= 0)
        if (i < (int)g_view.size()) rows.push_back(g_view[(size_t)i]);
    if (rows.empty()) for (int k = 0; k < (int)g_rows.size(); k++) rows.push_back(k);
    std::vector<std::string> names;
    for (int idx : rows)
        if (!g_rows[(size_t)idx][COL_NAME].empty()) names.push_back(g_rows[(size_t)idx][COL_NAME]);
    startCheckJob(std::move(names), true, false, 8);
}

// ---- hourly auto check: same background job, progress shown in the status row ----
static void startAutoCheck() {
    std::vector<std::string> names;
    for (auto& r : g_rows) if (!r[COL_NAME].empty()) names.push_back(r[COL_NAME]);
    startCheckJob(std::move(names), true, true, 8);
}

static void autoTick() {
    if (!g_set.autoCheck) return;
    if (g_job.running) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    if (st.wHour < AUTO_FROM_HOUR || st.wHour > AUTO_TO_HOUR) return;
    if (g_autoLastHour == st.wHour) return;
    g_autoLastHour = st.wHour;
    startAutoCheck();
}

static void requestAd() {
    BusyGuard guard;
    std::vector<int> rows;
    int i = -1;
    while ((i = ListView_GetNextItem(g_list, i, LVNI_SELECTED)) >= 0)
        if (i < (int)g_view.size()) rows.push_back(g_view[(size_t)i]);
    if (rows.empty()) for (int k = 0; k < (int)g_rows.size(); k++) rows.push_back(k);
    std::wstring script = g_set.adScript;
    if (script.empty() || !fileExists(script)) script = joinPath(exeDir(), L"ad_lookup.ps1");
    if (!fileExists(script)) {
        MessageBoxW(g_main, L"Не найден ad_lookup.ps1. Укажите путь в настройках.", L"AD", MB_ICONWARNING);
        return;
    }
    std::vector<std::pair<std::string, std::string>> exceptions;
    loadExceptions(joinPath(exeDir(), L"exceptions.txt"), exceptions);
    auto excepted = [&](const std::string& host, const std::string& user) {
        for (auto& e : exceptions) {
            if (iequals(e.first, host) && (e.second.empty() || iequals(e.second, user))) return true;
        }
        return false;
    };
    int okCount = 0, mism = 0, skipped = 0;
    std::wstring problems;
    progressShow(true);
    progressSet(0, (int)rows.size(), L"Запрос AD");
    for (size_t k = 0; k < rows.size(); k++) {
        int idx = rows[k];
        Row& r = g_rows[(size_t)idx];
        AdInfo info;
        progressSet((int)k, (int)rows.size(), L"Запрос AD");
        if (!adLookup(script, r[COL_NAME], info)) { skipped++; continue; }
        if (info.userDisabled) { skipped++; continue; }
        std::string nowUser = r[COL_FIO];
        (void)nowUser;
        if (info.nameMismatch && !excepted(r[COL_NAME], info.login)) {
            mism++;
            problems += u8w(r[COL_NAME]) + L": в AD числится за " + u8w(info.login) + L"\n";
            continue;
        }
        if (!info.fio.empty()) r[COL_FIO] = info.fio;
        if (!info.dept.empty()) r[COL_DEPT] = info.dept;
        if (!info.pos.empty()) r[COL_POS] = info.pos;
        if (!info.loc.empty()) r[COL_LOC] = info.loc;
        if (!info.phone.empty()) r[COL_PHONE] = info.phone;
        if (!info.os.empty()) r[COL_OS] = info.os;
        if (!info.osbuild.empty()) r[COL_OSBUILD] = info.osbuild;
        if (r[COL_NR].empty()) r[COL_NR] = std::to_string(dbNextNumber());
        dbSaveRow(r);
        okCount++;
    }
    progressSet((int)rows.size(), (int)rows.size(), L"Запрос AD");
    progressShow(false);
    refreshListKeepSelection(selectedRow());
    std::wstring msg = L"Обновлено из AD: " + std::to_wstring(okCount) +
        L"\nНе найдено/отключено: " + std::to_wstring(skipped) +
        L"\nНесовпадение имени ПК: " + std::to_wstring(mism);
    if (!problems.empty()) msg += L"\n\n" + problems + L"\nДобавьте такие пары в exceptions.txt";
    MessageBoxW(g_main, msg.c_str(), L"Запрос данных из AD", MB_ICONINFORMATION);
}

static void doImport() {
    BusyGuard guard;
    wchar_t file[MAX_PATH * 2] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_main;
    ofn.lpstrFilter = L"Таблицы (*.xlsx;*.xls;*.csv;*.txt)\0*.xlsx;*.xls;*.csv;*.txt\0Все файлы (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;
    std::vector<Row> in;
    std::string err;
    if (!importRows(file, in, err)) {
        MessageBoxW(g_main, u8w(err).c_str(), L"Импорт", MB_ICONWARNING);
        return;
    }
    int added = 0, updated = 0;
    for (auto& r : in) {
        int idx = findRow(r[COL_NAME]);
        if (idx >= 0) {
            Row& dst = g_rows[(size_t)idx];
            for (int c = 0; c < COL_COUNT; c++)
                if (!r[c].empty()) dst[c] = r[c];
            if (dst[COL_NR].empty()) dst[COL_NR] = std::to_string(dbNextNumber());
            dbSaveRow(dst);
            updated++;
        } else {
            r[COL_NR] = r[COL_NR].empty() ? std::to_string(dbNextNumber()) : r[COL_NR];
            dbSaveRow(r);
            g_rows.push_back(r);
            added++;
        }
    }
    reloadAll();
    MessageBoxW(g_main, (L"Добавлено: " + std::to_wstring(added) + L", обновлено: " + std::to_wstring(updated)).c_str(),
        L"Импорт", MB_ICONINFORMATION);
}

static void doExport() {
    BusyGuard guard;
    wchar_t file[MAX_PATH * 2] = L"pcbase";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_main;
    ofn.lpstrFilter = L"Excel (*.xlsx)\0*.xlsx\0Excel 97-2003 (*.xls)\0*.xls\0CSV (*.csv)\0*.csv\0Текст (*.txt)\0*.txt\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrDefExt = L"xlsx";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) return;
    ExportFormat fmt = FMT_XLSX;
    switch (ofn.nFilterIndex) {
    case 2: fmt = FMT_XLS; break;
    case 3: fmt = FMT_CSV; break;
    case 4: fmt = FMT_TXT; break;
    default: fmt = FMT_XLSX;
    }
    std::vector<Row> out;
    for (int i : g_view) out.push_back(g_rows[(size_t)i]);
    std::string err;
    if (!exportRows(file, fmt, out, err)) {
        MessageBoxW(g_main, u8w(err).c_str(), L"Экспорт", MB_ICONWARNING);
        return;
    }
    status(L"Экспортировано строк: " + std::to_wstring(out.size()));
    MessageBoxW(g_main, L"Экспорт выполнен", L"Экспорт", MB_ICONINFORMATION);
}

static void refreshReference(int which, const wchar_t* title) {
    int n = dbRefreshReference(which);
    std::string info = dbReferenceInfo(which);
    std::wstring msg = std::wstring(title) + L"\nЗаписей: " + u8w(info) + L"\nИзменено: " + std::to_wstring(n);
    MessageBoxW(g_main, msg.c_str(), title, MB_ICONINFORMATION);
}

// ---------- layout ----------
static void layout(HWND h) {
    if (!g_list || IsIconic(h)) return;
    RECT rc;
    GetClientRect(h, &rc);
    int W = rc.right, H = rc.bottom;
    if (W < 200 || H < 200) return;
    int pad = 8;
    int y = 8;
    auto place = [&](HWND w, int x, int yy, int cw, int ch) {
        if (w) SetWindowPos(w, nullptr, x, yy, cw, ch, SWP_NOZORDER);
    };
    // buttons row 1
    const int b1[] = { IDC_REP_SEL, IDC_REP_ALL, IDC_IMP_REPORTS, IDC_PING_SEL, IDC_PING_ALL, IDC_UPTIME, IDC_AD };
    int avail = W - pad * 2 - 200;
    int bw = (avail - 6 * 4) / 7;
    for (int i = 0; i < 7; i++) place(GetDlgItem(h, b1[i]), pad + i * (bw + 4), y, bw, 26);
    place(GetDlgItem(h, IDC_SETTINGS), W - pad - 192, y, 192, 26);
    y += 30;
    // buttons row 2
    const int b2[] = { IDC_IMPORT, IDC_EXPORT, IDC_REF_SOCK, IDC_REF_DRIVE, IDC_REF_MON, IDC_OPEN_REPORT, IDC_SHOW_REPORT };
    int bw2 = (W - pad * 2 - 6 * 4) / 7;
    for (int i = 0; i < 7; i++) place(GetDlgItem(h, b2[i]), pad + i * (bw2 + 4), y, bw2, 26);
    y += 32;
    // filter row
    place(GetDlgItem(h, 3001), pad, y + 3, 52, 20);
    place(g_search, pad + 54, y, 210, 24);
    int fx = pad + 54 + 210 + 8;
    int slotW = (W - pad * 2 - (fx - pad) - 90 - 8) / 3;
    for (int i = 0; i < 3; i++) {
        int x = fx + i * (slotW + 4);
        place(g_filter[i], x, y, slotW - 34, 24);
        place(g_filterBtn[i], x + slotW - 32, y, 32, 24);
    }
    place(GetDlgItem(h, IDC_RESET), W - pad - 80, y, 80, 24);
    y += 30;

    int statusH = 28;
    int bottomH = 202;
    int listH = H - y - bottomH - statusH - pad * 2 - 6;
    if (listH < 100) listH = 100;
    place(g_list, pad, y, W - pad * 2, listH);
    y += listH + 6;

    int leftW = (W - pad * 3) / 2;
    place(GetDlgItem(h, IDC_GRP_MANUAL), pad, y, leftW, bottomH);
    place(GetDlgItem(h, IDC_GRP_DETAILS), pad * 2 + leftW, y, W - pad * 3 - leftW, bottomH);

    int bx = pad + 10, by = y + 20;
    int labelW = 112;
    int editW = (leftW - 20 - 2 * labelW - 10) / 2;
    if (editW < 90) editW = 90;
    int editX2 = bx + labelW + editW + 10;
    const int l1[] = { IDC_E_DEPT, IDC_E_FIO, IDC_E_POS, IDC_E_LOC, IDC_E_NAME };
    for (int i = 0; i < 5; i++) {
        SetWindowPos(GetDlgItem(h, 3002 + i), nullptr, bx, by + i * 26 + 4, labelW, 20, SWP_NOZORDER);
        place(GetDlgItem(h, l1[i]), bx + labelW, by + i * 26, editW, 23);
    }
    const int l2[] = { IDC_E_PHONE, IDC_E_INV, IDC_E_SERIAL };
    for (int i = 0; i < 3; i++) {
        SetWindowPos(GetDlgItem(h, 3007 + i), nullptr, editX2, by + i * 26 + 4, labelW, 20, SWP_NOZORDER);
        place(GetDlgItem(h, l2[i]), editX2 + labelW, by + i * 26, editW, 23);
    }
    SetWindowPos(GetDlgItem(h, 3010), nullptr, editX2, by + 3 * 26 + 4, labelW, 20, SWP_NOZORDER);
    place(g_edits[8], editX2 + labelW, by + 3 * 26, editW, 23);

    int btnY = y + bottomH - 34;
    place(GetDlgItem(h, IDC_SAVE), bx, btnY, 92, 26);
    place(GetDlgItem(h, IDC_ADD), bx + 98, btnY, 108, 26);
    place(GetDlgItem(h, IDC_DEL), bx + 212, btnY, 92, 26);
    place(g_details, pad * 2 + leftW + 8, y + 20, W - pad * 3 - leftW - 16, bottomH - 28);
    int progW = 300;
    place(g_progress, W - pad - progW, H - statusH + 4, progW, statusH - 10);
    place(g_status, pad, H - statusH, W - pad * 2 - progW - 8, statusH - 4);
    RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW | RDW_ALLCHILDREN);
}

// ---------- main window ----------
static LRESULT CALLBACK MainProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE:
        g_main = h;
        return 0;
    case WM_TIMER:
        if (w == IDT_AUTO) { autoTick(); return 0; }
        if (w == IDT_PROG) { jobTick(); return 0; }
        break;
    case WM_SIZE:
        if (g_list && w != SIZE_MINIMIZED) {
            RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE);
            layout(h);
        }
        return 0;
    case WM_GETMINMAXINFO: {
        auto mmi = (MINMAXINFO*)l;
        mmi->ptMinTrackSize.x = 1000;
        mmi->ptMinTrackSize.y = 600;
        return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN: {
        HBRUSH b = onCtlColor((HDC)w, (HWND)l, m);
        if (b) return (LRESULT)b;
        break;
    }
    case WM_ERASEBKGND: {
        RECT rc;
        GetClientRect(h, &rc);
        FillRect((HDC)w, &rc, g_bgBrush ? g_bgBrush : (HBRUSH)(COLOR_BTNFACE + 1));
        return 1;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        FillRect(dc, &rc, g_bgBrush ? g_bgBrush : (HBRUSH)(COLOR_BTNFACE + 1));
        EndPaint(h, &ps);
        return 0;
    }
    case WM_NOTIFY: {
        auto nm = (LPNMHDR)l;
        if (nm->idFrom == IDC_LIST) {
            if (nm->code == LVN_GETDISPINFOW) {
                auto di = (NMLVDISPINFOW*)l;
                if (di->item.iSubItem < 0 || di->item.iSubItem >= COL_COUNT) return 0;
                if (di->item.iItem < 0 || di->item.iItem >= (int)g_view.size()) return 0;
                static std::wstring buf;
                int r = g_view[(size_t)di->item.iItem];
                buf = u8w(cellText(g_rows[(size_t)r], di->item.iSubItem, di->item.iItem));
                di->item.pszText = (LPWSTR)buf.c_str();
                return 0;
            }
            if (nm->code == LVN_ITEMCHANGED) {
                onSelectionChanged();
                return 0;
            }
            if (nm->code == NM_CLICK || nm->code == NM_RCLICK) {
                auto nmc = (LPNMITEMACTIVATE)l;
                if (nmc->iItem >= 0) {
                    bool onItem = false;
                    // Always use subItemFromPoint; iSubItem is unreliable for virtual lists.
                    int sub = subItemFromPoint(nmc->iItem, nmc->ptAction, &onItem);
                    if (sub >= 0 && sub < COL_COUNT) g_lastSubItem = sub;
                }
                return 0;
            }
            if (nm->code == LVN_COLUMNCLICK) {
                auto nmlv = (LPNMLISTVIEW)l;
                int col = nmlv->iSubItem;
                if (g_sortCol == col) g_sortAsc = !g_sortAsc;
                else { g_sortCol = col; g_sortAsc = true; }
                sortView();
                return 0;
            }
            if (nm->code == NM_CUSTOMDRAW) {
                auto cd = (LPNMLVCUSTOMDRAW)l;
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT | CDDS_SUBITEM) {
                    int row = (int)cd->nmcd.dwItemSpec;
                    if (row >= 0 && row < (int)g_view.size() && cd->iSubItem == COL_PING) {
                        const std::string& v = g_rows[(size_t)g_view[(size_t)row]][COL_PING];
                        std::string lv = lowerAscii(v);
                        if (!lv.empty()) {
                            if (lv.find("недоступ") != std::string::npos) cd->clrText = RGB(200, 30, 30);
                            else if (lv.find("доступ") != std::string::npos) cd->clrText = RGB(20, 140, 60);
                        }
                    }
                    return CDRF_DODEFAULT;
                }
                return CDRF_DODEFAULT;
            }
        }
        break;
    }
    case WM_COMMAND: {
        // One long action at a time; the window keeps painting while it runs.
        if (InterlockedCompareExchange(&g_busy, 1, 1) != 0) { MessageBeep(MB_ICONASTERISK); return 0; }
        int id = LOWORD(w);
        switch (id) {
        case IDC_SETTINGS: {
            static bool reg = false;
            if (!reg) {
                WNDCLASSW wc{};
                wc.lpfnWndProc = SettingsProc;
                wc.hInstance = g_inst;
                wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
                wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
                wc.lpszClassName = L"PcSettings";
                RegisterClassW(&wc);
                reg = true;
            }
            RECT r{ 0, 0, 680, 360 };
            AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU, FALSE);
            g_setState = SettingsState();
            HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"PcSettings", L"Настройки",
                WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
                r.right - r.left, r.bottom - r.top, h, nullptr, g_inst, nullptr);
            if (!dlg) return 0;
            RECT mr;
            GetWindowRect(h, &mr);
            SetWindowPos(dlg, nullptr, (mr.left + mr.right) / 2 - (r.right - r.left) / 2,
                (mr.top + mr.bottom) / 2 - (r.bottom - r.top) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
            EnableWindow(h, FALSE);
            MSG msg;
            while (!g_setState.done && GetMessageW(&msg, nullptr, 0, 0)) {
                if (!IsDialogMessageW(dlg, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
            }
            EnableWindow(h, TRUE);
            if (g_setState.ok) {
                if (g_set.adScript.empty()) g_set.adScript = joinPath(exeDir(), L"ad_lookup.ps1");
                applyTheme(h);
                g_set.save();
            }
            return 0;
        }
        case IDC_REP_SEL: runReports(false); return 0;
        case IDC_REP_ALL: runReports(true); return 0;
        case IDC_IMP_REPORTS: importReportsFromDir(); return 0;
        case IDC_PING_SEL: {
            std::vector<int> rows;
            int i = -1;
            while ((i = ListView_GetNextItem(g_list, i, LVNI_SELECTED)) >= 0)
                if (i < (int)g_view.size()) rows.push_back(g_view[(size_t)i]);
            if (rows.empty()) { MessageBoxW(h, L"Выберите ПК", L"Пинг", MB_ICONINFORMATION); return 0; }
            pingRows(rows);
            return 0;
        }
        case IDC_PING_ALL: {
            std::vector<int> rows;
            for (int i = 0; i < (int)g_rows.size(); i++) rows.push_back(i);
            pingRows(rows);
            return 0;
        }
        case IDC_UPTIME: uptimeSelected(); return 0;
        case IDC_AD: requestAd(); return 0;
        case IDC_IMPORT: doImport(); return 0;
        case IDC_EXPORT: doExport(); return 0;
        case IDC_REF_SOCK: refreshReference(0, L"Обновить сокеты"); return 0;
        case IDC_REF_DRIVE: refreshReference(2, L"Обновить базу HDD/SSD"); return 0;
        case IDC_REF_MON: refreshReference(1, L"Обновить мониторы"); return 0;
        case IDC_OPEN_REPORT: openSelectedReport(); return 0;
        case IDC_SHOW_REPORT: showReportInTotalCommander(); return 0;
        case IDC_SAVE: saveFields(); return 0;
        case IDC_ADD: addPc(); return 0;
        case IDC_DEL: deleteSelected(); return 0;
        case IDC_RESET:
            SetWindowTextW(g_search, L"");
            for (int i = 0; i < 3; i++) {
                g_filterVals[(size_t)i].clear();
                g_filterCol[i] = -1;
                SendMessageW(g_filter[i], CB_SETCURSEL, 0, 0);
            }
            updateFilterButtons();
            applyFilter();
            return 0;
        }
        if (id == IDC_SEARCH && HIWORD(w) == EN_CHANGE) { applyFilter(); return 0; }
        if ((id == IDC_FILTER1 || id == IDC_FILTER2 || id == IDC_FILTER3) && HIWORD(w) == CBN_SELCHANGE) {
            int slot = id - IDC_FILTER1;
            g_filterCol[slot] = (int)SendMessageW(g_filter[slot], CB_GETCURSEL, 0, 0) - 1;
            g_filterVals[(size_t)slot].clear();
            updateFilterButtons();
            applyFilter();
            return 0;
        }
        if (id == IDC_FVAL1 || id == IDC_FVAL2 || id == IDC_FVAL3) {
            filterPickValues(id - IDC_FVAL1);
            return 0;
        }
        if (id == IDC_E_NAME && HIWORD(w) == 0) return 0;
        break;
    }
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY: {
        KillTimer(h, IDT_AUTO);
        WINDOWPLACEMENT wp{ sizeof(wp) };
        GetWindowPlacement(h, &wp);
        bool maximized = wp.showCmd == SW_SHOWMAXIMIZED;
        RECT r = wp.rcNormalPosition;
        g_set.hasRect = true;
        g_set.winRect = r;
        if (maximized) g_set.winRect = r;
        g_set.colCount = 0;
        for (int c = 0; c < COL_COUNT; c++) g_set.cols[g_set.colCount++] = ListView_GetColumnWidth(g_list, c);
        g_set.save();
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

static HWND makeLabel(HWND parent, int id, const wchar_t* text) {
    HWND h = CreateWindowW(L"STATIC", text, WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, g_inst, nullptr);
    SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);
    return h;
}
static HWND makeButton(HWND parent, int id, const wchar_t* text) {
    HWND h = CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10,
        parent, (HMENU)(INT_PTR)id, g_inst, nullptr);
    SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);
    return h;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
    g_inst = inst;
    g_uiThreadId = GetCurrentThreadId();
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS };
    InitCommonControlsEx(&icc);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    g_set.load();
    if (g_set.reportDir.empty()) g_set.reportDir = defaultReportDir();
    if (g_set.scriptPath.empty()) {
        std::wstring p = joinPath(exeDir(), L"report2.cmd");
        if (fileExists(p)) g_set.scriptPath = p;
    }
    if (g_set.adScript.empty()) g_set.adScript = joinPath(exeDir(), L"ad_lookup.ps1");

    std::string err;
    if (!dbOpenAll(err)) {
        MessageBoxW(nullptr, u8w(err).c_str(), L"База данных", MB_ICONERROR);
        return 1;
    }
    g_rows = dbLoadAll();

    NONCLIENTMETRICSW ncm{ sizeof(ncm) };
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW lf = ncm.lfMessageFont;
    lf.lfWeight = FW_BOLD;
    g_fontBold = CreateFontIndirectW(&lf);

    WNDCLASSW wc{};
    wc.lpfnWndProc = MainProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"PcBaseMain";
    wc.hIcon = LoadIconW(g_inst, L"APPICON");
    if (!wc.hIcon) wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassW(&wc);

    int W = 1400, H = 860;
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (g_set.hasRect) { x = g_set.winRect.left; y = g_set.winRect.top; W = g_set.winRect.right; H = g_set.winRect.bottom; }
    g_main = CreateWindowExW(0, L"PcBaseMain", L"База компьютеров (AIDA64)",
        WS_OVERLAPPEDWINDOW, x, y, W, H, nullptr, nullptr, inst, nullptr);
    if (!g_main) return 1;

    HWND h = g_main;
    {
        HICON big = (HICON)LoadImageW(inst, L"APPICON", IMAGE_ICON,
            GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
        HICON small = (HICON)LoadImageW(inst, L"APPICON", IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
        if (big) SendMessageW(g_main, WM_SETICON, ICON_BIG, (LPARAM)big);
        if (small) SendMessageW(g_main, WM_SETICON, ICON_SMALL, (LPARAM)small);
    }
    {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        g_autoLastHour = st.wHour;   // no check right after start, wait for the next hour
        SetTimer(h, IDT_AUTO, 30000, nullptr);
    }
    makeButton(h, IDC_SETTINGS, L"Настройки");

    const int b1[] = { IDC_REP_SEL, IDC_REP_ALL, IDC_IMP_REPORTS, IDC_PING_SEL, IDC_PING_ALL, IDC_UPTIME, IDC_AD };
    const wchar_t* t1[] = { L"Репорт для выбранных", L"Репорт для всех", L"Импорт репортов", L"Пинг выбранных",
        L"Пинг всех", L"Время работы ПК", L"Запросить данные из AD" };
    for (int i = 0; i < 7; i++) makeButton(h, b1[i], t1[i]);
    const int b2[] = { IDC_IMPORT, IDC_EXPORT, IDC_REF_SOCK, IDC_REF_DRIVE, IDC_REF_MON, IDC_OPEN_REPORT, IDC_SHOW_REPORT };
    const wchar_t* t2[] = { L"Импорт (xls/xlsx/csv/txt)...", L"Экспорт...", L"Обновить сокеты",
        L"Обновить базу HDD/SSD", L"Обновить мониторы", L"Открыть репорт", L"Показать в Total Commander" };
    for (int i = 0; i < 7; i++) makeButton(h, b2[i], t2[i]);

    makeLabel(h, 3001, L"Поиск:");
    g_search = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 10, 10, h, (HMENU)IDC_SEARCH, inst, nullptr);
    SendMessageW(g_search, WM_SETFONT, (WPARAM)g_font, TRUE);
    for (int i = 0; i < 3; i++) {
        g_filter[i] = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            0, 0, 10, 400, h, (HMENU)(INT_PTR)(IDC_FILTER1 + i), inst, nullptr);
        SendMessageW(g_filter[i], WM_SETFONT, (WPARAM)g_font, TRUE);
        g_filterBtn[i] = makeButton(h, IDC_FVAL1 + i, L"\x25BE");
    }
    makeButton(h, IDC_RESET, L"Сброс");

    g_list = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS,
        0, 0, 10, 10, h, (HMENU)IDC_LIST, inst, nullptr);
    SendMessageW(g_list, WM_SETFONT, (WPARAM)g_font, TRUE);
    ListView_SetExtendedListViewStyle(g_list, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    SetWindowTheme(g_list, L"Explorer", nullptr);
    {
        static std::vector<std::wstring> titles;
        if (titles.empty()) for (int i = 0; i < COL_COUNT; i++) titles.push_back(u8w(g_cols[i].title));
        for (int c = 0; c < COL_COUNT; c++) {
            LVCOLUMNW col{};
            col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            col.pszText = (LPWSTR)titles[(size_t)c].c_str();
            col.cx = (c < g_set.colCount && g_set.cols[c] > 20) ? g_set.cols[c] : g_cols[c].width;
            col.iSubItem = c;
            ListView_InsertColumn(g_list, c, &col);
        }
    }
    SetWindowLongPtrW(g_list, GWLP_USERDATA, (LONG_PTR)SetWindowLongPtrW(g_list, GWLP_WNDPROC, (LONG_PTR)ListProc));

    const wchar_t* lblLeft[5] = { L"Подразделение, код", L"ФИО:", L"Должность:", L"Местоположение:", L"Имя ПК:" };
    for (int i = 0; i < 5; i++) makeLabel(h, 3002 + i, lblLeft[i]);
    const wchar_t* lblRight[3] = { L"Телефон:", L"Инвентарный №:", L"Серийный №:" };
    for (int i = 0; i < 3; i++) makeLabel(h, 3007 + i, lblRight[i]);
    makeLabel(h, 3010, L"Примечание:");

    for (int i = 0; i < 5; i++) {
        HWND e = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            0, 0, 10, 10, h, (HMENU)(INT_PTR)(IDC_E_DEPT + i), inst, nullptr);
        SendMessageW(e, WM_SETFONT, (WPARAM)g_font, TRUE);
        g_edits[i] = e;
    }
    for (int i = 0; i < 3; i++) {
        HWND e = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            0, 0, 10, 10, h, (HMENU)(INT_PTR)(IDC_E_PHONE + i), inst, nullptr);
        SendMessageW(e, WM_SETFONT, (WPARAM)g_font, TRUE);
    }
    {
        HWND e = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            0, 0, 10, 10, h, (HMENU)IDC_E_NOTE, inst, nullptr);
        SendMessageW(e, WM_SETFONT, (WPARAM)g_font, TRUE);
    }
    g_edits[5] = GetDlgItem(h, IDC_E_PHONE);
    g_edits[6] = GetDlgItem(h, IDC_E_INV);
    g_edits[7] = GetDlgItem(h, IDC_E_SERIAL);
    g_edits[8] = GetDlgItem(h, IDC_E_NOTE);

    makeButton(h, IDC_SAVE, L"Сохранить");
    makeButton(h, IDC_ADD, L"Добавить ПК...");
    makeButton(h, IDC_DEL, L"Удалить");

    HWND grp1 = CreateWindowW(L"BUTTON", L" Данные, вводимые вручную (включая Имя ПК и Примечание) ",
        WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 0, 0, 10, 10, h, (HMENU)IDC_GRP_MANUAL, inst, nullptr);
    SendMessageW(grp1, WM_SETFONT, (WPARAM)g_font, TRUE);
    HWND grp2 = CreateWindowW(L"BUTTON", L" Все данные выбранного ПК ",
        WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 0, 0, 10, 10, h, (HMENU)IDC_GRP_DETAILS, inst, nullptr);
    SendMessageW(grp2, WM_SETFONT, (WPARAM)g_font, TRUE);
    SetWindowPos(grp1, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(grp2, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    g_details = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
        0, 0, 10, 10, h, (HMENU)IDC_DETAILS, inst, nullptr);
    SendMessageW(g_details, WM_SETFONT, (WPARAM)g_font, TRUE);

    g_status = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS,
        0, 0, 10, 10, h, (HMENU)IDC_STATUS, inst, nullptr);
    SendMessageW(g_status, WM_SETFONT, (WPARAM)g_font, TRUE);

    g_progress = CreateWindowExW(0, PROGRESS_CLASSW, L"", WS_CHILD | PBS_SMOOTH,
        0, 0, 10, 16, h, (HMENU)IDC_PROGRESS, inst, nullptr);
    SendMessageW(g_progress, PBM_SETRANGE32, 0, 1);

    applyTheme(h);
    layout(h);
    fillFilterCombos();
    applyFilter();
    if (!g_view.empty()) {
        ListView_SetItemState(g_list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        onSelectionChanged();
    }

    if (g_set.hasRect) {
        SetWindowPos(h, nullptr, x, y, W, H, SWP_NOZORDER);
        ShowWindow(h, SW_SHOWMAXIMIZED);
    } else {
        ShowWindow(h, SW_SHOWMAXIMIZED);
    }
    UpdateWindow(h);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    dbCloseAll();
    CoUninitialize();
    return 0;
}
