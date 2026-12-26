#pragma once

#include "crash_dump_core.h"

#include <filesystem>

namespace island::crash_dump {

// Registers the process-wide SetUnhandledExceptionFilter handler and configures
// the target crashes/ directory (runs rotation on startup).
void install(const std::filesystem::path& dataDirectory) noexcept;

// Updates the active crashes/ directory (e.g. after resolving server.data) and
// runs bounded rotation cleanup.
void setCrashDirectory(const std::filesystem::path& crashesDirectory) noexcept;

// Returns the currently configured crashes/ directory.
std::filesystem::path currentCrashDirectory();

} // namespace island::crash_dump
