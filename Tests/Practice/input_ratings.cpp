// Pipe controller_samples.py's anonymous input segments through the
// production stick/button checks. Timing windows still require the ROM.
#include "RMG/Utilities/KailleraExport/ComboDifficulty.hpp"
#include <array>
#include <iostream>

int main()
{
    using namespace KailleraExport::Combo;
    std::array<int,4> ratings{};
    int length;
    while (std::cin >> length)
    {
        if (length < 1 || length > 360000) return 1;
        Line line;
        line.inputs.resize(length);
        for (auto& pad : line.inputs)
            if (!(std::cin >> pad.player)) return 1;
        ++ratings[static_cast<int>(controls(line).level())];
    }
    std::cout << "Stick and button checks alone flagged " << ratings[3] << " of "
              << ratings[0]+ratings[1]+ratings[2]+ratings[3] << " strings as TAS.\n";
    return std::cin.eof() ? 0 : 1;
}
