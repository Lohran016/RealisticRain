#pragma once
// What a player's log must not carry: their Windows account's name, in the paths of their profile folder (the multiplayer
// client's module, Documents, a mod's folder under AppData). A player's log of 2026-11-12 named theirs in TruckersMP's path.
// The profile folder is written as %USERPROFILE% instead; nothing else of a path changes, so what a path says stays readable.

#include <string>
#include <string_view>

namespace rr {

// `text` with every occurrence of the folder `profile` ("C:\Users\<name>") written as "%USERPROFILE%": letters compared without
// their case, '\' and '/' alike, and only where the folder's name ends there ("C:\Users\al" is not replaced in "C:\Users\alex").
// A profile of fewer than 4 characters (none known) leaves the text as it is.
std::string ReplaceUserProfile(std::string_view text, std::string_view profile);

} // namespace rr
