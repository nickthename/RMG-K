#ifndef USB_STICK_RANGE_HPP
#define USB_STICK_RANGE_HPP

#include <RMG-Core/Settings.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

inline constexpr int USB_STICK_RANGE_MAX = 127;
inline constexpr int USB_STICK_REAL_N64_RANGE = 83;

inline int GetUsbStickRangePercent(int range)
{
    return static_cast<int>(std::lround(range * 100.0 / USB_STICK_RANGE_MAX));
}

// The slider shows a whole axis value. For a v0.9.16 profile the response
// between centre and full tilt also depends on the original percentage.
struct UsbStickRange
{
    int axisMax = USB_STICK_REAL_N64_RANGE;
    std::optional<int> legacyPercent = std::nullopt;

    int percent() const
    {
        return legacyPercent.value_or(GetUsbStickRangePercent(axisMax));
    }
};

// The config API can't remove one key. When copying a legacy profile over
// a section with AxisRange, mark that key unused so Range still applies.
inline constexpr int USB_STICK_USE_PERCENT = -1;

inline UsbStickRange LoadUsbStickRange(const std::string& section)
{
    if (CoreSettingsKeyExists(section, "AxisRange"))
    {
        const int axis = CoreSettingsGetIntValue(SettingsID::Input_AxisRange, section);
        if (axis != USB_STICK_USE_PERCENT || !CoreSettingsKeyExists(section, "Range"))
        {
            return {std::clamp(axis, 0, USB_STICK_RANGE_MAX)};
        }
    }
    if (CoreSettingsKeyExists(section, "Range"))
    {
        const int percent = std::clamp(CoreSettingsGetIntValue(SettingsID::Input_Range, section), 0, 100);
        return {percent * USB_STICK_RANGE_MAX / 100, percent};
    }
    return {};
}

inline void SaveUsbStickRange(const std::string& section, UsbStickRange range)
{
    if (range.legacyPercent)
    {
        CoreSettingsSetValue(SettingsID::Input_Range, section, *range.legacyPercent);
        if (CoreSettingsKeyExists(section, "AxisRange"))
        {
            CoreSettingsSetValue(SettingsID::Input_AxisRange, section, USB_STICK_USE_PERCENT);
        }
        return;
    }
    CoreSettingsSetValue(SettingsID::Input_AxisRange, section, range.axisMax);
}

inline int ScaleUsbStickAxis(double input, double deadzone, UsbStickRange range)
{
    const double magnitude = std::min(std::abs(input), 1.0);
    if (magnitude <= deadzone)
    {
        return 0;
    }
    if (range.legacyPercent)
    {
        // Keep v0.9.16's operation order and truncate only the final output.
        // In particular 66% scales by 83.82 even though full tilt sends 83.
        const double maximum = USB_STICK_RANGE_MAX * (*range.legacyPercent / 100.0);
        const double scaled = (magnitude - deadzone) * (1.0 / (1.0 - deadzone)) * maximum;
        const int output = static_cast<int>(std::min(scaled, maximum));
        return input < 0 ? -output : output;
    }
    const double travel = (magnitude - deadzone) / (1.0 - deadzone);
    const int output = static_cast<int>(travel * range.axisMax);
    return input < 0 ? -output : output;
}

#endif // USB_STICK_RANGE_HPP
