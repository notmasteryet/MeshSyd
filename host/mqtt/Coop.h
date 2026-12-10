// Tasks for the web build: the MQTT feed's connections run as JSPI tasks instead of threads (browser threads
// need cross-origin isolation headers, which GitHub Pages can't send). A task runs until it would block (a read
// with a timeout, a sleep, a connect), then suspends while the main loop and the browser run (Coop.cpp).
// Native builds keep real threads and don't use this.
#pragma once
#ifdef __EMSCRIPTEN__
#include <functional>

namespace meshsyd {
void coopSpawn(std::function<void()> body);   // starts a task (from the browser's event loop, right after)
void coopYield();                             // inside a task: let everything else run for a moment
void coopSleep(int ms);                       // inside a task: yield until ms have passed
bool coopInTask();
}
#endif
