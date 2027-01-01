// Link-time stub for libpreloader.so (NOT packaged).
// Working Preloader mods link against libpreloader.so so the .so carries
// DT_NEEDED libpreloader.so; at runtime the loader resolves it to the
// already-loaded Preloader library. Without DT_NEEDED, dlopen(RTLD_NOW)
// fails on unresolved pl:: symbols (Java-loaded libpreloader is not in
// the global namespace), so the mod silently never loads.
#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>

namespace pl::memory {
int hook(FuncPtr, FuncPtr, FuncPtr*, HookPriority) { return -1; }
bool unhook(FuncPtr, FuncPtr) { return false; }
} // namespace pl::memory

namespace pl::modmenu {
bool registerModule(const ModuleInfo&) { return false; }
void unregisterModule(std::string_view) {}
void setModuleEnabled(std::string_view, bool) {}
void submitDrawCommands(std::string_view, std::span<const DrawCommand>) {}
bool registerFont(std::string_view, std::span<const unsigned char>) { return false; }
} // namespace pl::modmenu
