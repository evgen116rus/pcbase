#include "io.h"
#include <cstdint>
#include <map>

// ---------------- helpers ----------------
static std::string xmlEscape(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (char c : s) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '"': o += "&quot;"; break;
        case '\'': o += "&apos;"; break;
        default: o += c;
        }
    }
    return o;
}
static std::string xmlUnescape(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '&') { o += s[i]; continue; }
        size_t sc = s.find(';', i);
        if (sc == std::string::npos) { o += s[i]; continue; }
        std::string ent = s.substr(i + 1, sc - i - 1);
        if (ent == "amp") o += '&';
        else if (ent == "lt") o += '<';
        else if (ent == "gt") o += '>';
        else if (ent == "quot") o += '"';
        else if (ent == "apos") o += '\'';
        else if (!ent.empty() && ent[0] == '#') {
            int code = ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X')
                ? (int)strtol(ent.c_str() + 2, nullptr, 16) : atoi(ent.c_str() + 1);
            if (code > 0) {
                if (code < 128) o += (char)code;
                else {
                    wchar_t w[2] = { (wchar_t)code, 0 };
                    o += w8(w);
                }
            }
        } else o += "&" + ent + ";";
        i = sc;
    }
    return o;
}
static std::string csvQuote(const std::string& s, char sep) {
    bool need = s.find(sep) != std::string::npos || s.find('"') != std::string::npos ||
                s.find('\n') != std::string::npos || s.find('\r') != std::string::npos;
    if (!need) return s;
    return "\"" + replaceAll(s, "\"", "\"\"") + "\"";
}
static std::vector<std::string> parseCsvLine(const std::string& line, char sep) {
    std::vector<std::string> out;
    std::string cur;
    bool inQ = false;
    for (size_t i = 0; i < line.size(); i++) {
        char c = line[i];
        if (inQ) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') { cur += '"'; i++; }
                else inQ = false;
            } else cur += c;
        } else {
            if (c == '"') inQ = true;
            else if (c == sep) { out.push_back(cur); cur.clear(); }
            else cur += c;
        }
    }
    out.push_back(cur);
    return out;
}

// ---------------- ZIP (stored only) ----------------
static uint32_t crc32tab[256];
static void crc32Init() {
    static bool done = false;
    if (done) return;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc32tab[i] = c;
    }
    done = true;
}
static uint32_t crc32buf(const void* data, size_t len) {
    crc32Init();
    uint32_t c = 0xFFFFFFFFu;
    auto p = (const unsigned char*)data;
    for (size_t i = 0; i < len; i++) c = crc32tab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}
static void put16(std::string& s, uint16_t v) { s += (char)(v & 0xFF); s += (char)(v >> 8); }
static void put32(std::string& s, uint32_t v) {
    s += (char)(v & 0xFF); s += (char)((v >> 8) & 0xFF); s += (char)((v >> 16) & 0xFF); s += (char)((v >> 24) & 0xFF);
}
static uint16_t get16(const std::string& s, size_t p) {
    if (p + 1 >= s.size()) return 0;
    return (uint16_t)((unsigned char)s[p] | ((unsigned char)s[p + 1] << 8));
}
static uint32_t get32(const std::string& s, size_t p) {
    if (p + 3 >= s.size()) return 0;
    return (uint32_t)((unsigned char)s[p] | ((unsigned char)s[p + 1] << 8) |
        ((unsigned char)s[p + 2] << 16) | ((unsigned char)s[p + 3] << 24));
}
struct ZipEntry { std::string name, data; };
static std::string makeZip(const std::vector<ZipEntry>& entries) {
    std::string out, central;
    for (auto& e : entries) {
        uint32_t crc = crc32buf(e.data.data(), e.data.size());
        size_t off = out.size();
        put32(out, 0x04034b50);
        put16(out, 20); put16(out, 0); put16(out, 0); // version, flags, method=stored
        put16(out, 0); put16(out, 0);                 // time, date
        put32(out, crc); put32(out, (uint32_t)e.data.size()); put32(out, (uint32_t)e.data.size());
        put16(out, (uint16_t)e.name.size()); put16(out, 0);
        out += e.name;
        out += e.data;
        put32(central, 0x02014b50);
        put16(central, 20); put16(central, 20); put16(central, 0); put16(central, 0);
        put16(central, 0); put16(central, 0);
        put32(central, crc); put32(central, (uint32_t)e.data.size()); put32(central, (uint32_t)e.data.size());
        put16(central, (uint16_t)e.name.size()); put16(central, 0); put16(central, 0);
        put16(central, 0); put16(central, 0); put32(central, 0);
        put32(central, (uint32_t)off);
        central += e.name;
    }
    size_t cdOff = out.size();
    out += central;
    put32(out, 0x06054b50);
    put16(out, 0); put16(out, 0);
    put16(out, (uint16_t)entries.size()); put16(out, (uint16_t)entries.size());
    put32(out, (uint32_t)central.size()); put32(out, (uint32_t)cdOff);
    put16(out, 0);
    return out;
}
static bool zipReadStored(const std::string& zip, std::map<std::string, std::string>& out) {
    size_t eocd = std::string::npos;
    for (size_t i = zip.size() >= 22 ? zip.size() - 22 : 0;; i--) {
        if (get32(zip, i) == 0x06054b50u) { eocd = i; break; }
        if (i == 0) break;
    }
    if (eocd == std::string::npos) return false;
    uint16_t count = get16(zip, eocd + 10);
    uint32_t cdOff = get32(zip, eocd + 16);
    size_t p = cdOff;
    for (uint16_t i = 0; i < count; i++) {
        if (get32(zip, p) != 0x02014b50u) return false;
        uint16_t method = get16(zip, p + 10);
        uint32_t csize = get32(zip, p + 20);
        uint16_t nlen = get16(zip, p + 28), elen = get16(zip, p + 30), clen = get16(zip, p + 32);
        uint32_t localOff = get32(zip, p + 42);
        std::string name = zip.substr(p + 46, nlen);
        if (method == 0 && localOff + 30 <= zip.size()) {
            uint16_t lnlen = get16(zip, localOff + 26), lelen = get16(zip, localOff + 28);
            size_t dataOff = (size_t)localOff + 30 + lnlen + lelen;
            if (dataOff + csize <= zip.size()) out[name] = zip.substr(dataOff, csize);
        }
        p += 46 + nlen + elen + clen;
    }
    return true;
}

// ---------------- export ----------------
std::string exportFormatExt(ExportFormat f) {
    switch (f) {
    case FMT_TXT: return "txt";
    case FMT_CSV: return "csv";
    case FMT_XLS: return "xls";
    default: return "xlsx";
    }
}

static std::string joinedDelimited(const std::vector<Row>& rows, char sep, bool quote) {
    std::string out;
    for (int c = 0; c < COL_COUNT; c++) {
        if (c) out += sep;
        out += quote ? csvQuote(g_cols[c].title, sep) : g_cols[c].title;
    }
    out += "\n";
    for (auto& r : rows) {
        for (int c = 0; c < COL_COUNT; c++) {
            if (c) out += sep;
            out += quote ? csvQuote(r[c], sep) : r[c];
        }
        out += "\n";
    }
    return out;
}

static std::string colLetters(int c) {
    std::string s;
    c++;
    while (c > 0) {
        int m = (c - 1) % 26;
        s = (char)('A' + m) + s;
        c = (c - 1) / 26;
    }
    return s;
}

static std::string makeXlsx(const std::vector<Row>& rows) {
    std::string sheet =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>";
    auto addRow = [&](int rn, const std::vector<std::string>& vals) {
        sheet += "<row r=\"" + std::to_string(rn) + "\">";
        for (size_t c = 0; c < vals.size(); c++) {
            if (vals[c].empty()) continue;
            sheet += "<c r=\"" + colLetters((int)c) + std::to_string(rn) + "\" t=\"inlineStr\"><is><t xml:space=\"preserve\">" +
                xmlEscape(vals[c]) + "</t></is></c>";
        }
        sheet += "</row>";
    };
    std::vector<std::string> header;
    for (int c = 0; c < COL_COUNT; c++) header.push_back(g_cols[c].title);
    addRow(1, header);
    int rn = 2;
    for (auto& r : rows) {
        std::vector<std::string> vals(r.v.begin(), r.v.end());
        addRow(rn++, vals);
    }
    sheet += "</sheetData></worksheet>";

    const char* ct =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
        "</Types>";
    const char* rels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
        "</Relationships>";
    const char* wb =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
        "<sheets><sheet name=\"PC\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>";
    const char* wbrels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
        "</Relationships>";

    std::vector<ZipEntry> entries = {
        { "[Content_Types].xml", ct },
        { "_rels/.rels", rels },
        { "xl/workbook.xml", wb },
        { "xl/_rels/workbook.xml.rels", wbrels },
        { "xl/worksheets/sheet1.xml", sheet },
    };
    return makeZip(entries);
}

static std::string makeXmlSpreadsheet(const std::vector<Row>& rows) {
    std::string s =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<?mso-application progid=\"Excel.Sheet\"?>\n"
        "<Workbook xmlns=\"urn:schemas-microsoft-com:office:spreadsheet\" "
        "xmlns:ss=\"urn:schemas-microsoft-com:office:spreadsheet\">"
        "<Worksheet ss:Name=\"PC\"><Table>";
    auto cell = [&](const std::string& v) {
        s += "<Cell><Data ss:Type=\"String\">" + xmlEscape(v) + "</Data></Cell>";
    };
    s += "<Row>";
    for (int c = 0; c < COL_COUNT; c++) cell(g_cols[c].title);
    s += "</Row>";
    for (auto& r : rows) {
        s += "<Row>";
        for (int c = 0; c < COL_COUNT; c++) cell(r[c]);
        s += "</Row>";
    }
    s += "</Table></Worksheet></Workbook>";
    return s;
}

bool exportRows(const std::wstring& path, ExportFormat fmt, const std::vector<Row>& rows, std::string& err) {
    std::string data;
    bool bom = false;
    switch (fmt) {
    case FMT_TXT: data = joinedDelimited(rows, '\t', false); bom = true; break;
    case FMT_CSV: data = joinedDelimited(rows, ';', true); bom = true; break;
    case FMT_XLS: data = makeXmlSpreadsheet(rows); break;
    case FMT_XLSX: data = makeXlsx(rows); break;
    }
    if (data.empty()) { err = "Нет данных для экспорта"; return false; }
    if (!writeFileBytesBom(path, data, bom, fmt == FMT_TXT || fmt == FMT_CSV)) {
        err = "Не удалось записать файл";
        return false;
    }
    return true;
}

// ---------------- import ----------------
static int colByTitle(const std::string& title) {
    std::string t = lowerAscii(trim(title));
    if (t.empty()) return -1;
    for (int c = 0; c < COL_COUNT; c++) {
        std::string gt = lowerAscii(g_cols[c].title);
        if (gt == t) return c;
    }
    static const std::map<std::string, int> alt = {
        { "№", COL_NR }, { "п/п", COL_NR }, { "номер", COL_NR },
        { "подразделение", COL_DEPT }, { "код подразделения", COL_DEPT },
        { "фио", COL_FIO }, { "должность", COL_POS }, { "местоположение", COL_LOC },
        { "телефон", COL_PHONE }, { "инвентарный номер", COL_INV }, { "инв. номер", COL_INV },
        { "серийный номер", COL_SERIAL }, { "примечание", COL_NOTE }, { "имя пк", COL_NAME },
        { "имя компьютера", COL_NAME }, { "ip", COL_IP }, { "ip-адрес", COL_IP },
        { "процессор", COL_CPU }, { "сокет", COL_SOCKET }, { "материнская плата", COL_MB },
        { "ос", COL_OS }, { "версия ос", COL_OSBUILD }, { "разрядность", COL_OSBIT },
        { "дата репорта", COL_DATE }, { "файл репорта", COL_FILE },
    };
    auto it = alt.find(t);
    if (it != alt.end()) return it->second;
    // Partial match (e.g. "ОЗУ: объём, ГБ")
    for (int c = 0; c < COL_COUNT; c++) {
        std::string gt = lowerAscii(g_cols[c].title);
        if (t.find(gt) != std::string::npos || gt.find(t) != std::string::npos) return c;
    }
    return -1;
}

static void applyGrid(std::vector<std::vector<std::string>>& grid, std::vector<Row>& out) {
    if (grid.empty()) return;
    size_t headerRow = 0;
    std::vector<int> map;
    for (size_t r = 0; r < grid.size() && r < 5; r++) {
        std::vector<int> m;
        int matched = 0;
        for (auto& cell : grid[r]) {
            int c = colByTitle(cell);
            m.push_back(c);
            if (c >= 0) matched++;
        }
        if (matched >= 3) { headerRow = r; map = m; break; }
    }
    if (map.empty()) {
        // no recognizable header: assume the file follows the column order
        for (int c = 0; c < COL_COUNT; c++) map.push_back(c);
        headerRow = (size_t)-1;
    }
    for (size_t r = headerRow + 1; r < grid.size(); r++) {
        Row row;
        bool any = false;
        for (size_t c = 0; c < grid[r].size() && c < map.size(); c++) {
            if (map[c] < 0) continue;
            row[map[c]] = trim(grid[r][c]);
            if (!row[map[c]].empty()) any = true;
        }
        if (!any) continue;
        if (row[COL_NAME].empty()) continue;
        out.push_back(row);
    }
}

static std::vector<std::string> xmlRowCells(const std::string& rowXml) {
    std::vector<std::string> cells;
    size_t p = 0;
    int lastCol = -1;
    while (true) {
        size_t cellPos = rowXml.find("<Cell", p);
        if (cellPos == std::string::npos) break;
        size_t cellEnd = rowXml.find("</Cell>", cellPos);
        size_t selfEnd = rowXml.find("/>", cellPos);
        if (selfEnd != std::string::npos && (cellEnd == std::string::npos || selfEnd < cellEnd)) {
            std::string tag = rowXml.substr(cellPos, selfEnd - cellPos);
            int idx = -1;
            size_t ip = tag.find("ss:Index=\"");
            if (ip != std::string::npos) idx = atoi(tag.c_str() + ip + 10);
            if (idx > 0) {
                while ((int)cells.size() < idx - 1) cells.push_back("");
                cells.push_back("");
                lastCol = idx - 1;
            }
            p = selfEnd + 2;
            continue;
        }
        if (cellEnd == std::string::npos) break;
        std::string body = rowXml.substr(cellPos, cellEnd - cellPos);
        int idx = -1;
        size_t ip = body.find("ss:Index=\"");
        if (ip != std::string::npos) idx = atoi(body.c_str() + ip + 10);
        std::string text;
        size_t d = body.find("<Data");
        if (d != std::string::npos) {
            size_t gt = body.find('>', d);
            size_t de = body.find("</Data>", gt);
            if (gt != std::string::npos && de != std::string::npos)
                text = xmlUnescape(body.substr(gt + 1, de - gt - 1));
        }
        if (idx > 0) {
            while ((int)cells.size() < idx - 1) cells.push_back("");
            cells.push_back(text);
            lastCol = idx - 1;
        } else {
            cells.push_back(text);
            lastCol++;
        }
        p = cellEnd + 7;
    }
    return cells;
}

bool importRows(const std::wstring& path, std::vector<Row>& rowsOut, std::string& err) {
    rowsOut.clear();
    std::string ext = lowerAscii(w8(fileNameOf(path)));
    size_t dot = ext.rfind('.');
    ext = dot == std::string::npos ? "" : ext.substr(dot + 1);
    std::string raw;
    if (!readFileBytes(path, raw)) { err = "Не удалось открыть файл"; return false; }

    if (ext == "xlsx") {
        std::map<std::string, std::string> files;
        if (!zipReadStored(raw, files) || !files.count("xl/worksheets/sheet1.xml")) {
            err = "Формат xlsx не поддерживается для чтения (сохраните файл как CSV или используйте файл, созданный этой программой)";
            return false;
        }
        std::string sheet = files["xl/worksheets/sheet1.xml"];
        std::vector<std::string> shared;
        if (files.count("xl/sharedStrings.xml")) {
            std::string ss = files["xl/sharedStrings.xml"];
            size_t p = 0;
            while ((p = ss.find("<si>", p)) != std::string::npos) {
                size_t e = ss.find("</si>", p);
                if (e == std::string::npos) break;
                std::string body = ss.substr(p, e - p);
                size_t t = body.find("<t");
                std::string v;
                if (t != std::string::npos) {
                    size_t gt = body.find('>', t), te = body.find("</t>", gt);
                    if (gt != std::string::npos && te != std::string::npos) v = xmlUnescape(body.substr(gt + 1, te - gt - 1));
                }
                shared.push_back(v);
                p = e + 5;
            }
        }
        std::vector<std::vector<std::string>> grid;
        size_t p = 0;
        while ((p = sheet.find("<row", p)) != std::string::npos) {
            size_t e = sheet.find("</row>", p);
            if (e == std::string::npos) break;
            std::string rowXml = sheet.substr(p, e - p);
            std::vector<std::string> cells;
            size_t q = 0;
            while ((q = rowXml.find("<c ", q)) != std::string::npos) {
                size_t ce = rowXml.find("</c>", q);
                size_t self = rowXml.find("/>", q);
                if (self != std::string::npos && (ce == std::string::npos || self < ce)) {
                    cells.push_back("");
                    q = self + 2;
                    continue;
                }
                if (ce == std::string::npos) break;
                std::string body = rowXml.substr(q, ce - q);
                int cellIndex = -1;
                {
                    size_t rp = body.find(" r=\"");
                    if (rp != std::string::npos) {
                        size_t i = rp + 4;
                        int idx = 0;
                        while (i < body.size() && body[i] >= 'A' && body[i] <= 'Z') { idx = idx * 26 + (body[i] - 'A' + 1); i++; }
                        cellIndex = idx - 1;
                    }
                }
                std::string val;
                size_t ip = body.find("<is>");
                if (ip != std::string::npos) {
                    size_t t = body.find("<t", ip);
                    size_t gt = t == std::string::npos ? std::string::npos : body.find('>', t);
                    size_t te = gt == std::string::npos ? std::string::npos : body.find("</t>", gt);
                    if (te != std::string::npos) val = xmlUnescape(body.substr(gt + 1, te - gt - 1));
                } else {
                    size_t vp = body.find("<v>");
                    if (vp != std::string::npos) {
                        size_t ve = body.find("</v>", vp);
                        if (ve != std::string::npos) {
                            val = body.substr(vp + 3, ve - vp - 3);
                            if (body.find("t=\"s\"") != std::string::npos) {
                                int idx = atoi(val.c_str());
                                if (idx >= 0 && idx < (int)shared.size()) val = shared[idx];
                            }
                        }
                    }
                }
                if (cellIndex >= 0) {
                    while ((int)cells.size() < cellIndex) cells.push_back("");
                    if ((int)cells.size() == cellIndex) cells.push_back(val);
                    else cells[(size_t)cellIndex] = val;
                } else cells.push_back(val);
                q = ce + 4;
            }
            grid.push_back(cells);
            p = e + 6;
        }
        applyGrid(grid, rowsOut);
        if (rowsOut.empty()) { err = "В файле нет строк с именем ПК"; return false; }
        return true;
    }

    std::string text = readTextFile(path);
    if (text.empty()) { err = "Файл пуст"; return false; }

    if (ext == "xls") {
        std::vector<std::vector<std::string>> grid;
        size_t p = 0;
        while ((p = text.find("<Row", p)) != std::string::npos) {
            size_t e = text.find("</Row>", p);
            if (e == std::string::npos) break;
            grid.push_back(xmlRowCells(text.substr(p, e - p)));
            p = e + 6;
        }
        if (grid.empty()) { err = "Не удалось прочитать xls (поддерживается XML-формат этой программы)"; return false; }
        applyGrid(grid, rowsOut);
        if (rowsOut.empty()) { err = "В файле нет строк с именем ПК"; return false; }
        return true;
    }

    // txt / csv
    char sep = '\t';
    if (ext == "csv") {
        sep = ';';
        std::string firstLine = text.substr(0, text.find('\n'));
        if (firstLine.find(';') == std::string::npos && firstLine.find(',') != std::string::npos) sep = ',';
    } else {
        std::string firstLine = text.substr(0, text.find('\n'));
        if (firstLine.find('\t') == std::string::npos)
            sep = firstLine.find(';') != std::string::npos ? ';' : ',';
    }
    std::vector<std::vector<std::string>> grid;
    for (auto& line : splitLines(text)) {
        if (trim(line).empty()) continue;
        grid.push_back(sep == '\t' ? splitStr(line, '\t', true) : parseCsvLine(line, sep));
    }
    applyGrid(grid, rowsOut);
    if (rowsOut.empty()) { err = "В файле нет строк с именем ПК"; return false; }
    return true;
}
