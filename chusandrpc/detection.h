#pragma once

#include <array>
#include <cstddef>

struct SceneSlot {
    unsigned table, tick;
};

struct GameProfile {
    const char* version;
    const char* icon;
    unsigned timestamp, imageSize;
    std::array<SceneSlot, 8> slots;
    unsigned stateOffset, playingState, chartOffset;
    unsigned scoreManager, scorePlayer, scoreData, earnedScore, lostScore;
    unsigned playerName, alternateName, playerLevel, playerRating;
    unsigned firstGuestState, lastGuestState, loginChallengeState,
        loginBonusState;
};

const GameProfile* detectGame(const std::byte* image);
