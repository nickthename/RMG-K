#define CORE_INTERNAL
#include "TrainingMeter.hpp"
#include "Replay/Smash64Memory.hpp"
#include "Rom.hpp"
#include "SmashFiles.hpp"

namespace practice
{
std::shared_ptr<const TrainingSprites> trainingSprites(rmgk::replay::smash64::RomVariant variant)
{
    using namespace rmgk::smash64;
    using rmgk::replay::smash64::RomVariant;
    std::filesystem::path path;
    std::vector<char> image;
    if (!CoreGetRomPath(path) || !CoreReadRomImage(path,image)) return {};

    // SC1PTrainingMode references the common character and label atlas.
    // Follow the game's pointers instead of relying on physical texel
    // offsets, which change when Remix repacks its files.
    const bool jp = variant == RomVariant::VanillaJp;
    const uint32_t hud = jp ? 229 : 254;
    GameFiles files(image,jp ? 0x1acaf0 : 0x1ac870,jp ? 2107 : variant == RomVariant::Remix ? 5455 : 2132);
    auto read = [&](uint32_t slot, TrainingSprites::Glyph& glyph) {
        uint32_t file, sprite, bitmaps, entry, buffer, data;
        if (!files.deref(hud,slot,file,sprite)) return false;
        const auto& s = files.file(file)->Data;
        if (sprite+0x44 > s.size() || be16(s,sprite+0x28) != 1 ||
            s[sprite+0x30] != 3 || s[sprite+0x31] != 1 ||
            !files.deref(file,sprite+0x34,bitmaps,entry)) return false;
        const auto& b = files.file(bitmaps)->Data;
        if (entry+16 > b.size() || !files.deref(bitmaps,entry+8,buffer,data)) return false;
        const auto& pixels = files.file(buffer)->Data;
        const int width = be16(b,entry), stride = be16(b,entry+2), rows = be16(b,entry+12);
        if (width <= 0 || width > 64 || stride < width || stride > 64 || stride%8 ||
            rows != 16 || data+rows*stride > pixels.size()) return false;
        glyph.width = width;
        // SP_TEXSHUF exchanges the two words of each odd-row 64-bit group.
        for (int y = 0; y < rows; ++y)
            for (int x = 0; x < width; ++x)
                glyph.pixels.push_back(pixels[data+y*stride+(x ^ ((y&1)*4))]);
        return true;
    };
    auto sprites = std::make_shared<TrainingSprites>();
    if (!read(4,sprites->damage) || !read(12,sprites->combo) || !read(0x20+38*4,sprites->percent))
        return {};
    for (size_t i = 0; i < sprites->digits.size(); ++i)
        if (!read(0x20+i*4,sprites->digits[i]) || sprites->digits[i].width > 10) return {};
    return sprites;
}
}
