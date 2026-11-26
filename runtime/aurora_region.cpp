// Aurora names the memory card after the region of the game id its DVD layer would have read (disabled here).
#include <cstring>
namespace aurora { extern char g_gameName[4]; }
extern "C" void aurora_set_game_name(const char* id) { std::memcpy(aurora::g_gameName, id, 4); }
