#pragma once

// One transport session at a time, including the asynchronous connect/reconnect phases.
// Entering view-only from control drains held input before sealing the send boundary.
namespace ViewerInput {
void begin(bool watch);
void setWatching(bool watch);
bool watching();
void end();
}
