// The cheat codes of a game (codes.cpp), for the in-game menu
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

struct Cheat {
  std::string name;
  bool replay = false; // Action Replay, decrypted; else Gecko
  bool on = false;
  bool ours = false;   // from the game's own file, not from Dolphin's lists
  const char* why = nullptr; // it cannot work here: the reason, in French (texts.inc)
  std::vector<std::pair<uint32_t, uint32_t>> lines;
};
std::vector<Cheat>& codes_list();
void codes_load();                          // reads the files again; what is on stays on
bool codes_toggle(size_t i);                // and writes it down; false: this code cannot work
int codes_add(const std::string& text);     // codes as copied from a web page: how many were understood
std::string codes_path();                   // the game's file, made if there is none yet
