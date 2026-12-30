#define CORE_INTERNAL
#include "ComboMeter.hpp"
#include "Rom.hpp"
#include "SmashFiles.hpp"

namespace practice
{
std::shared_ptr<const ComboSprites> comboSprites(int player)
{
    using namespace rmgk::smash64;
    std::filesystem::path path;
    std::vector<char> image;
    if (player < 0 || player >= 4 || !CoreGetRomPath(path) || !CoreReadRomImage(path,image)) return {};

    // Smash Remix 2.0.1, File.VS_COMBO_METER_TEXTURES. The four sets
    // follow the attacking port's color. Nothing is written to disk.
    GameFiles files(image,0x1ac870,5455);
    constexpr uint32_t atlas = 0x9a6;
    const auto* file = files.file(atlas);
    if (!file) return {};
    const auto& data = file->Data;
    auto read = [&](uint32_t bitmap, auto& tile) {
        const auto width = tile.size()/16;
        uint32_t buffer, offset;
        if (bitmap+16 > data.size() || be16(data,bitmap) != width ||
            be16(data,bitmap+2) != width || be16(data,bitmap+12) != 16 ||
            !files.deref(atlas,bitmap+8,buffer,offset) || buffer != atlas ||
            offset + tile.size()*2 > data.size()) return false;
        for (size_t i = 0; i < tile.size(); ++i)
        {
            // SP_TEXSHUF swaps the words within each 64-bit group on odd rows.
            const auto at = i ^ ((i/width & 1)*2);
            tile[i] = be16(data,offset+at*2);
        }
        return true;
    };
    auto hud = std::make_shared<ComboSprites>();
    if (!read(0x808+player*0x860,hud->label)) return {};
    for (size_t i = 0; i < hud->numbers.size(); ++i)
        if (!read(0x2be8+player*0x17c0+i*0x260,hud->numbers[i])) return {};
    return hud;
}
}
