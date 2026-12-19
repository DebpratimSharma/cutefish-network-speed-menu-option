// Build-time tool. Rasterize just the characters the meter can display.
#include <ft2build.h>
#include FT_FREETYPE_H
#include <stdio.h>

int main(int argc, char **argv)
{
    FT_Library lib;
    FT_Face face;
    if (argc != 2 || FT_Init_FreeType(&lib) ||
        FT_New_Face(lib, argv[1], 0, &face) || FT_Set_Pixel_Sizes(face, 0, 24)) {
        fputs("Cannot load the menu font. Install fonts-inter.\n", stderr);
        return 1;
    }
    // Two ASCII placeholders let the renderer use byte strings for both arrows.
    const char chars[] = "0123456789. MBKs/-^vAutoraQiFled";
    puts("static const unsigned char masks[] = {");
    unsigned offsets[sizeof chars], offset = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; chars[i]; ++i) {
            int c = chars[i], code = c == '^' ? 0x2191 : c == 'v' ? 0x2193 : c;
            if (!FT_Get_Char_Index(face, code) ||
                FT_Load_Char(face, code, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT))
                return 1;
            FT_GlyphSlot g = face->glyph;
            FT_Bitmap b = g->bitmap;
            if (!pass) {
                offsets[i] = offset;
                for (unsigned y = 0; y < b.rows; ++y)
                    for (unsigned x = 0; x < b.width; ++x) {
                        printf("%u,", b.buffer[y*b.pitch + x]);
                        ++offset;
                    }
                puts("");
            } else {
                printf("['%c']={%u,%u,%u,%d,%d,%ld},\n", c, offsets[i],
                       b.width, b.rows, g->bitmap_left, g->bitmap_top,
                       (long)(g->advance.x >> 6));
            }
        }
        puts(pass ? "};" : "};\nstatic const struct glyph glyphs[128] = {");
    }
    FT_Done_Face(face);
    FT_Done_FreeType(lib);
    return ferror(stdout) != 0;
}
