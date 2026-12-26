// Pictures read from the player's own game files (romfs/Layout/*.szs): nothing of the game is in this program nor downloaded.
#pragma once
#include "net.h"

namespace gamefiles {
void set_root(const string& data_dir);                     // the folder with romfs/ and img/
Bitmap picture(const string& archive, const string& name);  // archive "WeaponIcon_00", name "Wst_Shooter_Short_00" (its ^x suffix is not needed)
vector<string> names(const string& archive);               // (tests)
void idle();                                               // frees the archives nobody asked for lately
}
