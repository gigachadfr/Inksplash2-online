// What the runtime (in the app) and the game's code (libgame.so, made on the player's PC) agree on. One more each time they stop
// fitting together: a change of Ctx or rt.h, of what gen.py calls in the runtime, of the hooks (setup.py GEN_HOOKS). A phone whose
// libgame.so has another number asks the player to send it again.
#define GAME_ABI 1
