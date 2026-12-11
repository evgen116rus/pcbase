#include "sysinfo.h"
#include <map>

bool pingHost(const std::string& host) {
    if (host.empty()) return false;
    std::wstring cmd = L"ping.exe -n 1 -w 1000 " + u8w(host);
    int code = -1;
    runProcess(cmd, false, &code, 8000);
    return code == 0;
}

std::string formatUptime(const std::string& psOutput) {
    std::string s = trim(psOutput);
    if (s.empty()) return "";
    // TimeSpan formats: d.hh:mm:ss.fffffff , hh:mm:ss , d.hh:mm:ss
    int days = 0, hours = 0, mins = 0, secs = 0;
    size_t dot = s.find('.');
    size_t colon = s.find(':');
    if (dot != std::string::npos && colon != std::string::npos && dot < colon) {
        days = atoi(s.substr(0, dot).c_str());
        s = s.substr(dot + 1);
    }
    // s = hh:mm:ss[.ffff]
    size_t f = s.find('.');
    if (f != std::string::npos) s = s.substr(0, f);
    auto parts = splitStr(s, ':');
    if (parts.size() < 3) return "";
    hours = atoi(parts[0].c_str());
    mins = atoi(parts[1].c_str());
    secs = atoi(parts[2].c_str());
    if (hours < 0 || mins < 0 || secs < 0) return "";
    char buf[64];
    snprintf(buf, sizeof(buf), "%d дн. %02d:%02d:%02d", days, hours, mins, secs);
    return buf;
}

std::string uptimeOfHost(const std::string& host) {
    if (host.empty()) return "";
    std::wstring cmd =
        L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "
        L"\"$ErrorActionPreference='Stop'; $remotePC='" + u8w(host) + L"'; "
        L"((Get-Date) - (Get-CimInstance Win32_OperatingSystem -ComputerName $remotePC).LastBootupTime).ToString()\"";
    int code = -1;
    std::string out = runProcess(cmd, false, &code, 45000);
    if (code != 0) return "";
    return formatUptime(out);
}

static std::map<std::string, std::string> parseKeyValueBlocks(const std::string& text, std::vector<std::string>& blocks) {
    std::map<std::string, std::string> first;
    std::map<std::string, std::string> cur;
    for (auto& line : splitLines(text)) {
        std::string l = line;
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (trim(l) == "---COMP_END---" || trim(l) == "---USER_END---") {
            if (!cur.empty() && first.empty()) first = cur;
            blocks.push_back("");
            cur.clear();
            continue;
        }
        size_t eq = l.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        std::string key = trim(l.substr(0, eq));
        std::string val = trim(l.substr(eq + 1));
        if (val == "---USER_END---" || val == "---COMP_END---") continue;
        if (!key.empty()) cur[key] = val;
    }
    if (first.empty()) first = cur;
    return first;
}

static std::string mapGet(const std::map<std::string, std::string>& m, const char* key,
                          std::initializer_list<const char*> alt = {}) {
    auto it = m.find(key);
    if (it != m.end()) return it->second;
    for (auto a : alt) {
        it = m.find(a);
        if (it != m.end()) return it->second;
    }
    return "";
}

std::string normalizeOsName(const std::string& adOs) {
    std::string s = trim(adOs);
    if (startsWith(s, "Microsoft ")) s = s.substr(10);
    return s;
}

static long firstBuildNumber(const std::string& ver) {
    // "10.0.26200.9711" -> 26200, "10.0.19045.6456" -> 19045
    auto parts = splitStr(ver, '.');
    if (parts.size() >= 3) return atol(parts[2].c_str());
    return 0;
}

std::string buildOsVersion(const std::string& adOs, const std::string& adVer) {
    long b = firstBuildNumber(adVer);
    if (b <= 0) return trim(adVer);
    std::string name = normalizeOsName(adOs);
    std::string fam;
    if (name.find("Windows 11") != std::string::npos) fam = "Windows 11";
    else if (name.find("Windows 10") != std::string::npos) fam = "Windows 10";
    else if (name.find("Server") != std::string::npos) fam = name;
    std::string rel;
    if (b >= 26200) rel = "25H2";
    else if (b >= 26100) rel = "24H2";
    else if (b >= 22631) rel = "23H2";
    else if (b >= 22621) rel = "22H2";
    else if (b >= 22000) rel = "21H2";
    else if (b >= 19045) rel = "22H2";
    else if (b >= 19044) rel = "21H2";
    // keep the tail of the version: build.update
    std::string tail;
    auto parts = splitStr(adVer, '.');
    if (parts.size() >= 4) tail = parts[2] + "." + parts[3];
    else if (parts.size() == 3) tail = parts[2];
    if (fam.empty()) return (rel.empty() ? "" : rel + " ") + tail;
    return fam + (rel.empty() ? "" : " " + rel) + (tail.empty() ? "" : " " + tail);
}

bool adLookup(const std::wstring& scriptPath, const std::string& host, AdInfo& out) {
    out = AdInfo();
    if (scriptPath.empty() || !fileExists(scriptPath)) {
        out.error = "Не найден ad_lookup.ps1";
        return false;
    }
    std::wstring base = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File " +
        quoteArg(scriptPath) + L" -AsKeyValue -Mode ";
    int exitCode = -1;
    std::string compOut = runProcess(base + L"Computer -Query " + quoteArg(L"\\\\" + u8w(host)), false, &exitCode, 60000);
    out.raw = compOut;
    if (exitCode != 0) {
        out.error = trim(compOut).empty() ? "AD недоступен" : trim(compOut);
        return false;
    }
    std::vector<std::string> blocks;
    auto comp = parseKeyValueBlocks(compOut, blocks);
    if (comp.empty()) {
        out.error = "Компьютер не найден в AD";
        return false;
    }
    out.adHost = mapGet(comp, "Имя ПК");
    out.login = mapGet(comp, "Имя пользователя");
    out.os = normalizeOsName(mapGet(comp, "ОС"));
    out.osbuild = buildOsVersion(out.os, mapGet(comp, "Версия ОС"));
    if (!out.adHost.empty() && !iequals(out.adHost, host)) out.nameMismatch = true;
    if (out.login.empty()) {
        out.error = "У компьютера в AD не указан пользователь";
        return false;
    }
    std::string userOut = runProcess(base + L"User -Query " + quoteArg(u8w(out.login)), false, &exitCode, 60000);
    if (exitCode != 0) {
        out.error = "Пользователь " + out.login + " не найден";
        return false;
    }
    std::vector<std::string> ublocks;
    auto user = parseKeyValueBlocks(userOut, ublocks);
    if (user.empty()) {
        out.error = "Пользователь " + out.login + " не найден";
        return false;
    }
    std::string uac = mapGet(user, "Статус УЗ (UAC)");
    long uacVal = atol(uac.c_str());
    std::string lock = mapGet(user, "Блок УЗ");
    out.userDisabled = ((uacVal & 2) != 0) || iequals(lock, "true") || iequals(mapGet(user, "Статус УЗ"), "Отключен");
    out.fio = mapGet(user, "ФИО");
    out.pos = mapGet(user, "Должность");
    out.loc = mapGet(user, "Расположение");
    out.phone = mapGet(user, "Телефон");
    std::string dept = mapGet(user, "Отдел");
    std::string deptCode = mapGet(user, "Код подр.");
    if (!deptCode.empty() && !dept.empty() && dept.find(deptCode) == std::string::npos) out.dept = dept + ", " + deptCode;
    else if (!deptCode.empty()) out.dept = deptCode;
    else out.dept = dept;
    if (out.userDisabled) out.fio.clear();
    out.ok = true;
    return true;
}

bool loadExceptions(const std::wstring& path, std::vector<std::pair<std::string, std::string>>& out) {
    out.clear();
    std::string text = readTextFile(path);
    if (text.empty()) return false;
    for (auto& line : splitLines(text)) {
        std::string l = trim(line);
        if (l.empty() || l[0] == '#') continue;
        size_t sep = l.find(';');
        if (sep == std::string::npos) sep = l.find('=');
        if (sep == std::string::npos) sep = l.find('\t');
        if (sep == std::string::npos) { out.push_back({ l, "" }); continue; }
        out.push_back({ trim(l.substr(0, sep)), trim(l.substr(sep + 1)) });
    }
    return !out.empty();
}
