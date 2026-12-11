#pragma once
#include "db.h"

enum ExportFormat { FMT_TXT, FMT_CSV, FMT_XLS, FMT_XLSX };

bool exportRows(const std::wstring& path, ExportFormat fmt, const std::vector<Row>& rows, std::string& err);
bool importRows(const std::wstring& path, std::vector<Row>& rowsOut, std::string& err);

std::string exportFormatExt(ExportFormat f);
