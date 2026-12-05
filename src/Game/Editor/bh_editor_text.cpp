#include "bh_original_editor.h"
#include "../../SDL/bh_sdl_text.h"
#include "../../SDL/bh_sdl_diagnostics.h"
#include <array>
#include <cstring>

namespace
{
#include "bh_editor_font_atlas.inc"

constexpr unsigned digit(char ch)
{
    return ch >= 'A' && ch <= 'Z' ? ch - 'A'
         : ch >= 'a' && ch <= 'z' ? ch - 'a' + 26
         : ch >= '0' && ch <= '9' ? ch - '0' + 52
         : ch == '+' ? 62 : 63;
}

template <size_t N> constexpr auto decode(const char (&encoded)[N])
{
    static_assert((N - 1) % 4 == 0);
    std::array<unsigned char, (N - 1) / 4 * 3> bytes{};
    unsigned bits = 0, pending = 0;
    size_t out = 0;
    for (size_t i = 0; i < N - 1 && encoded[i] != '='; ++i)
    {
        bits = (bits << 6) | digit(encoded[i]);
        pending += 6;
        if (pending >= 8)
        {
            pending -= 8;
            bytes[out++] = (unsigned char)(bits >> pending);
        }
    }
    return bytes;
}

constexpr auto main_bytes = decode(editor_main_font_base64);
constexpr auto catalog_bytes = decode(editor_catalog_font_base64);
constexpr auto annotation_bytes = decode(editor_annotation_font_base64);

template <size_t N, size_t B> BHOverlayFont read(const char (&encoded)[N], const std::array<unsigned char, B> &bytes)
{
    BHOverlayFont font{};
    size_t padding = (encoded[N - 2] == '=') + (encoded[N - 3] == '=');
    bh_overlay_font_read(&font, bytes.data(), bytes.size() - padding);
    return font;
}

const BHOverlayFont &font(bool catalog, bool annotation = false)
{
    static const BHOverlayFont main_font = read(editor_main_font_base64, main_bytes);
    static const BHOverlayFont catalog_font = read(editor_catalog_font_base64, catalog_bytes);
    static const BHOverlayFont annotation_font = read(editor_annotation_font_base64, annotation_bytes);
    return annotation ? annotation_font : catalog ? catalog_font : main_font;
}

bool catalog_text;
} // namespace

extern "C" void bh_original_editor_text_catalog(int enabled)
{
    catalog_text = enabled != 0;
}

namespace bh_sdl_text
{
bool prepare()
{
    if (font(false).mask && font(true).mask && font(true, true).mask)
        return true;
    bh_sdl_diagnostics::set_message("Invalid embedded editor font atlas");
    return false;
}

bool rasterize(BHOverlayCanvas &canvas, int x, int y, const char *text, unsigned long rgb)
{
    /* Classification captions use a smaller size to fit the 96-pixel cells. */
    bool annotation = catalog_text && text && (!std::strncmp(text, "Room - ", 7) || !std::strcmp(text, "Prop"));
    const auto &atlas = font(catalog_text, annotation);
    return bh_overlay_text(&canvas, &atlas, x + 1, y + 1, text, 0) &&
           bh_overlay_text(&canvas, &atlas, x, y, text, rgb);
}
} // namespace bh_sdl_text
