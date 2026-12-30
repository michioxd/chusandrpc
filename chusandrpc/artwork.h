#pragma once
#include <filesystem>
#include <string>

std::string artworkUrl(const std::filesystem::path& cache, unsigned song,
                       const std::filesystem::path& jacket);
