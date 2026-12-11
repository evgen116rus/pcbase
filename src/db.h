#pragma once
#include "common.h"

enum PcCol {
    COL_NR = 0, COL_DEPT, COL_FIO, COL_POS, COL_LOC, COL_PHONE,
    COL_INV, COL_SERIAL, COL_NOTE,
    COL_NAME, COL_PING, COL_IP, COL_UPTIME,
    COL_CPU, COL_SOCKET, COL_MB,
    COL_RAMTYPE, COL_RAMSIZE, COL_RAMFREQ, COL_RAMSLOTS,
    COL_DISKMODEL, COL_DISKTYPE, COL_DISKIF, COL_DISKSIZE, COL_DISKCNT,
    COL_GPU, COL_VRAM, COL_MONMODEL, COL_MONDIAG, COL_MONSN,
    COL_OS, COL_OSBUILD, COL_OSBIT, COL_DATE, COL_FILE,
    COL_COUNT
};

struct ColDef { const char* title; int width; const char* key; };
extern const ColDef g_cols[COL_COUNT];

struct Row {
    std::vector<std::string> v;
    Row() : v(COL_COUNT) {}
    std::string& operator[](int i) { return v[(size_t)i]; }
    const std::string& operator[](int i) const { return v[(size_t)i]; }
};

bool dbOpenAll(std::string& err);
void dbCloseAll();
std::vector<Row> dbLoadAll();

bool dbSaveRow(const Row& r);
bool dbSaveUser(const Row& r);
bool dbSavePc(const Row& r);
bool dbDeletePc(const std::string& name);
bool dbUpdatePc(const std::string& name, const std::string& field, const std::string& value);
bool dbInsertPcIfMissing(const std::string& name);
int dbNextNumber();

// Reference databases
std::string dbLookupSocket(const std::string& cpu);
bool dbLookupMonitor(const std::string& model, std::string& diag, std::string& canonical);
std::string dbLookupDriveType(const std::string& model);
std::string dbLookupDriveIface(const std::string& model);
int dbRefreshReference(int which);   // 0 sockets, 1 monitors, 2 hdd/ssd
std::string dbReferenceInfo(int which);
std::string normalizeModel(const std::string& s);
