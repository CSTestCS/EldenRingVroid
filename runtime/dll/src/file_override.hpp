#pragma once
#include <string>

#include "ervroid/json.hpp"

namespace ervroid {
// Makes the game load files from modDir (e.g. mod/parts/*.partsbnd.dcx) instead of its archives.
// Configured by offsets.json "functions.virtualToArchivePath" and "dlString".
bool installFileOverride(const Json& offsets, const std::wstring& modDir);
}  // namespace ervroid
