#include "GuiIcons.h"

#include <string.h>

namespace offband {
namespace gui {

const IconBitmap* iconBitmap(IconId id, IconSize size, IconStyle style) {
  if (id >= IconCount || size >= IconSizeCount || style >= IconStyleCount) return nullptr;
  return &kIconBitmaps[id][style][size];
}

const char* iconGlyph(IconId id) {
  return id < IconCount ? kIconGlyphUtf8[id] : nullptr;
}

IconId iconForGlyph(const char* utf8) {
  if (!utf8) return IconNone;
  static const char kVs16[] = "\xEF\xB8\x8F";   // U+FE0F
  for (uint8_t i = 0; i < IconCount; i++) {
    const char* g = kIconGlyphUtf8[i];
    size_t n = strlen(g);
    if (strncmp(utf8, g, n) != 0) continue;
    const char* rest = utf8 + n;
    if (*rest == '\0' || strcmp(rest, kVs16) == 0) return IconId(i);
  }
  return IconNone;
}

}  // namespace gui
}  // namespace offband
