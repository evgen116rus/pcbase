#pragma once
#include "db.h"

// Parses one AIDA64 text report and fills the hardware part of a row.
// Returns false when the file is not an AIDA64 report.
bool parseReportFile(const std::wstring& path, Row& row, std::string& err);

// Older DB rows / extra fields
void applyReferenceLookups(Row& row);
std::string reportNameFromFile(const std::wstring& path);
std::string reportDateFromFile(const std::wstring& path);
std::wstring findReportForPc(const std::wstring& dir, const std::string& pcName, const std::string& storedFile);
