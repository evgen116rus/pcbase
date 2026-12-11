#pragma once
#include "common.h"
#include "db.h"

bool pingHost(const std::string& host);
std::string uptimeOfHost(const std::string& host);
std::string formatUptime(const std::string& psOutput);

struct AdInfo {
    bool ok = false;
    bool userDisabled = false;
    bool nameMismatch = false;
    std::string adHost;      // Имя ПК from AD
    std::string login;       // Имя пользователя
    std::string fio, dept, pos, loc, phone;
    std::string os, osbuild;
    std::string raw;
    std::string error;
};
bool adLookup(const std::wstring& scriptPath, const std::string& host, AdInfo& out);
std::string normalizeOsName(const std::string& adOs);
std::string buildOsVersion(const std::string& adOs, const std::string& adVer);
bool loadExceptions(const std::wstring& path, std::vector<std::pair<std::string, std::string>>& out);
