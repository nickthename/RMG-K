#include "SmashFiles.hpp"

#include <cstring>
#include <set>

namespace rmgk::smash64
{
uint32_t be32(const std::vector<char>& data, size_t at)
{
    const auto* p = reinterpret_cast<const unsigned char*>(data.data()) + at;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

uint32_t be32(const std::vector<uint8_t>& data, size_t at)
{
    const uint8_t* p = data.data() + at;
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

uint16_t be16(const std::vector<uint8_t>& data, size_t at)
{
    return uint16_t((data[at] << 8) | data[at + 1]);
}

namespace
{
constexpr size_t kMaxFileBytes = 4 * 1024 * 1024;

//
// vpk0, the game's compression (a port of syDmaDecodeVpk0 in the original
// game's decompilation): Huffman-coded literals and back references, read
// most significant bit first from big-endian 16-bit words.
//

class Vpk0Reader
{
  public:
    Vpk0Reader(const uint8_t* data, size_t size) : m_data(data), m_size(size)
    {
    }

    bool bits(int count, uint32_t& out)
    {
        while (m_count < count)
        {
            if (m_pos + 2 > m_size)
                return false;
            m_buffer = ((m_buffer << 16) | (uint64_t(m_data[m_pos]) << 8) | m_data[m_pos + 1]) & 0xFFFFFFFFFFFFull;
            m_pos += 2;
            m_count += 16;
        }
        m_count -= count;
        out = uint32_t((m_buffer >> m_count) & ((uint64_t(1) << count) - 1));
        return true;
    }

  private:
    const uint8_t* m_data;
    size_t m_size;
    size_t m_pos = 0;
    uint64_t m_buffer = 0;
    int m_count = 0;
};

struct Vpk0Node
{
    int Left = -1;
    int Right = -1;
    // A leaf's value: how many bits to read next.
    int Value = 0;
};

// Builds a tree into nodes and returns its root, or -1 for an empty one.
bool vpk0_tree(Vpk0Reader& reader, std::vector<Vpk0Node>& nodes, int& root)
{
    std::vector<int> stack;
    for (;;)
    {
        uint32_t bit = 0;
        if (!reader.bits(1, bit))
            return false;
        if (bit == 1)
        {
            if (stack.size() < 2)
                break;
            const int right = stack.back();
            stack.pop_back();
            const int left = stack.back();
            stack.pop_back();
            nodes.push_back({ left, right, 0 });
            stack.push_back(int(nodes.size()) - 1);
        }
        else
        {
            uint32_t value = 0;
            if (!reader.bits(8, value))
                return false;
            nodes.push_back({ -1, -1, int(value) });
            stack.push_back(int(nodes.size()) - 1);
        }
        if (nodes.size() > 4096)
            return false;
    }
    root = stack.empty() ? -1 : stack.front();
    return true;
}

bool vpk0_value(Vpk0Reader& reader, const std::vector<Vpk0Node>& nodes, int root, uint32_t& out)
{
    if (root < 0)
        return false;
    int node = root;
    while (nodes[size_t(node)].Left >= 0)
    {
        uint32_t bit = 0;
        if (!reader.bits(1, bit))
            return false;
        node = bit ? nodes[size_t(node)].Right : nodes[size_t(node)].Left;
    }
    const int width = nodes[size_t(node)].Value;
    if (width > 32)
        return false;
    if (width == 0)
    {
        out = 0;
        return true;
    }
    return reader.bits(width, out);
}

bool vpk0_decode(const uint8_t* data, size_t size, std::vector<uint8_t>& out)
{
    Vpk0Reader reader(data, size);
    uint32_t magic = 0, outSize = 0, method = 0;
    if (size < 9 || std::memcmp(data, "vpk0", 4) != 0 || !reader.bits(32, magic) || !reader.bits(32, outSize) ||
        !reader.bits(8, method) || outSize > kMaxFileBytes)
        return false;
    std::vector<Vpk0Node> nodes;
    int offsets = -1, lengths = -1;
    if (!vpk0_tree(reader, nodes, offsets) || !vpk0_tree(reader, nodes, lengths))
        return false;

    out.clear();
    out.reserve(outSize);
    while (out.size() < outSize)
    {
        uint32_t flag = 0;
        if (!reader.bits(1, flag))
            return false;
        if (flag == 0)
        {
            uint32_t literal = 0;
            if (!reader.bits(8, literal))
                return false;
            out.push_back(uint8_t(literal));
            continue;
        }
        int64_t from = 0;
        uint32_t value = 0;
        if (!vpk0_value(reader, nodes, offsets, value))
            return false;
        if (method != 0)
        {
            uint32_t extra = 0;
            if (value <= 2)
            {
                extra = value + 1;
                if (!vpk0_value(reader, nodes, offsets, value))
                    return false;
            }
            from = int64_t(out.size()) - int64_t(value) * 4 - int64_t(extra) + 8;
        }
        else
        {
            from = int64_t(out.size()) - int64_t(value);
        }
        uint32_t length = 0;
        if (!vpk0_value(reader, nodes, lengths, length))
            return false;
        // Overlapping copies repeat what they just wrote, byte by byte.
        for (uint32_t k = 0; k < length; k++)
        {
            const int64_t at = from + k;
            if (at < 0 || at >= int64_t(out.size()))
                return false;
            out.push_back(out[size_t(at)]);
        }
    }
    out.resize(outSize);
    return true;
}

//
// The game's file table: 12-byte big-endian entries, u32 data offset (bit
// 31: vpk0-compressed) from the end of the table, u16 internal relocation
// chain start, u16 stored size, u16 external chain start, u16 size, the
// sizes and chain starts in 32-bit words (0xFFFF: no chain).
//

bool load_game_file(const std::vector<char>& rom, uint32_t table, uint32_t count, uint32_t id, GameFile& file)
{
    if (id >= count)
        return false;
    const uint64_t entry = uint64_t(table) + uint64_t(id) * 12;
    const uint64_t dataBase = uint64_t(table) + (uint64_t(count) + 1) * 12;
    if (entry + 12 > rom.size())
        return false;
    const uint32_t word = be32(rom, size_t(entry));
    const auto u16at = [&rom](uint64_t at) {
        return uint16_t((uint8_t(rom[size_t(at)]) << 8) | uint8_t(rom[size_t(at) + 1]));
    };
    const uint16_t externChain = u16at(entry + 8);
    const uint64_t storedBytes = uint64_t(u16at(entry + 6)) * 4;
    const uint64_t sizeBytes = uint64_t(u16at(entry + 10)) * 4;
    const uint64_t start = dataBase + (word & 0x7FFFFFFF);
    if (start + storedBytes > rom.size() || sizeBytes > kMaxFileBytes)
        return false;

    const auto* stored = reinterpret_cast<const uint8_t*>(rom.data()) + start;
    if (word & 0x80000000)
    {
        if (!vpk0_decode(stored, size_t(storedBytes), file.Data))
            return false;
    }
    else
    {
        file.Data.assign(stored, stored + storedBytes);
    }
    if (file.Data.size() != sizeBytes)
        return false;

    // The file ids of the external pointers follow the stored data, in chain order.
    uint64_t idsAt = start + storedBytes;
    std::set<uint32_t> seen;
    for (uint32_t at = externChain; at != 0xFFFF;)
    {
        const uint32_t offset = at * 4;
        if (offset + 4 > file.Data.size() || idsAt + 2 > rom.size() || !seen.insert(offset).second)
            return false;
        file.Externs[offset] = u16at(idsAt);
        idsAt += 2;
        at = be16(file.Data, offset);
    }
    return true;
}

} // namespace

const GameFile* GameFiles::file(uint32_t id)
{
    auto it = m_files.find(id);
    if (it == m_files.end())
    {
        std::optional<GameFile> loaded(std::in_place);
        if (!load_game_file(m_rom, m_table, m_count, id, *loaded))
            loaded.reset();
        it = m_files.emplace(id, std::move(loaded)).first;
    }
    return it->second ? &*it->second : nullptr;
}

bool GameFiles::deref(uint32_t id, uint32_t offset, uint32_t& targetFile, uint32_t& target)
{
    const GameFile* f = file(id);
    if (!f || uint64_t(offset) + 4 > f->Data.size())
        return false;
    target = (be32(f->Data, offset) & 0xFFFF) * 4;
    const auto ext = f->Externs.find(offset);
    targetFile = ext != f->Externs.end() ? ext->second : id;
    const GameFile* t = file(targetFile);
    return t && target < t->Data.size();
}
}
