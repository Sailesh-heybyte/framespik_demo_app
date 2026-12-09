#include "pending/panel_api.h"

#if defined(__GNUC__) || defined(__clang__)
#define FPK_EDIT_WEAK __attribute__((weak))
#else
#define FPK_EDIT_WEAK
#endif

namespace fpk::edit {

FPK_EDIT_WEAK const std::vector<std::pair<std::string, int>> &profileBias(const std::string &base) {
    using Row = std::vector<std::pair<std::string, int>>;
    static const Row empty;
    // panel.py:19. standard and adobe-standard are the same offsets, same key order.
    static const Row standard{{"contrast", -12}, {"saturation", -10}, {"clarity", -6}};
    static const Row neutral{{"contrast", -22}, {"saturation", -20}, {"clarity", -14}};
    static const Row portrait{
        {"warmth", 10}, {"contrast", -10}, {"clarity", -16}, {"highlights", -10}, {"shadows", 8}};
    static const Row vivid{{"vibrance", 36}, {"contrast", 16}, {"saturation", 14}};
    static const Row landscape{{"vibrance", 22}, {"clarity", 18}, {"saturation", 12}, {"dehaze", 12}};
    if (base == "standard" || base == "adobe-standard") return standard;
    if (base == "neutral") return neutral;
    if (base == "portrait") return portrait;
    if (base == "vivid") return vivid;
    if (base == "landscape") return landscape;
    // color, adobe-color, embedded, and any other base: {}.
    return empty;
}

}  // namespace fpk::edit
