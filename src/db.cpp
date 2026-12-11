#include "db.h"
#include "sqlite3.h"
#include <map>
#include <set>

// One sqlite connection is shared by the UI thread and the auto-check threads.
// Serialize the small single-row writes so a write can never overlap.
struct DbLock {
    CRITICAL_SECTION cs;
    DbLock() { InitializeCriticalSection(&cs); }
    ~DbLock() { DeleteCriticalSection(&cs); }
};
static DbLock g_dbLock;

const ColDef g_cols[COL_COUNT] = {
    { "№", 44, "nr" },
    { "Подразделение, код", 160, "dept" },
    { "ФИО", 180, "fio" },
    { "Должность", 150, "pos" },
    { "Местоположение", 160, "loc" },
    { "Телефон", 100, "phone" },
    { "Инв. №", 70, "inv" },
    { "Серийный №", 110, "serial" },
    { "Примечание", 140, "note" },
    { "Имя ПК", 110, "name" },
    { "Доступность", 100, "ping" },
    { "IP-адрес", 105, "ip" },
    { "Время работы ПК", 105, "uptime" },
    { "Процессор", 185, "cpu" },
    { "Сокет", 70, "socket" },
    { "Материнская плата", 175, "mb" },
    { "ОЗУ: тип", 70, "ramtype" },
    { "ОЗУ: объём", 75, "ramsize" },
    { "ОЗУ: частота", 80, "ramfreq" },
    { "ОЗУ: слоты", 75, "ramslots" },
    { "Диски: модель", 190, "diskmodel" },
    { "Диски: тип", 70, "disktype" },
    { "Диски: подключение", 90, "diskif" },
    { "Диски: объём", 90, "disksize" },
    { "Диски: количество", 55, "diskcnt" },
    { "Видеокарта: модель", 170, "gpu" },
    { "Видеокарта: объём", 80, "vram" },
    { "Монитор: модель", 140, "monmodel" },
    { "Монитор: диагональ", 80, "mondiag" },
    { "Монитор: серийный номер", 110, "monsn" },
    { "ОС", 165, "os" },
    { "ОС: версия и сборка", 150, "osbuild" },
    { "ОС: разрядность", 80, "osbit" },
    { "Дата репорта", 90, "date" },
    { "Файл репорта", 220, "file" },
};

static sqlite3* g_users = nullptr;
static sqlite3* g_pc = nullptr;
static sqlite3* g_mon = nullptr;
static sqlite3* g_sock = nullptr;
static sqlite3* g_drive = nullptr;

static std::string dbPath(const wchar_t* name) { return w8(joinPath(exeDir(), name)); }

static bool exec(sqlite3* db, const std::string& sql, std::string* err = nullptr) {
    char* msg = nullptr;
    int rc = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &msg);
    if (rc != SQLITE_OK) {
        if (err) *err = msg ? msg : "sqlite error";
        sqlite3_free(msg);
        return false;
    }
    return true;
}
static std::vector<std::string> tableCols(sqlite3* db, const char* table) {
    std::vector<std::string> out;
    sqlite3_stmt* st = nullptr;
    std::string sql = std::string("PRAGMA table_info(") + table + ")";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) out.push_back((const char*)sqlite3_column_text(st, 1));
    }
    sqlite3_finalize(st);
    return out;
}
static bool tableExists(sqlite3* db, const char* table) {
    sqlite3_stmt* st = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?", -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, table, -1, SQLITE_TRANSIENT);
        ok = sqlite3_step(st) == SQLITE_ROW;
    }
    sqlite3_finalize(st);
    return ok;
}

// Creates a table with the requested column order; if the existing table has another
// order or misses columns, it is rebuilt and the data is copied by column name.
static bool ensureTable(sqlite3* db, const char* table, const std::string& createSql,
                        const std::vector<std::pair<std::string, std::string>>& cols) {
    bool exists = tableExists(db, table);
    auto have = exists ? tableCols(db, table) : std::vector<std::string>{};
    bool needRebuild = !exists || have.size() != cols.size();
    if (!needRebuild) {
        for (size_t i = 0; i < cols.size(); i++)
            if (have[i] != cols[i].first) { needRebuild = true; break; }
    }
    if (!needRebuild) return true;

    std::string newName = std::string(table) + "_new";
    exec(db, std::string("DROP TABLE IF EXISTS ") + newName);
    if (!exec(db, createSql)) return false;
    if (exists && !have.empty()) {
        std::vector<std::string> common;
        for (auto& c : cols)
            if (std::find(have.begin(), have.end(), c.first) != have.end()) common.push_back(c.first);
        if (!common.empty()) {
            std::string list;
            for (size_t i = 0; i < common.size(); i++) { if (i) list += ","; list += "\"" + common[i] + "\""; }
            std::string sql = "INSERT INTO " + newName + " (" + list + ") SELECT " + list + " FROM " + table;
            if (!exec(db, sql)) return false;
        }
    }
    if (!exec(db, std::string("DROP TABLE ") + table)) return false;
    if (!exec(db, std::string("ALTER TABLE ") + newName + " RENAME TO " + table)) return false;
    return true;
}

static bool ensureSchema(std::string& err) {
    std::string usersCreate =
        "CREATE TABLE pc_user_new ("
        " nr INTEGER PRIMARY KEY AUTOINCREMENT,"
        " pc_name TEXT NOT NULL DEFAULT '' COLLATE NOCASE UNIQUE,"
        " dept TEXT NOT NULL DEFAULT '',"
        " fio TEXT NOT NULL DEFAULT '',"
        " pos TEXT NOT NULL DEFAULT '',"
        " loc TEXT NOT NULL DEFAULT '',"
        " phone TEXT NOT NULL DEFAULT '',"
        " inv TEXT NOT NULL DEFAULT '',"
        " serial TEXT NOT NULL DEFAULT '',"
        " note TEXT NOT NULL DEFAULT '')";
    std::vector<std::pair<std::string, std::string>> ucols = {
        {"nr","INTEGER"},{"pc_name","TEXT"},{"dept","TEXT"},{"fio","TEXT"},{"pos","TEXT"},
        {"loc","TEXT"},{"phone","TEXT"},{"inv","TEXT"},{"serial","TEXT"},{"note","TEXT"}};
    if (!ensureTable(g_users, "pc_user", usersCreate, ucols)) { err = "users.sqlite3: не удалось создать таблицу"; return false; }

    std::string pcCreate =
        "CREATE TABLE pc_new ("
        " name TEXT NOT NULL DEFAULT '' PRIMARY KEY COLLATE NOCASE,"
        " ping TEXT NOT NULL DEFAULT '',"
        " ip TEXT NOT NULL DEFAULT '',"
        " uptime TEXT NOT NULL DEFAULT '',"
        " cpu TEXT NOT NULL DEFAULT '',"
        " socket TEXT NOT NULL DEFAULT '',"
        " mb TEXT NOT NULL DEFAULT '',"
        " ramtype TEXT NOT NULL DEFAULT '',"
        " ramsize TEXT NOT NULL DEFAULT '',"
        " ramfreq TEXT NOT NULL DEFAULT '',"
        " ramslots TEXT NOT NULL DEFAULT '',"
        " diskmodel TEXT NOT NULL DEFAULT '',"
        " disktype TEXT NOT NULL DEFAULT '',"
        " diskif TEXT NOT NULL DEFAULT '',"
        " disksize TEXT NOT NULL DEFAULT '',"
        " diskcnt TEXT NOT NULL DEFAULT '',"
        " gpu TEXT NOT NULL DEFAULT '',"
        " vram TEXT NOT NULL DEFAULT '',"
        " monmodel TEXT NOT NULL DEFAULT '',"
        " mondiag TEXT NOT NULL DEFAULT '',"
        " monsn TEXT NOT NULL DEFAULT '',"
        " os TEXT NOT NULL DEFAULT '',"
        " osbuild TEXT NOT NULL DEFAULT '',"
        " osbit TEXT NOT NULL DEFAULT '',"
        " date TEXT NOT NULL DEFAULT '',"
        " file TEXT NOT NULL DEFAULT '',"
        " inv TEXT NOT NULL DEFAULT '',"
        " serial TEXT NOT NULL DEFAULT '',"
        " note TEXT NOT NULL DEFAULT '')";
    std::vector<std::pair<std::string, std::string>> pcols = {
        {"name","TEXT"},{"ping","TEXT"},{"ip","TEXT"},{"uptime","TEXT"},{"cpu","TEXT"},
        {"socket","TEXT"},{"mb","TEXT"},{"ramtype","TEXT"},{"ramsize","TEXT"},{"ramfreq","TEXT"},
        {"ramslots","TEXT"},{"diskmodel","TEXT"},{"disktype","TEXT"},{"diskif","TEXT"},
        {"disksize","TEXT"},{"diskcnt","TEXT"},{"gpu","TEXT"},{"vram","TEXT"},{"monmodel","TEXT"},
        {"mondiag","TEXT"},{"monsn","TEXT"},{"os","TEXT"},{"osbuild","TEXT"},{"osbit","TEXT"},
        {"date","TEXT"},{"file","TEXT"},{"inv","TEXT"},{"serial","TEXT"},{"note","TEXT"}};
    if (!ensureTable(g_pc, "pc", pcCreate, pcols)) { err = "pcbase.sqlite3: не удалось создать таблицу"; return false; }
    return true;
}

bool dbOpenAll(std::string& err) {
    std::wstring dir = exeDir();
    struct Item { sqlite3** db; const wchar_t* file; };
    Item items[] = { {&g_users, L"users.sqlite3"}, {&g_pc, L"pcbase.sqlite3"},
                     {&g_mon, L"monitors.sqlite3"}, {&g_sock, L"sockets.sqlite3"},
                     {&g_drive, L"hddssd.sqlite3"} };
    for (auto& it : items) {
        std::wstring path = joinPath(dir, it.file);
        if (sqlite3_open_v2(dbPath(it.file).c_str(), it.db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK) {
            err = "Не удалось открыть " + w8(it.file) + ": " + sqlite3_errmsg(*it.db ? *it.db : nullptr);
            return false;
        }
        sqlite3_busy_timeout(*it.db, 3000);
        exec(*it.db, "PRAGMA encoding='UTF-8'");
    }
    if (!ensureSchema(err)) return false;

    // One-time fill of inventory numbers from pcbase into users.
    exec(g_users, "ATTACH DATABASE '" + replaceAll(dbPath(L"pcbase.sqlite3"), "'", "''") + "' AS pc");
    exec(g_users, "UPDATE pc_user SET inv=(SELECT p.inv FROM pc.pc p WHERE p.name=pc_user.pc_name) "
                  "WHERE inv='' AND EXISTS(SELECT 1 FROM pc.pc p WHERE p.name=pc_user.pc_name AND p.inv<>'')");
    exec(g_users, "UPDATE pc_user SET serial=(SELECT p.serial FROM pc.pc p WHERE p.name=pc_user.pc_name) "
                  "WHERE serial='' AND EXISTS(SELECT 1 FROM pc.pc p WHERE p.name=pc_user.pc_name AND p.serial<>'')");
    exec(g_users, "DETACH DATABASE pc");
    return true;
}

void dbCloseAll() {
    sqlite3* all[] = { g_users, g_pc, g_mon, g_sock, g_drive };
    for (auto*& d : all) { if (d) { sqlite3_close(d); d = nullptr; } }
}

std::string normalizeModel(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c >= 'A' && c <= 'Z') out += (char)(c - 'A' + 'a');
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out += (char)c;
    }
    return out;
}

std::vector<Row> dbLoadAll() {
    std::map<std::string, Row> byName;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(g_pc,
        "SELECT name,ping,ip,uptime,cpu,socket,mb,ramtype,ramsize,ramfreq,ramslots,"
        "diskmodel,disktype,diskif,disksize,diskcnt,gpu,vram,monmodel,mondiag,monsn,"
        "os,osbuild,osbit,date,file,inv,serial,note FROM pc", -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            Row r;
            auto txt = [&](int i) -> std::string { auto p = sqlite3_column_text(st, i); return p ? (const char*)p : ""; };
            r[COL_NAME] = txt(0); r[COL_PING] = txt(1); r[COL_IP] = txt(2); r[COL_UPTIME] = txt(3);
            r[COL_CPU] = txt(4); r[COL_SOCKET] = txt(5); r[COL_MB] = txt(6); r[COL_RAMTYPE] = txt(7);
            r[COL_RAMSIZE] = txt(8); r[COL_RAMFREQ] = txt(9); r[COL_RAMSLOTS] = txt(10);
            r[COL_DISKMODEL] = txt(11); r[COL_DISKTYPE] = txt(12); r[COL_DISKIF] = txt(13);
            r[COL_DISKSIZE] = txt(14); r[COL_DISKCNT] = txt(15); r[COL_GPU] = txt(16); r[COL_VRAM] = txt(17);
            r[COL_MONMODEL] = txt(18); r[COL_MONDIAG] = txt(19); r[COL_MONSN] = txt(20);
            r[COL_OS] = txt(21); r[COL_OSBUILD] = txt(22); r[COL_OSBIT] = txt(23);
            r[COL_DATE] = txt(24); r[COL_FILE] = txt(25); r[COL_INV] = txt(26); r[COL_SERIAL] = txt(27);
            r[COL_NOTE] = txt(28);
            byName[lowerAscii(r[COL_NAME])] = r;
        }
    }
    sqlite3_finalize(st);
    if (sqlite3_prepare_v2(g_users, "SELECT nr,pc_name,dept,fio,pos,loc,phone,inv,serial,note FROM pc_user", -1, &st, nullptr) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            auto txt = [&](int i) -> std::string { auto p = sqlite3_column_text(st, i); return p ? (const char*)p : ""; };
            int nr = sqlite3_column_int(st, 0);
            std::string name = txt(1);
            Row& r = byName[lowerAscii(name)];
            r[COL_NAME] = name;
            r[COL_NR] = nr > 0 ? std::to_string(nr) : "";
            r[COL_DEPT] = txt(2); r[COL_FIO] = txt(3); r[COL_POS] = txt(4); r[COL_LOC] = txt(5);
            r[COL_PHONE] = txt(6);
            if (!txt(7).empty()) r[COL_INV] = txt(7);
            if (!txt(8).empty()) r[COL_SERIAL] = txt(8);
            if (!txt(9).empty()) r[COL_NOTE] = txt(9);
        }
    }
    sqlite3_finalize(st);
    std::vector<Row> out;
    out.reserve(byName.size());
    for (auto& kv : byName) out.push_back(kv.second);
    return out;
}

int dbNextNumber() {
    sqlite3_stmt* st = nullptr;
    int n = 0;
    if (sqlite3_prepare_v2(g_users, "SELECT COALESCE(MAX(nr),0)+1 FROM pc_user", -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st, 0);
    }
    sqlite3_finalize(st);
    return n > 0 ? n : 1;
}

static void bindText(sqlite3_stmt* st, int i, const std::string& s) {
    sqlite3_bind_text(st, i, s.c_str(), -1, SQLITE_TRANSIENT);
}

bool dbSaveUser(const Row& r) {
    if (r[COL_NAME].empty()) return false;
    sqlite3_stmt* st = nullptr;

    int nr = atoi(r[COL_NR].c_str());
    if (nr <= 0) nr = dbNextNumber();
    if (sqlite3_prepare_v2(g_users,
        "INSERT INTO pc_user (nr,pc_name,dept,fio,pos,loc,phone,inv,serial,note) VALUES (?,?,?,?,?,?,?,?,?,?) "
        "ON CONFLICT(pc_name) DO UPDATE SET dept=excluded.dept,fio=excluded.fio,pos=excluded.pos,"
        "loc=excluded.loc,phone=excluded.phone,inv=excluded.inv,serial=excluded.serial,note=excluded.note",
        -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int(st, 1, nr);
    bindText(st, 2, r[COL_NAME]);
    bindText(st, 3, r[COL_DEPT]);
    bindText(st, 4, r[COL_FIO]);
    bindText(st, 5, r[COL_POS]);
    bindText(st, 6, r[COL_LOC]);
    bindText(st, 7, r[COL_PHONE]);
    bindText(st, 8, r[COL_INV]);
    bindText(st, 9, r[COL_SERIAL]);
    bindText(st, 10, r[COL_NOTE]);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

bool dbSavePc(const Row& r) {
    if (r[COL_NAME].empty()) return false;
    const char* sql =
        "INSERT INTO pc (name,ping,ip,uptime,cpu,socket,mb,ramtype,ramsize,ramfreq,ramslots,"
        "diskmodel,disktype,diskif,disksize,diskcnt,gpu,vram,monmodel,mondiag,monsn,os,osbuild,osbit,"
        "date,file,inv,serial,note) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
        "ON CONFLICT(name) DO UPDATE SET ping=excluded.ping,ip=excluded.ip,uptime=excluded.uptime,"
        "cpu=excluded.cpu,socket=excluded.socket,mb=excluded.mb,ramtype=excluded.ramtype,"
        "ramsize=excluded.ramsize,ramfreq=excluded.ramfreq,ramslots=excluded.ramslots,"
        "diskmodel=excluded.diskmodel,disktype=excluded.disktype,diskif=excluded.diskif,"
        "disksize=excluded.disksize,diskcnt=excluded.diskcnt,gpu=excluded.gpu,vram=excluded.vram,"
        "monmodel=excluded.monmodel,mondiag=excluded.mondiag,monsn=excluded.monsn,os=excluded.os,"
        "osbuild=excluded.osbuild,osbit=excluded.osbit,date=excluded.date,file=excluded.file,"
        "inv=excluded.inv,serial=excluded.serial,note=excluded.note";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(g_pc, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    static const int keys[] = { COL_NAME, COL_PING, COL_IP, COL_UPTIME, COL_CPU, COL_SOCKET, COL_MB,
        COL_RAMTYPE, COL_RAMSIZE, COL_RAMFREQ, COL_RAMSLOTS, COL_DISKMODEL, COL_DISKTYPE, COL_DISKIF,
        COL_DISKSIZE, COL_DISKCNT, COL_GPU, COL_VRAM, COL_MONMODEL, COL_MONDIAG, COL_MONSN,
        COL_OS, COL_OSBUILD, COL_OSBIT, COL_DATE, COL_FILE, COL_INV, COL_SERIAL, COL_NOTE };
    for (int i = 0; i < 29; i++) bindText(st, i + 1, r[keys[i]]);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

bool dbSaveRow(const Row& r) {
    bool okUser = dbSaveUser(r);
    bool okPc = dbSavePc(r);
    return okUser && okPc;
}

bool dbDeletePc(const std::string& name) {
    bool ok = true;
    for (sqlite3* db : { g_pc, g_users }) {
        sqlite3_stmt* st = nullptr;
        const char* sql = db == g_pc ? "DELETE FROM pc WHERE name=?" : "DELETE FROM pc_user WHERE pc_name=?";
        if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) == SQLITE_OK) {
            bindText(st, 1, name);
            ok = ok && sqlite3_step(st) == SQLITE_DONE;
        }
        sqlite3_finalize(st);
    }
    return ok;
}

bool dbUpdatePc(const std::string& name, const std::string& field, const std::string& value) {
    static const std::set<std::string> allowed = {
        "ping","ip","uptime","cpu","socket","mb","ramtype","ramsize","ramfreq","ramslots",
        "diskmodel","disktype","diskif","disksize","diskcnt","gpu","vram","monmodel","mondiag",
        "monsn","os","osbuild","osbit","date","file","inv","serial","note" };
    if (!allowed.count(field)) return false;
    EnterCriticalSection(&g_dbLock.cs);
    sqlite3_stmt* st = nullptr;
    std::string sql = "UPDATE pc SET " + field + "=? WHERE name=?";
    bool ok = false;
    if (sqlite3_prepare_v2(g_pc, sql.c_str(), -1, &st, nullptr) == SQLITE_OK) {
        bindText(st, 1, value);
        bindText(st, 2, name);
        ok = sqlite3_step(st) == SQLITE_DONE;
        sqlite3_finalize(st);
    }
    LeaveCriticalSection(&g_dbLock.cs);
    return ok;
}

bool dbInsertPcIfMissing(const std::string& name) {
    EnterCriticalSection(&g_dbLock.cs);
    sqlite3_stmt* st = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(g_pc, "INSERT OR IGNORE INTO pc (name) VALUES (?)", -1, &st, nullptr) == SQLITE_OK) {
        bindText(st, 1, name);
        ok = sqlite3_step(st) == SQLITE_DONE;
        sqlite3_finalize(st);
    }
    LeaveCriticalSection(&g_dbLock.cs);
    return ok;
}

// ---------- reference databases ----------
struct RefRow { std::string norm; std::string value; std::string value2; };
static std::vector<RefRow> loadRef(sqlite3* db, const char* sql, int cols) {
    std::vector<RefRow> out;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(st) == SQLITE_ROW) {
        RefRow r;
        auto txt = [&](int i) -> std::string { auto p = sqlite3_column_text(st, i); return p ? (const char*)p : ""; };
        r.norm = txt(0);
        r.value = cols > 1 ? txt(1) : "";
        r.value2 = cols > 2 ? txt(2) : "";
        if (!r.norm.empty()) out.push_back(r);
    }
    sqlite3_finalize(st);
    return out;
}

std::string dbLookupSocket(const std::string& cpu) {
    std::string norm = normalizeModel(cpu);
    if (norm.empty()) return "";
    static std::vector<RefRow> cache;
    if (cache.empty()) cache = loadRef(g_sock, "SELECT cpu_norm,socket,cpu_model FROM cpu_sockets", 3);
    std::string best;
    size_t bestLen = 0;
    for (auto& r : cache) {
        if (r.norm.size() > bestLen && norm.find(r.norm) != std::string::npos) {
            best = r.value;
            bestLen = r.norm.size();
        }
    }
    return best;
}

bool dbLookupMonitor(const std::string& model, std::string& diag, std::string& canonical) {
    std::string norm = normalizeModel(model);
    if (norm.empty()) return false;
    static std::vector<RefRow> cache;
    if (cache.empty()) cache = loadRef(g_mon, "SELECT code_norm,name,diag FROM monitor_models", 3);
    std::string bestName, bestDiag;
    size_t bestLen = 0;
    for (auto& r : cache) {
        if (r.norm.size() < 3) continue;
        if (r.norm.size() > bestLen && norm.find(r.norm) != std::string::npos) {
            bestName = r.value;
            bestDiag = r.value2;
            bestLen = r.norm.size();
        }
    }
    if (bestLen == 0) return false;
    canonical = bestName;
    diag = bestDiag;
    return true;
}

static std::vector<RefRow> loadDrives() {
    return loadRef(g_drive, "SELECT key,type,iface FROM drive_model ORDER BY prio", 3);
}
static std::string lookupDriveField(const std::string& model, bool ifaceField) {
    std::string norm = normalizeModel(model);
    if (norm.empty()) return "";
    static std::vector<RefRow> cache;
    if (cache.empty()) cache = loadDrives();
    std::string best;
    size_t bestLen = 0;
    for (auto& r : cache) {
        if (r.norm.size() < 4) continue;
        std::string key = r.norm;
        size_t n = norm.find(key);
        bool match = n != std::string::npos;
        if (!match && norm.size() >= 5) match = key.find(norm) != std::string::npos;
        if (match && key.size() > bestLen) {
            best = ifaceField ? r.value2 : r.value;
            bestLen = key.size();
        }
    }
    return best;
}
std::string dbLookupDriveType(const std::string& model) { return lookupDriveField(model, false); }
std::string dbLookupDriveIface(const std::string& model) { return lookupDriveField(model, true); }

int dbRefreshReference(int which) {
    sqlite3* db = which == 0 ? g_sock : which == 1 ? g_mon : g_drive;
    if (!db) return -1;
    std::string stamp = w8([] {
        SYSTEMTIME t; GetLocalTime(&t);
        wchar_t b[64];
        swprintf(b, 64, L"%04d-%02d-%02d %02d:%02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        return std::wstring(b);
    }());
    int changed = 0;
    if (which == 0) {
        std::vector<RefRow> rows = loadRef(db, "SELECT cpu_norm,cpu_model,socket FROM cpu_sockets", 3);
        exec(db, "BEGIN");
        sqlite3_stmt* st = nullptr;
        sqlite3_prepare_v2(db, "UPDATE cpu_sockets SET cpu_norm=? WHERE cpu_norm=?", -1, &st, nullptr);
        for (auto& r : rows) {
            std::string n = normalizeModel(r.value);
            if (n.empty() || n == r.norm) continue;
            sqlite3_reset(st);
            bindText(st, 1, n);
            bindText(st, 2, r.norm);
            if (sqlite3_step(st) == SQLITE_DONE) changed += sqlite3_changes(db);
        }
        sqlite3_finalize(st);
        exec(db, "COMMIT");
    } else if (which == 1) {
        exec(db, "BEGIN");
        exec(db, "UPDATE monitor_models SET code_norm=lower(replace(replace(code,' ',''),'-','')) WHERE code<>''");
        changed = sqlite3_changes(db);
        exec(db, "COMMIT");
    } else {
        exec(db, "BEGIN");
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(db, "UPDATE drive_model SET updated=? WHERE updated<>?", -1, &st, nullptr) == SQLITE_OK) {
            bindText(st, 1, stamp);
            bindText(st, 2, stamp);
            sqlite3_step(st);
            changed = sqlite3_changes(db);
        }
        sqlite3_finalize(st);
        exec(db, "COMMIT");
    }
    exec(db, "ANALYZE");
    return changed;
}

std::string dbReferenceInfo(int which) {
    sqlite3* db = which == 0 ? g_sock : which == 1 ? g_mon : g_drive;
    const char* table = which == 0 ? "cpu_sockets" : which == 1 ? "monitor_models" : "drive_model";
    if (!db) return "нет базы";
    sqlite3_stmt* st = nullptr;
    int n = 0;
    std::string sql = std::string("SELECT COUNT(*) FROM ") + table;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        n = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return std::to_string(n) + " записей";
}
