#pragma once
#include <windows.h>

#include <atomic>
#include <mutex>
#include <string>

struct PlayerPresence {
    std::mutex mutex;
    std::string line;
    bool enabled = false;
};

struct GameProfile;
void runPresence(HMODULE module, const std::atomic<unsigned>& current,
                 const std::atomic<unsigned>& earned,
                 const std::atomic<unsigned>& remaining,
                 const GameProfile* profile, bool installed,
                 PlayerPresence& player);
