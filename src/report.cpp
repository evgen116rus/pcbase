#include "report.h"
#include <cwctype>

struct RepLine { std::string label, value; };

struct Rep {
    std::vector<RepLine> lines;
    std::vector<std::string> raw;

    const std::string* first(const std::string& label, size_t from = 0) const {
        for (size_t i = from; i < lines.size(); i++)
            if (lines[i].label == label) return &lines[i].value;
        return nullptr;
    }
    size_t firstIdx(const std::string& label, size_t from = 0) const {
        for (size_t i = from; i < lines.size(); i++)
            if (lines[i].label == label) return i;
        return (size_t)-1;
    }
    std::vector<std::string> all(const std::string& label) const {
        std::vector<std::string> out;
        for (auto& l : lines) if (l.label == label && !l.value.empty()) out.push_back(l.value);
        return out;
    }
};

// AIDA64 prints "  label<padding>value". A label never contains two spaces in a row,
// so the first run of 2+ spaces separates label and value.
static bool splitLine(const std::string& raw, RepLine& out) {
    size_t a = 0;
    while (a < raw.size() && (unsigned char)raw[a] <= ' ') a++;
    size_t b = a;
    while (b + 1 < raw.size()) {
        if (raw[b] == ' ' && raw[b + 1] == ' ') break;
        b++;
    }
    if (b + 1 >= raw.size()) return false;
    size_t v = b;
    while (v < raw.size() && raw[v] == ' ') v++;
    out.label = trim(raw.substr(a, b - a));
    out.value = trim(raw.substr(v));
    if (out.label.empty() || out.value.empty()) return false;
    if (out.label.size() > 70) return false;
    return true;
}

static std::string stripDoubleSpaceTail(const std::string& s) {
    size_t p = s.find("  ");
    if (p == std::string::npos) return trim(s);
    return trim(s.substr(0, p));
}

static bool parseUInt(const std::string& s, long& val) {
    std::string digits;
    for (char c : s) {
        if (c >= '0' && c <= '9') digits += c;
        else if (!digits.empty()) break;
    }
    if (digits.empty()) return false;
    val = atol(digits.c_str());
    return true;
}

static std::string gbFromMb(long mb) {
    if (mb <= 0) return "";
    long gb = (long)((mb / 1024.0) + 0.5);
    return std::to_string(gb) + " ГБ";
}

// "1 ТБ" / "500 ГБ" from a disk description.
static std::string capacityFromText(const std::string& v) {
    static const char* units[] = { "ТБ", "ГБ", "МБ" };
    for (const char* u : units) {
        size_t up = v.find(u);
        if (up == std::string::npos) continue;
        size_t start = up;
        while (start > 0 && v[start - 1] == ' ') start--;
        while (start > 0 && (isdigit((unsigned char)v[start - 1]) || v[start - 1] == '.' || v[start - 1] == ',')) start--;
        std::string num = trim(v.substr(start, up - start));
        if (num.empty()) continue;
        num = replaceAll(num, ",", ".");
        return num + " " + u;
    }
    return "";
}

static bool looksLikeIpv4(const std::string& s) {
    int parts = 0, octets = 0;
    for (size_t i = 0; i <= s.size(); i++) {
        char c = i < s.size() ? s[i] : '.';
        if (c >= '0' && c <= '9') { octets = octets * 10 + (c - '0'); }
        else if (c == '.' || c == '\0') {
            if (octets > 255) return false;
            parts++;
            octets = 0;
            if (c == '\0') break;
        } else return false;
    }
    return parts == 4;
}

std::string reportNameFromFile(const std::wstring& path) {
    std::string name = w8(fileNameOf(path));
    if (startsWith(name, "report_")) name = name.substr(7);
    size_t dot = name.rfind('.');
    if (dot != std::string::npos) name = name.substr(0, dot);
    // Cut trailing _YYYY-MM-DD_HH-MM-SS
    size_t p = name.rfind('_');
    if (p != std::string::npos) {
        std::string t = name.substr(p + 1);
        if (t.size() == 8 && t[2] == '-' && t[5] == '-') {
            size_t p2 = name.rfind('_', p - 1);
            if (p2 != std::string::npos) {
                std::string d = name.substr(p2 + 1, p - p2 - 1);
                if (d.size() == 10 && d[4] == '-' && d[7] == '-') name = name.substr(0, p2);
            }
        }
    }
    return name;
}

std::string reportDateFromFile(const std::wstring& path) {
    std::string name = w8(fileNameOf(path));
    size_t p = name.rfind('_');
    if (p == std::string::npos) return "";
    std::string t = name.substr(p + 1);
    size_t dot = t.rfind('.');
    if (dot != std::string::npos) t = t.substr(0, dot);
    if (t.size() != 8) return "";
    size_t p2 = name.rfind('_', p - 1);
    if (p2 == std::string::npos) return "";
    std::string d = name.substr(p2 + 1, p - p2 - 1);
    if (d.size() != 10) return "";
    return d + " " + t.substr(0, 2) + ":" + t.substr(3, 2);
}

std::string osBitnessFromBuild(long build) {
    if (build >= 22000) return "x64";
    if (build > 0 && build < 2000) return "x86";
    return "x64";
}

std::string releaseForBuild(long build) {
    if (build >= 26200) return "25H2";
    if (build >= 26100) return "24H2";
    if (build >= 22631) return "23H2";
    if (build >= 22621) return "22H2";
    if (build >= 22000) return "21H2";
    if (build >= 19045) return "22H2";
    if (build >= 19044) return "21H2";
    return "";
}

void applyReferenceLookups(Row& r) {
    if (r[COL_SOCKET].empty() && !r[COL_CPU].empty()) r[COL_SOCKET] = dbLookupSocket(r[COL_CPU]);
    if (!r[COL_DISKMODEL].empty()) {
        if (r[COL_DISKTYPE].empty()) {
            std::string first = r[COL_DISKMODEL];
            size_t p = first.find(';');
            if (p != std::string::npos) first = first.substr(0, p);
            r[COL_DISKTYPE] = dbLookupDriveType(first);
        }
        if (r[COL_DISKIF].empty()) {
            std::string first = r[COL_DISKMODEL];
            size_t p = first.find(';');
            if (p != std::string::npos) first = first.substr(0, p);
            r[COL_DISKIF] = dbLookupDriveIface(first);
        }
    }
}

bool parseReportFile(const std::wstring& path, Row& row, std::string& err) {
    std::string text = readTextFile(path);
    if (text.empty()) { err = "Файл пуст или не читается"; return false; }
    if (text.find("AIDA64") == std::string::npos && text.find("--------[") == std::string::npos) {
        err = "Это не отчёт AIDA64";
        return false;
    }
    Rep rep;
    rep.raw = splitLines(text);
    rep.lines.reserve(rep.raw.size());
    for (auto& l : rep.raw) {
        RepLine rl;
        if (splitLine(l, rl)) rep.lines.push_back(rl);
    }

    std::string name = reportNameFromFile(path);
    // Header "Компьютер" is more reliable when present.
    if (const std::string* comp = rep.first("Компьютер")) {
        std::string c = trim(*comp);
        if (!c.empty() && c.size() < 64 && c.find(' ') == std::string::npos) name = c;
    }
    row[COL_NAME] = name;
    row[COL_FILE] = w8(fileNameOf(path));

    std::string date = reportDateFromFile(path);
    if (const std::string* dt = rep.first("Дата и время")) {
        std::string v = replaceAll(*dt, " / ", " ");
        if (v.size() >= 16) date = v.substr(0, 16);
    } else if (const std::string* d = rep.first("Дата")) {
        if (d->size() >= 10) date = d->substr(0, 10) + (date.size() > 10 ? date.substr(10) : "");
    }
    row[COL_DATE] = date;

    // Bitness
    std::string bit;
    if (const std::string* t = rep.first("Тип компьютера")) {
        std::string v = lowerAscii(*t);
        if (v.find("x64") != std::string::npos) bit = "x64";
        else if (v.find("x86") != std::string::npos) bit = "x86";
    }
    if (bit.empty()) {
        if (const std::string* t = rep.first("Тестовый модуль")) {
            std::string v = lowerAscii(*t);
            if (v.find("-x64") != std::string::npos || v.find("x64") != std::string::npos) bit = "x64";
            else if (v.find("-x32") != std::string::npos || v.find("x86") != std::string::npos) bit = "x86";
        }
    }
    row[COL_OSBIT] = bit;

    // CPU
    if (const std::string* cpu = rep.first("Тип ЦП")) {
        std::string v = *cpu;
        size_t mhz = v.find(" MHz");
        if (mhz != std::string::npos) {
            size_t comma = v.rfind(',', mhz);
            if (comma != std::string::npos) v = v.substr(0, comma);
        }
        row[COL_CPU] = trim(v);
    }

    // Motherboard: prefer "MSI B550-A Pro (MS-7C56)", not the short chipset name
    // and not the summary line with the long "  (2 PCI-E ...)" tail.
    std::string board, boardLong, anyBoard;
    for (auto& v : rep.all("Системная плата")) {
        if (v.find("°C") != std::string::npos) continue;
        if (v.find("Системная память") != std::string::npos) continue;
        if (v.find(" ") == std::string::npos) continue;
        bool hasParen = v.find("(") != std::string::npos;
        bool doubleParen = v.find("  (") != std::string::npos;
        if (boardLong.empty() && v.find("DIMM") != std::string::npos) boardLong = v;
        if (anyBoard.empty()) anyBoard = v;
        if (hasParen && !doubleParen) { board = v; break; }
        if (board.empty() && doubleParen) board = v;
    }
    if (board.empty()) board = anyBoard;
    row[COL_MB] = stripDoubleSpaceTail(board);

    // Memory type
    if (const std::string* t = rep.first("Тип памяти")) {
        std::string v = *t;
        size_t sp = v.find(' ');
        row[COL_RAMTYPE] = trim(sp == std::string::npos ? v : v.substr(0, sp));
    }
    if (row[COL_RAMTYPE].empty()) {
        for (auto& l : rep.lines) {
            if (l.label == "Тип" && startsWith(l.value, "DDR")) {
                size_t sp = l.value.find(' ');
                row[COL_RAMTYPE] = trim(sp == std::string::npos ? l.value : l.value.substr(0, sp));
                break;
            }
        }
    }
    if (row[COL_RAMTYPE].empty()) {
        for (auto& v : rep.all("Системная плата")) {
            size_t p = v.find("DDR");
            if (p != std::string::npos) {
                std::string t = v.substr(p, 4);
                if (t.size() == 4 && isdigit((unsigned char)t[3])) { row[COL_RAMTYPE] = t; break; }
            }
        }
    }
    // Memory size
    for (auto& v : rep.all("Системная память")) {
        std::string lv = lowerAscii(v);
        if (v.find("МБ") == std::string::npos && v.find("мб") == std::string::npos) continue;
        long mb = 0;
        if (parseUInt(v, mb) && mb > 0) { row[COL_RAMSIZE] = gbFromMb(mb); break; }
    }
    // Memory frequency
    const std::string* freq = rep.first("Скорость памяти (XMP)");
    if (!freq) freq = rep.first("Скорость памяти (EXPO)");
    if (!freq) freq = rep.first("Скорость памяти");
    if (freq) {
        std::string v = *freq;
        size_t p = v.find("DDR");
        size_t dash = p == std::string::npos ? std::string::npos : v.find('-', p);
        if (dash != std::string::npos) {
            std::string model = v.substr(p, dash - p);
            std::string num;
            for (size_t i = dash + 1; i < v.size() && isdigit((unsigned char)v[i]); i++) num += v[i];
            if (!num.empty()) row[COL_RAMFREQ] = model + "-" + num;
        } else if (p != std::string::npos) {
            row[COL_RAMFREQ] = trim(v.substr(p));
        }
    }
    // Memory slots
    int used = (int)rep.all("Размер модуля").size();
    long total = 0;
    {
        size_t p = 0;
        while ((p = boardLong.find(" DIMM", p)) != std::string::npos) {
            size_t q = p;
            while (q > 0 && isdigit((unsigned char)boardLong[q - 1])) q--;
            long n = atol(boardLong.substr(q, p - q).c_str());
            if (n > 0 && n < 64) { total = n; break; }
            p++;
        }
    }
    if (total == 0) {
        if (const std::string* slots = rep.first("Разъёмы ОЗУ")) {
            long n = 0;
            if (parseUInt(*slots, n) && n > 0 && n < 64) total = n;
        }
    }
    if (used > 0) {
        if (total < used) total = used;
        row[COL_RAMSLOTS] = total > 0 ? (std::to_string(used) + "/" + std::to_string(total)) : std::to_string(used);
    }

    // Disks
    std::vector<std::string> disks = rep.all("Дисковый накопитель");
    std::vector<std::string> models, sizes, ifaces;
    std::vector<std::string> allTypes = rep.all("Тип устройства");
    std::vector<std::string> diskTypes;
    for (auto& v : disks) {
        std::string model = stripDoubleSpaceTail(v);
        size_t paren = model.find(" (");
        if (paren != std::string::npos) model = trim(model.substr(0, paren));
        models.push_back(model);
        std::string size = capacityFromText(v);
        sizes.push_back(size.empty() ? "-" : size);
        std::string lv = lowerAscii(v);
        std::string iface;
        if (lv.find("nvme") != std::string::npos) iface = "NVMe";
        else if (lv.find("sata") != std::string::npos) iface = "SATA";
        else if (lv.find("pci-e") != std::string::npos || lv.find("pci express") != std::string::npos) iface = "PCI-E";
        else if (lv.find("usb") != std::string::npos) iface = "USB";
        ifaces.push_back(iface);
    }
    // Interface fallback from the storage sections ("Тип устройства")
    bool hasNvme = false, hasSata = false;
    for (auto& t : allTypes) {
        std::string lv = lowerAscii(t);
        if (lv.find("nvme") != std::string::npos) hasNvme = true;
        if (lv.find("sata") != std::string::npos) hasSata = true;
    }
    for (size_t i = 0; i < models.size(); i++) {
        std::string type = dbLookupDriveType(models[i]);
        if (type.empty()) {
            std::string lv = lowerAscii(models[i]);
            if (lv.find("ssd") != std::string::npos || lv.find("nvme") != std::string::npos ||
                lv.find("kingston sa") != std::string::npos || lv.find("wd green sn") != std::string::npos)
                type = "SSD";
            else if (lv.find("hdd") != std::string::npos || lv.find("wd") == 0) type = "HDD";
        }
        diskTypes.push_back(type);
        if (ifaces[i].empty()) {
            std::string ifc = dbLookupDriveIface(models[i]);
            if (ifc.find("NVMe") != std::string::npos) ifaces[i] = "NVMe";
            else if (!ifc.empty()) ifaces[i] = ifc;
            else if (hasNvme) ifaces[i] = "NVMe";
            else if (hasSata) ifaces[i] = "SATA";
        }
    }
    auto join = [](const std::vector<std::string>& v) {
        std::string out;
        for (auto& s : v) { if (s.empty()) continue; if (!out.empty()) out += "; "; out += s; }
        return out;
    };
    if (!models.empty()) {
        row[COL_DISKMODEL] = join(models);
        row[COL_DISKSIZE] = join(sizes);
        row[COL_DISKTYPE] = join(diskTypes);
        row[COL_DISKIF] = join(ifaces);
        row[COL_DISKCNT] = std::to_string(models.size());
    }

    // GPU
    for (auto& v : rep.all("Видеоадаптер")) {
        std::string model = stripDoubleSpaceTail(v);
        size_t paren = model.find(" (");
        if (paren != std::string::npos) model = trim(model.substr(0, paren));
        if (model.empty()) continue;
        std::string vram;
        size_t gb = v.find("ГБ");
        if (gb != std::string::npos) {
            size_t q = gb;
            while (q > 0 && (isdigit((unsigned char)v[q - 1]) || v[q - 1] == ' ')) q--;
            std::string num = trim(v.substr(q, gb - q));
            if (!num.empty() && num.size() < 6) vram = num + " ГБ";
        }
        if (row[COL_GPU].empty() || (!vram.empty() && row[COL_VRAM].empty())) {
            row[COL_GPU] = model;
            if (!vram.empty()) row[COL_VRAM] = vram;
        }
        if (!row[COL_VRAM].empty()) break;
    }

    // Monitor: first block that has both a name and a type
    for (size_t i = 0; i < rep.lines.size(); i++) {
        if (rep.lines[i].label != "Имя монитора") continue;
        std::string mon = rep.lines[i].value;
        if (mon.empty()) continue;
        std::string diag, maxArea, sn;
        for (size_t j = i + 1; j < rep.lines.size() && j < i + 12; j++) {
            auto& l = rep.lines[j];
            if (l.label == "Имя монитора") break;
            if (l.label == "Тип монитора" && diag.empty()) {
                size_t q = l.value.find('"');
                if (q != std::string::npos) {
                    std::string num;
                    for (size_t k = q; k > 0; k--) {
                        char c = l.value[k - 1];
                        if (isdigit((unsigned char)c) || c == '.') num = c + num;
                        else break;
                    }
                    diag = num;
                }
            }
            if (l.label == "Макс. видимая область экрана") maxArea = l.value;
            if (l.label == "Серийный номер" && sn.empty()) sn = l.value;
        }
        if (mon.find("Generic") != std::string::npos && !sn.empty()) { /* keep, real monitor */ }
        row[COL_MONMODEL] = mon;
        std::string dbDiag, canonical;
        if (dbLookupMonitor(mon, dbDiag, canonical) && !dbDiag.empty()) diag = dbDiag;
        if (diag.empty()) {
            size_t q = maxArea.rfind('(');
            if (q != std::string::npos) {
                std::string inner = maxArea.substr(q + 1);
                size_t q2 = inner.find('"');
                if (q2 != std::string::npos) diag = inner.substr(0, q2);
            }
        }
        if (!diag.empty()) row[COL_MONDIAG] = diag + "\"";
        if (!sn.empty() && !iequals(sn, "нет") && !iequals(sn, "неизвестно") &&
            lowerAscii(sn).find("to be filled") == std::string::npos)
            row[COL_MONSN] = sn;
        break;
    }

    // IP address
    for (auto& v : rep.all("IP-адрес")) {
        std::string ip = trim(splitStr(v, ' ', false).empty() ? v : splitStr(v, ' ', false)[0]);
        if (looksLikeIpv4(ip) && !startsWith(ip, "127.") && !startsWith(ip, "169.254.")) {
            row[COL_IP] = ip;
            break;
        }
    }
    if (row[COL_IP].empty()) {
        for (auto& v : rep.all("Первичный адрес IP")) {
            for (auto& tok : splitStr(v, ' ', false))
                if (looksLikeIpv4(tok) && !startsWith(tok, "127.") && !startsWith(tok, "169.254.")) {
                    row[COL_IP] = tok;
                    break;
                }
            if (!row[COL_IP].empty()) break;
        }
    }

    // OS (from the report; AD request can refine it later)
    if (const std::string* osv = rep.first("Операционная система")) {
        std::string v = *osv;
        std::string osName = v, version;
        for (auto& tok : splitStr(v, ' ', false)) {
            int dots = 0;
            bool numeric = !tok.empty() && isdigit((unsigned char)tok[0]);
            for (char ch : tok) if (ch == '.') dots++;
            if (numeric && dots >= 2) {
                version = tok;
                size_t p = v.find(tok);
                if (p != std::string::npos) osName = trim(v.substr(0, p));
                break;
            }
        }
        osName = replaceAll(osName, "Microsoft ", "");
        if (!osName.empty()) row[COL_OS] = osName;
        if (!version.empty()) {
            long b = 0;
            auto parts = splitStr(version, '.');
            if (parts.size() >= 3) b = atol(parts[2].c_str());
            std::string fam;
            if (osName.find("Windows 11") != std::string::npos) fam = "Windows 11";
            else if (osName.find("Windows 10") != std::string::npos) fam = "Windows 10";
            std::string rel;
            if (b >= 26300) rel = "26H2";
            else if (b == 17763) rel = "1809";
            else if (b == 17134) rel = "1803";
            else if (b == 16299) rel = "1709";
            else if (b >= 26200) rel = "25H2";
            else if (b >= 26100) rel = "24H2";
            else if (b >= 22631) rel = "23H2";
            else if (b >= 22621) rel = "22H2";
            else if (b >= 22000) rel = "21H2";
            else if (b >= 19045) rel = "22H2";
            else if (b >= 19044) rel = "21H2";
            std::string tail;
            if (parts.size() >= 4) tail = parts[2] + "." + parts[3];
            else if (parts.size() >= 3) tail = parts[2];
            row[COL_OSBUILD] = (fam.empty() ? "" : fam + " ") + (rel.empty() ? "" : rel + " ") + tail;
        }
    }

    applyReferenceLookups(row);
    return true;
}

std::wstring findReportForPc(const std::wstring& dir, const std::string& pcName, const std::string& storedFile) {
    if (!storedFile.empty()) {
        std::wstring p = joinPath(dir, u8w(storedFile));
        if (fileExists(p)) return p;
    }
    if (!dirExists(dir)) return L"";
    std::wstring pattern = joinPath(dir, L"report_" + u8w(pcName) + L"_*.txt");
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return L"";
    std::wstring best = joinPath(dir, fd.cFileName);
    FindClose(h);
    return best;
}
