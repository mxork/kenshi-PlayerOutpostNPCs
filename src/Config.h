// Compile flags. build.sh sets them from environment variables.
#pragma once

// 1: also write "trace" lines (investigation of the game's behaviour). Either
// way nothing beyond start-up is logged unless the "debugLog" setting is on.
#ifndef PON_TRACE
#define PON_TRACE 0
#endif

#define PON_VERSION "0.6.1"
