// From the repo root: c++ -std=c++17 -O2 -ISource Source/RMG-Input/tests/UsbStickRangeTest.cpp -o /tmp/usb-range && /tmp/usb-range
#include <RMG-Input/UsbStickRange.hpp>
#include <cassert>
#include <map>

// Exercise key precedence and profile round trips without starting Qt or SDL.
static std::map<std::string, std::map<SettingsID, int>> profiles;

bool CoreSettingsKeyExists(std::string section, std::string key)
{
    assert(key == "AxisRange" || key == "Range");
    return profiles[section].count(key == "AxisRange" ? SettingsID::Input_AxisRange : SettingsID::Input_Range);
}

int CoreSettingsGetIntValue(SettingsID id, std::string section)
{
    return profiles.at(section).at(id);
}

bool CoreSettingsSetValue(SettingsID id, std::string section, int value)
{
    profiles[section][id] = value;
    return true;
}

int main()
{
    const auto fresh = LoadUsbStickRange("new");
    assert(!fresh.legacyPercent && fresh.axisMax == 83);

    CoreSettingsSetValue(SettingsID::Input_Range, "old", 66);
    const auto old = LoadUsbStickRange("old");
    assert(old.axisMax == 83 && old.percent() == 66);
    SaveUsbStickRange("old", old);
    assert(!CoreSettingsKeyExists("old", "AxisRange"));
    SaveUsbStickRange("copy", old);
    const double x = 23000 / 32767.0;
    assert(ScaleUsbStickAxis(x, 0.09, LoadUsbStickRange("copy")) == 56);
    assert(ScaleUsbStickAxis(-x, 0.09, old) == -56);

    // Editing the range explicitly switches to axis units, even with Range still present.
    SaveUsbStickRange("copy", {83});
    assert(ScaleUsbStickAxis(x, 0.09, LoadUsbStickRange("copy")) == 55);
    SaveUsbStickRange("copy", old);
    assert(LoadUsbStickRange("copy").legacyPercent == 66);

    for (int axis = 0; axis <= 127; ++axis)
    {
        SaveUsbStickRange("new", {axis});
        const auto range = LoadUsbStickRange("new");
        assert(!range.legacyPercent && range.axisMax == axis);
        assert(ScaleUsbStickAxis(1.0, 0.09, range) == axis);
        assert(ScaleUsbStickAxis(-1.0, 0.09, range) == -axis);
        assert(ScaleUsbStickAxis(x, 0.09, range) == static_cast<int>((x - 0.09) / (1.0 - 0.09) * axis));
    }

    for (int percent = 0; percent <= 100; ++percent)
    {
        CoreSettingsSetValue(SettingsID::Input_Range, "old", percent);
        const auto range = LoadUsbStickRange("old");
        const double maximum = 127.0 * (percent / 100.0);
        for (double deadzone : {0.0, 0.05, 0.09, 0.50, 1.0})
        {
            for (int raw = 0; raw <= 32767; ++raw)
            {
                const double input = raw / 32767.0;
                const int expected = input <= deadzone ? 0 : static_cast<int>(std::min(
                    (input - deadzone) * (1.0 / (1.0 - deadzone)) * maximum, maximum));
                assert(ScaleUsbStickAxis(input, deadzone, range) == expected);
                assert(ScaleUsbStickAxis(-input, deadzone, range) == -expected);
            }
        }
    }
}
