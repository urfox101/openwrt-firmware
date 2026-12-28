#pragma once

namespace mesh::app {

// Runs until a signal ends it. Returns the exit status, platform::kRestart when
// a changed configuration needs a fresh start.
int run_daemon();

}  // namespace mesh::app
