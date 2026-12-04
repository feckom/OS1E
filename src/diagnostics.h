#pragma once

// The startup part of the --debug-log file: build, hardware, devices and settings.

namespace os1e {

class Database;

void LogStartupSnapshot(Database& db);

} // namespace os1e
