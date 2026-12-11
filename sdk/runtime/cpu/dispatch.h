#pragma once
#include <filesystem>

#include "cpu/x86_context.h"

// the game's code as a separate binary: dispatch.cpp keeps the table it exports
namespace dispatch {
// loads the DLL (Windows) or shared object (elsewhere) holding the recompiled code
bool Load(const std::filesystem::path& path);
// a function's own body from the loaded code, ignoring any hook that replaces it: what a wrapper's GUEST_ORIG calls
X86Func* Original(const char* symbol);
}  // namespace dispatch
