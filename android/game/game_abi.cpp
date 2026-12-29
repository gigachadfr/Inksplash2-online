// In libgame.so, beside the game's code: which runtime it is made for (rt_main.cpp game_lib_load).
#include "rt.h"
#include "game_abi.h"
extern "C" const u32 inksplash_game_abi[2];
const u32 inksplash_game_abi[2] = {GAME_ABI, (u32)sizeof(Ctx)};
