#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

// Shared by the stage picker and the replay practice HUD. Nothing is
// read until the caller requests a file from the local cartridge image.
namespace rmgk::smash64
{
uint32_t be32(const std::vector<char>& data, size_t at);
uint32_t be32(const std::vector<uint8_t>& data, size_t at);
uint16_t be16(const std::vector<uint8_t>& data, size_t at);

struct GameFile
{
    std::vector<uint8_t> Data;
    // Pointer words that point into another file: offset -> file id.
    std::map<uint32_t, uint32_t> Externs;
};

class GameFiles
{
  public:
    GameFiles(const std::vector<char>& rom, uint32_t table, uint32_t count)
        : m_rom(rom), m_table(table), m_count(count) {}

    const GameFile* file(uint32_t id);
    // Resolve both local and external pointers in a file's relocation chain.
    bool deref(uint32_t id, uint32_t offset, uint32_t& targetFile, uint32_t& target);

  private:
    const std::vector<char>& m_rom;
    uint32_t m_table, m_count;
    std::map<uint32_t, std::optional<GameFile>> m_files;
};
}
