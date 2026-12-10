#include "Coop.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/stack.h>
#include <map>
#include <memory>
#include <vector>

namespace meshsyd {

// JSPI (Chrome/Edge 137+, Firefox 153+; the web build needs it): every task is its own call from JavaScript into
// a promising export, so its wasm stack suspends on its own and the main loop doesn't drive it.
// JSPI switches only the wasm stack, not Emscripten's C stack in linear memory (__stack_pointer: locals whose
// address is taken, std::string buffers, ...). So each task gets its own C stack: switched to on entry and after
// every resume, and switched back (to whatever was running outside, i.e. the main loop's) before it suspends
// or ends. Outside a task the stack pointer is therefore always the main loop's.
extern "C" void _emscripten_stack_restore(uintptr_t sp);   // emscripten's stack_ops.S
namespace {
struct JTask { std::function<void()> body; std::vector<char> stack; };
std::map<int, std::unique_ptr<JTask>> g_jt;
int g_next = 1;
uintptr_t g_outer = 0;   // the stack pointer outside the running task (set on every entry / resume)
int g_depth = 0;         // inside a task

__attribute__((noinline)) void runBody(JTask* t) { t->body(); }   // its frames: on the task's own stack
}
EM_JS(void, coop_start_js, (int id), { setTimeout(() => Module['_meshsyd_coop_run'](id), 0); });
extern "C" EMSCRIPTEN_KEEPALIVE void meshsyd_coop_run(int id) {   // a JSPI export (CMakeLists JSPI_EXPORTS)
  auto it = g_jt.find(id);
  if (it == g_jt.end()) return;
  JTask* t = it->second.get();
  uintptr_t top = (uintptr_t(t->stack.data()) + t->stack.size()) & ~uintptr_t(15);
  g_outer = emscripten_stack_get_current();
  g_depth++;
  _emscripten_stack_restore(top);
  runBody(t);
  _emscripten_stack_restore(g_outer);   // (g_outer: refreshed by the last resume)
  g_depth--;
  g_jt.erase(id);   // frees the stack we just left
}
void coopSpawn(std::function<void()> body) {
  int id = g_next++;
  auto t = std::make_unique<JTask>();
  t->body = std::move(body);
  t->stack.resize(256 * 1024);
  g_jt[id] = std::move(t);
  coop_start_js(id);
}
bool coopInTask() { return g_depth > 0; }
static void suspendFor(unsigned ms) {
  if (!g_depth) { emscripten_sleep(ms); return; }
  uintptr_t mine = emscripten_stack_get_current();
  _emscripten_stack_restore(g_outer);
  emscripten_sleep(ms);                       // others (the main loop, other tasks) run meanwhile
  g_outer = emscripten_stack_get_current();   // whoever is outside now (the main loop's)
  _emscripten_stack_restore(mine);
}
void coopYield() { suspendFor(1); }
void coopSleep(int ms) { suspendFor(ms > 0 ? unsigned(ms) : 1); }

}  // namespace meshsyd
#endif
