#include "detection.h"

#include <windows.h>

#include <cstdint>

namespace {
constexpr GameProfile profiles[] = {
    {"CHUNITHM Mate PLUS",
     "chusan11",
     0x6ad0af0b,
     0x1ef0000,
     {{{0x156f1b8, 0x2935c},
       {0x156f3a8, 0x10e10},
       {0x1571490, 0x83dc},
       {0x156adf0, 0x4d79d},
       {0x1571628, 0x3c15f},
       {0x1571a30, 0x1c12},
       {0x1571504, 0x5a2db},
       {0x156b460, 0x234e3}}},
     0x10,
     15,
     0x5cc,
     0x190a954,
     4,
     0x1960,
     0x2fc,
     0x300,
     0x29b0,
     0x29c8,
     0x2a18,
     0x2a30,
     5,
     10,
     46,
     47},
    {"CHUNITHM Mate",
     "chusan10",
     0x6a0a7162,
     0x1e9e000,
     {{{0x1528f60, 0x299d8},
       {0x1529138, 0x10a7d},
       {0x152b0ec, 0x8206},
       {0x1524bf8, 0x4d798},
       {0x152b28c, 0x3c475},
       {0x152b698, 0x1bef},
       {0x152b160, 0x59fc0},
       {0x15252c0, 0x23cae}}},
     0x10,
     15,
     0x5b4,
     0x18b969c,
     4,
     0x1848,
     0x2fc,
     0x300,
     0x2868,
     0x2880,
     0x28d0,
     0x28e8,
     5,
     10,
     ~0u,
     46},
};
}

const GameProfile* detectGame(const std::byte* image) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* pe =
        reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + dos->e_lfanew);
    for (const auto& profile : profiles) {
        if (pe->FileHeader.TimeDateStamp != profile.timestamp ||
            pe->OptionalHeader.SizeOfImage != profile.imageSize)
            continue;
        bool matches = true;
        for (const auto& slot : profile.slots) {
            if (*reinterpret_cast<const std::uintptr_t*>(image + slot.table) !=
                reinterpret_cast<std::uintptr_t>(image + slot.tick)) {
                matches = false;
                break;
            }
        }
        if (matches) return &profile;
    }
    return nullptr;
}
