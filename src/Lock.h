#pragma once

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

struct Mutex
{
    Mutex() { InitializeCriticalSection(&section); }
    CRITICAL_SECTION section;
};

struct Lock
{
    explicit Lock(Mutex& m) : mutex(m) { EnterCriticalSection(&mutex.section); }
    ~Lock() { LeaveCriticalSection(&mutex.section); }
    Mutex& mutex;
};
