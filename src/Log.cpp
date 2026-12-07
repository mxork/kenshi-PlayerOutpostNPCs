#include "Log.h"
#include "Lock.h"
#include "Settings.h"

#include <Debug.h>

#include <map>
#include <vector>

namespace
{
    const DWORD TRACE_INTERVAL_MS = 3000;
    const size_t TRACE_KEYS_MAX = 4000;

    struct Seen
    {
        Seen() : last(0), missed(0) {}
        DWORD last;
        long missed;
    };

    Mutex s_mutex;
    std::vector<std::string> s_queue;
    std::map<std::string, Seen> s_seen;
    long s_sequence = 0;
    DWORD s_start = 0;
    DWORD s_mainThread = 0; // set by the first flush

    void write()
    {
        for (size_t i = 0; i < s_queue.size(); ++i)
            DebugLog(s_queue[i]);
        s_queue.clear();
    }

    void queue(const LogLine& line)
    {
        s_queue.push_back(line.str(++s_sequence,
            static_cast<long>(GetTickCount() - s_start)));
        // written at once on the main thread so a crash loses little
        if (GetCurrentThreadId() == s_mainThread)
            write();
    }
}

namespace ponlog
{
    void init()
    {
        s_start = GetTickCount();
    }

    void always(const LogLine& line)
    {
        Lock lock(s_mutex);
        queue(line);
    }

    void event(const LogLine& line)
    {
        if (!g_settings.debugLog
            || (!PON_TRACE && line.body().compare(0, 11, "\"e\":\"trace\"") == 0))
            return;
        Lock lock(s_mutex);
        queue(line);
    }

    void trace(const std::string& key, LogLine line)
    {
#if PON_TRACE
        if (!g_settings.debugLog)
            return;
        Lock lock(s_mutex);
        if (s_seen.size() > TRACE_KEYS_MAX)
            s_seen.clear();
        Seen& seen = s_seen[key];
        DWORD now = GetTickCount();
        if (seen.last && now - seen.last < TRACE_INTERVAL_MS)
        {
            ++seen.missed;
            return;
        }
        line.i("missed", seen.missed).b("main", GetCurrentThreadId() == s_mainThread);
        seen.last = now ? now : 1;
        seen.missed = 0;
        queue(line);
#else
        (void)key;
        (void)line;
#endif
    }

    void flush()
    {
        Lock lock(s_mutex);
        s_mainThread = GetCurrentThreadId();
        write();
    }

    bool onMainThread()
    {
        return GetCurrentThreadId() == s_mainThread;
    }
}
