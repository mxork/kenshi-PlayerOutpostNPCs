// Writes LogLines to RE_Kenshi_log.txt. Safe to call from any thread.
#pragma once

#include "Config.h"
#include "LogLine.h"

#include <string>

namespace ponlog
{
    void init();

    // An event the checker reads. Written only with the "Debug logging" setting
    // on; "trace" events also need PON_TRACE.
    void event(const LogLine& line);

    // written whatever the setting: start-up and failures
    void always(const LogLine& line);

    // Something to learn from. Lines with the same key are written at most once
    // every few seconds, with the number of calls since the last one.
    void trace(const std::string& key, LogLine line);

    // main loop only: writes what other threads queued
    void flush();

    bool onMainThread();
}
