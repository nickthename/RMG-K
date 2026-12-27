#define CORE_INTERNAL
#include "StageList.hpp"
#include "SmashFiles.hpp"
#include "Library.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <set>

//
// Local Variables
//

namespace
{
// Crockford's base32: no I, L, O or U, so a code can't be misread or spell much.
constexpr char kCodeAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
// Version 2 is version 1's layout with Random icons as entries (the Random
// id, mode 0); a list without them keeps version 1, which older clients read.
constexpr int kCodeVersion = 1;
constexpr int kCodeVersionRandomIcons = 2;
constexpr int kVersionBits = 4;
constexpr int kCountBits = 7;
constexpr int kEntryBits = 10;
constexpr int kCrcBits = 16;
constexpr int kGroupLength = 4;

// A string of '0'/'1': codes are at most a few hundred bits.
using Bits = std::string;

void append_bits(Bits& bits, uint32_t value, int count)
{
    for (int i = count - 1; i >= 0; i--)
        bits.push_back(((value >> i) & 1) ? '1' : '0');
}

uint32_t read_bits(const Bits& bits, size_t at, int count)
{
    uint32_t value = 0;
    for (int i = 0; i < count; i++)
        value = (value << 1) | (bits[at + i] == '1' ? 1u : 0u);
    return value;
}

// CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, no reflection, no final xor)
// over the salt and then the bits, zero-padded to whole bytes.
uint16_t code_crc(const std::string& salt, const Bits& bits)
{
    uint32_t crc = 0xFFFF;
    const auto feed = [&crc](uint8_t byte) {
        crc ^= uint32_t(byte) << 8;
        for (int i = 0; i < 8; i++)
            crc = ((crc & 0x8000) ? ((crc << 1) ^ 0x1021) : (crc << 1)) & 0xFFFF;
    };
    for (unsigned char c : salt)
        feed(c);
    for (size_t i = 0; i < bits.size(); i += 8)
    {
        uint8_t byte = 0;
        for (size_t k = 0; k < 8; k++)
            byte = uint8_t((byte << 1) | ((i + k < bits.size() && bits[i + k] == '1') ? 1 : 0));
        feed(byte);
    }
    return uint16_t(crc);
}

using namespace rmgk::smash64;

uint8_t scale5(uint32_t value)
{
    return uint8_t(value * 255 / 31);
}

// A libultra Sprite (0x44 bytes) with 16-bit RGBA bitmaps, which every stage
// icon is: width +0x04, height +0x06, attr +0x14, bitmap count +0x28, format
// and texel size +0x30/+0x31, Bitmap* +0x34. A Bitmap (0x10 bytes): width,
// image width, buffer pointer at +8, rows at +0xC. The bitmaps stack top to
// bottom. SP_TEXSHUF in attr: odd rows are stored with their 32-bit words
// swapped in each 64-bit pair, as TMEM wants them, so texel x of an odd row
// sits at x ^ 2.
bool decode_sprite(GameFiles& files, uint32_t fileId, uint32_t at, CoreStageIcon& icon)
{
    const GameFile* f = files.file(fileId);
    if (!f || uint64_t(at) + 0x44 > f->Data.size())
        return false;
    const std::vector<uint8_t>& d = f->Data;
    const uint16_t attr = be16(d, at + 0x14);
    const uint16_t bitmaps = be16(d, at + 0x28);
    const uint8_t format = d[at + 0x30];
    const uint8_t texel = d[at + 0x31];
    if (format != 0 || texel != 2 || bitmaps == 0 || bitmaps > 64)
        return false;
    uint32_t bitmapFile = 0, bitmapAt = 0;
    if (!files.deref(fileId, at + 0x34, bitmapFile, bitmapAt))
        return false;

    icon = {};
    for (uint32_t i = 0; i < bitmaps; i++)
    {
        const GameFile* bf = files.file(bitmapFile);
        const uint32_t entry = bitmapAt + i * 16;
        if (!bf || uint64_t(entry) + 16 > bf->Data.size())
            return false;
        const int width = int16_t(be16(bf->Data, entry));
        const int imageWidth = int16_t(be16(bf->Data, entry + 2));
        const int rows = int16_t(be16(bf->Data, entry + 12));
        uint32_t bufferFile = 0, bufferAt = 0;
        if (width <= 0 || width > 1024 || imageWidth < width || rows <= 0 || rows > 1024 ||
            (icon.Width != 0 && icon.Width != width) || !files.deref(bitmapFile, entry + 8, bufferFile, bufferAt))
            return false;
        const GameFile* buffer = files.file(bufferFile);
        if (!buffer || uint64_t(bufferAt) + uint64_t(rows) * imageWidth * 2 > buffer->Data.size())
            return false;
        icon.Width = width;
        for (int y = 0; y < rows; y++)
        {
            for (int x = 0; x < width; x++)
            {
                const int stored = ((attr & 0x200) && (y & 1)) ? (x ^ 2) : x;
                if (stored >= imageWidth)
                    return false;
                const uint16_t v = be16(buffer->Data, bufferAt + (uint32_t(y) * imageWidth + stored) * 2);
                icon.Rgba.push_back(scale5((v >> 11) & 31));
                icon.Rgba.push_back(scale5((v >> 6) & 31));
                icon.Rgba.push_back(scale5((v >> 1) & 31));
                icon.Rgba.push_back((v & 1) ? 255 : 0);
            }
        }
        icon.Height += rows;
    }
    return icon.Width > 0 && icon.Height > 0;
}
} // namespace

//
// Exported Functions
//

CORE_EXPORT const CoreStageListStage* CoreStageListInfo::stage(int id) const
{
    for (const CoreStageListStage& s : Stages)
    {
        if (s.Id == id)
            return &s;
    }
    return nullptr;
}

CORE_EXPORT const CoreStageListPreset* CoreStageListInfo::preset(const std::string& id) const
{
    for (const CoreStageListPreset& p : Presets)
    {
        if (p.Id == id)
            return &p;
    }
    return nullptr;
}

CORE_EXPORT int CoreStageListInfo::pagesFor(int n) const
{
    return PageStages > 0 && n > 0 ? (n + PageStages - 1) / PageStages : 0;
}

CORE_EXPORT CoreStageListProblem CoreNormalizeStageList(const CoreStageListInfo& info,
                                                        std::vector<CoreStageListEntry>& entries)
{
    while (!entries.empty() && info.isRandom(entries.back()))
        entries.pop_back();
    if (entries.empty())
        return CoreStageListProblem::Empty;
    if (int(entries.size()) > info.MaxEntries || info.stageCount(entries) > info.MaxStages)
        return CoreStageListProblem::TooMany;
    std::set<int> seen;
    for (CoreStageListEntry& entry : entries)
    {
        if (info.isRandom(entry))
        {
            entry.Mode = 0;
            continue;
        }
        const CoreStageListStage* s = info.stage(entry.Stage);
        if (!s)
            return CoreStageListProblem::UnknownStage;
        if (!seen.insert(entry.Stage).second)
            return CoreStageListProblem::Repeated;
        entry.Mode &= uint8_t((s->Hazards ? CoreStageModeHazardsOff : 0) | (s->Movement ? CoreStageModeMovementOff : 0));
    }
    return CoreStageListProblem::None;
}

// Bits, most significant first: 4 bits version, 7 bits count, then 8 bits
// stage id and 2 bits mode per entry, a 16-bit checksum, and zero bits up to
// a whole base32 character. Written in groups of 4 after the prefix.
CORE_EXPORT std::string CoreEncodeStageList(const CoreStageListInfo& info, std::vector<CoreStageListEntry> entries)
{
    if (CoreNormalizeStageList(info, entries) != CoreStageListProblem::None || entries.size() >= (1u << kCountBits))
        return std::string();
    const bool randomIcons = info.stageCount(entries) != int(entries.size());
    Bits bits;
    append_bits(bits, randomIcons ? kCodeVersionRandomIcons : kCodeVersion, kVersionBits);
    append_bits(bits, uint32_t(entries.size()), kCountBits);
    for (const CoreStageListEntry& entry : entries)
    {
        append_bits(bits, entry.Stage, 8);
        append_bits(bits, entry.Mode, 2);
    }
    append_bits(bits, code_crc(info.CodeSalt, bits), kCrcBits);
    while (bits.size() % 5 != 0)
        bits.push_back('0');

    std::string chars;
    for (size_t i = 0; i < bits.size(); i += 5)
        chars.push_back(kCodeAlphabet[read_bits(bits, i, 5)]);
    std::string code = info.CodePrefix;
    for (size_t i = 0; i < chars.size(); i += kGroupLength)
        code += "-" + chars.substr(i, kGroupLength);
    return code;
}

CORE_EXPORT CoreStageListProblem CoreDecodeStageList(const CoreStageListInfo& info, const std::string& code,
                                                     std::vector<CoreStageListEntry>& entries)
{
    entries.clear();
    std::string text;
    for (unsigned char c : code)
    {
        if (c == ' ' || c == '-' || c == '\t' || c == '\r' || c == '\n')
            continue;
        text.push_back(char(std::toupper(c)));
    }
    std::string prefix = info.CodePrefix;
    std::transform(prefix.begin(), prefix.end(), prefix.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    if (!prefix.empty() && text.compare(0, prefix.size(), prefix) == 0)
        text.erase(0, prefix.size());

    Bits bits;
    for (char c : text)
    {
        if (c == 'O')
            c = '0';
        else if (c == 'I' || c == 'L')
            c = '1';
        const char* at = std::strchr(kCodeAlphabet, c);
        if (c == '\0' || at == nullptr)
            return CoreStageListProblem::NotACode;
        append_bits(bits, uint32_t(at - kCodeAlphabet), 5);
    }
    if (bits.size() < size_t(kVersionBits + kCountBits + kEntryBits + kCrcBits))
        return CoreStageListProblem::BadLength;
    const uint32_t version = read_bits(bits, 0, kVersionBits);
    if (version != uint32_t(kCodeVersion) && version != uint32_t(kCodeVersionRandomIcons))
        return CoreStageListProblem::BadVersion;
    const int n = int(read_bits(bits, kVersionBits, kCountBits));
    const size_t end = size_t(kVersionBits + kCountBits) + size_t(n) * kEntryBits;
    if (n < 1 || n > info.MaxEntries || bits.size() < end + kCrcBits)
        return CoreStageListProblem::BadLength;
    // Exactly the padding a code of n stages has, all zero.
    const size_t padded = (end + kCrcBits + 4) / 5 * 5;
    if (bits.size() != padded || bits.find('1', end + kCrcBits) != Bits::npos)
        return CoreStageListProblem::BadLength;
    if (read_bits(bits, end, kCrcBits) != code_crc(info.CodeSalt, bits.substr(0, end)))
        return CoreStageListProblem::BadChecksum;

    for (int i = 0; i < n; i++)
    {
        const size_t at = size_t(kVersionBits + kCountBits) + size_t(i) * kEntryBits;
        entries.push_back({ uint8_t(read_bits(bits, at, 8)), uint8_t(read_bits(bits, at + 8, 2)) });
    }
    const CoreStageListProblem problem = CoreNormalizeStageList(info, entries);
    if (problem != CoreStageListProblem::None)
        entries.clear();
    return problem;
}

std::vector<CoreGameOptionPatch> CoreStageListPatches(const CoreStageListInfo& info, const CoreStageListLayout& layout,
                                                      const std::vector<CoreStageListEntry>& entries)
{
    std::vector<CoreGameOptionPatch> patches;

    // The stage select's icons, page by page: the list's entries in order on
    // each page's first PageStages icons (a Random icon of the list is the
    // Random id), Random on the rest and once the list runs out.
    CoreGameOptionPatch table{ layout.TableOffset, {}, layout.TableExpect };
    size_t next = 0;
    for (size_t slot = 0; slot < layout.TableExpect.size(); slot++)
    {
        const bool stageSlot = int(slot % size_t(info.PageIcons)) < info.PageStages;
        table.Bytes.push_back(stageSlot && next < entries.size() ? entries[next++].Stage : info.RandomStage);
    }
    patches.push_back(std::move(table));

    CoreGameOptionPatch pages{ layout.PagesOffset, std::vector<uint8_t>(layout.PagesExpect.size(), 0), layout.PagesExpect };
    uint32_t count = uint32_t(info.pagesFor(int(entries.size())));
    for (size_t i = pages.Bytes.size(); i-- > 0; count >>= 8)
        pages.Bytes[i] = uint8_t(count & 0xFF);
    patches.push_back(std::move(pages));

    // Every stage keeps the game's own byte unless the list has it.
    CoreGameOptionPatch modes{ layout.ModesOffset, layout.ModesExpect, layout.ModesExpect };
    for (const CoreStageListEntry& entry : entries)
    {
        if (!info.isRandom(entry) && entry.Stage < modes.Bytes.size())
            modes.Bytes[entry.Stage] = entry.Mode;
    }
    patches.push_back(std::move(modes));
    return patches;
}

bool CoreDecodeStageListIcons(const std::vector<char>& rom, const CoreStageListInfo& info,
                              const CoreStageListLayout& layout, std::map<int, CoreStageIcon>& icons,
                              std::string& error)
{
    icons.clear();
    GameFiles files(rom, layout.FileTable, layout.FileCount);
    if (!files.file(layout.IconFile))
    {
        error = "the stage icon file couldn't be read";
        return false;
    }

    std::vector<int> ids;
    for (const CoreStageListStage& s : info.Stages)
        ids.push_back(s.Id);
    ids.push_back(info.RandomStage);
    for (const int id : ids)
    {
        const uint64_t at = id == info.RandomStage ? layout.RandomSprite : uint64_t(layout.Sprites) + uint64_t(id) * 4;
        if (at + 4 > rom.size())
            continue;
        const uint32_t word = be32(rom, size_t(at));
        const uint32_t index = word >> 24;
        uint32_t fileId = layout.IconFile;
        uint32_t offset = word & 0xFFFFFF;
        if (index != 0)
        {
            // The file whose base the icon file's n-th file pointer names.
            uint32_t base = 0;
            if (!files.deref(layout.IconFile, layout.FileBases + 4 * (index - 1), fileId, base))
                continue;
            offset += base;
        }
        CoreStageIcon icon;
        if (decode_sprite(files, fileId, offset, icon))
            icons[id] = std::move(icon);
    }
    if (icons.empty())
    {
        error = "no stage icons could be decoded";
        return false;
    }
    return true;
}
