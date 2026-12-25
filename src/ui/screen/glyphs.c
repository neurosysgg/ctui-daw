#define _POSIX_C_SOURCE 200809L

/* The glyphs our own window's font (JetBrains Mono) lacks -- ♩ ↺ ∿ ★ ❄ ⧉
 * ✎ and the rest a terminal's fallback fonts draw: asked of fontconfig
 * among the system's fonts, drawn by ctui's ttf.h fitted into the window's
 * cell (ctui-host's way, its own provider fontconfig's too). glyf fonts
 * only: ttf.h reads no CFF outlines, so an .otf is passed over for the next
 * font that has the codepoint. Called on the window's frame thread, alone:
 * nothing here is shared with the screen. Built with the window. Windows
 * has no fontconfig: its own fonts that have these, in turn (FALLBACK). */

#include "screen_internal.h"

#ifdef DAW_OWN_WINDOW

#include "vk/ttf.h"

#ifndef _WIN32
#include <fontconfig/fontconfig.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FONTS 8   /* fallback fonts loaded at once */
#define MISSES 64 /* codepoints no font had: not asked again */

typedef struct {
  uint8_t *data;
  CTUI_TTF ttf;
} FONT;

#ifdef _WIN32
/* Windows' fonts under %WINDIR%\\Fonts with the symbols, glyf outlines */
static const char *const FALLBACK[] = {
    "seguisym.ttf", "segoeui.ttf", "arial.ttf", "cambria.ttc", "seguiemj.ttf"};
#define N_FALLBACK (int)(sizeof FALLBACK / sizeof *FALLBACK)
#endif

struct DAW_SCREEN_GLYPHS {
#ifdef _WIN32
  int tried; /* FALLBACK's fonts loaded or found unreadable */
#else
  FcConfig *fc;
#endif
  FONT font[FONTS];
  int n_font;
  char path[FONTS][1024];
  uint32_t miss[MISSES];
  int n_miss;
};

DAW_SCREEN_GLYPHS *daw_screen_glyphs_new(void) {
  DAW_SCREEN_GLYPHS *glyphs = calloc(1, sizeof *glyphs);
#ifndef _WIN32
  if (glyphs) {
    glyphs->fc = FcInitLoadConfigAndFonts();
  }

  if (glyphs && !glyphs->fc) {
    free(glyphs);
    return NULL;
  }
#endif
  return glyphs;
}

void daw_screen_glyphs_free(DAW_SCREEN_GLYPHS *glyphs) {
  if (!glyphs) {
    return;
  }

  for (int i = 0; i < glyphs->n_font; i++) {
    free(glyphs->font[i].data);
  }
#ifndef _WIN32
  FcConfigDestroy(glyphs->fc);
#endif
  free(glyphs);
}

/* path's bytes read and parsed as a font: its slot, or -1 */
static int load(DAW_SCREEN_GLYPHS *glyphs, const char *path) {
  for (int i = 0; i < glyphs->n_font; i++) {
    if (!strcmp(glyphs->path[i], path)) {
      return i;
    }
  }

  if (glyphs->n_font == FONTS) {
    return -1;
  }

  FILE *file = fopen(path, "rb");
  if (!file) {
    return -1;
  }

  uint8_t *data = NULL;
  long count = -1;

  if (!fseek(file, 0, SEEK_END) && (count = ftell(file)) > 0 &&
      count < (64L << 20) && !fseek(file, 0, SEEK_SET) &&
      (data = malloc((size_t)count)) &&
      fread(data, 1, (size_t)count, file) != (size_t)count) {
    free(data);
    data = NULL;
  }

  fclose(file);
  FONT *font = &glyphs->font[glyphs->n_font];

  if (!data || ctui_ttf_load(&font->ttf, data, (size_t)count) != 0) {
    free(data);
    return -1;
  }

  font->data = data;
  snprintf(glyphs->path[glyphs->n_font], sizeof glyphs->path[0], "%s", path);
  return glyphs->n_font++;
}

/* a loaded font with `codepoint`'s glyph (*glyph), else one fontconfig names
 * that ttf.h can read: its slot, or -1 */
static int font_for(DAW_SCREEN_GLYPHS *glyphs, uint32_t codepoint,
                    uint16_t *glyph) {
  for (int i = 0; i < glyphs->n_font; i++) {
    if ((*glyph = ctui_ttf_glyph(&glyphs->font[i].ttf, codepoint))) {
      return i;
    }
  }

  for (int i = 0; i < glyphs->n_miss; i++) {
    if (glyphs->miss[i] == codepoint) {
      return -1;
    }
  }

  int found = -1;
#ifdef _WIN32
  const char *win = getenv("WINDIR");

  for (; glyphs->tried < N_FALLBACK && found < 0; glyphs->tried++) {
    char path[1024];
    snprintf(path, sizeof path, "%s/Fonts/%s", win ? win : "C:/Windows",
             FALLBACK[glyphs->tried]);
    const int k = load(glyphs, path);

    if (k >= 0 && (*glyph = ctui_ttf_glyph(&glyphs->font[k].ttf, codepoint))) {
      found = k;
    }
  }
#else
  FcPattern *pattern = FcPatternCreate();
  FcCharSet *cs = FcCharSetCreate();
  FcFontSet *set = NULL;

  if (pattern && cs && FcCharSetAddChar(cs, codepoint) &&
      FcPatternAddCharSet(pattern, FC_CHARSET, cs) &&
      FcConfigSubstitute(glyphs->fc, pattern, FcMatchPattern)) {
    FcDefaultSubstitute(pattern);
    FcResult result;
    set = FcFontSort(glyphs->fc, pattern, FcFalse, NULL, &result);
  }

  for (int i = 0; set && i < set->nfont && found < 0; i++) {
    FcCharSet *has = NULL;
    FcChar8 *file = NULL;

    if (FcPatternGetCharSet(set->fonts[i], FC_CHARSET, 0, &has) !=
            FcResultMatch ||
        !FcCharSetHasChar(has, codepoint) ||
        FcPatternGetString(set->fonts[i], FC_FILE, 0, &file) != FcResultMatch) {
      continue;
    }

    const int idx = load(glyphs, (const char *)file);
    if (idx >= 0 &&
        (*glyph = ctui_ttf_glyph(&glyphs->font[idx].ttf, codepoint))) {
      found = idx;
    }
  }

  if (set) {
    FcFontSetDestroy(set);
  }

  if (cs) {
    FcCharSetDestroy(cs);
  }

  if (pattern) {
    FcPatternDestroy(pattern);
  }
#endif
  if (found < 0 && glyphs->n_miss < MISSES) {
    glyphs->miss[glyphs->n_miss++] = codepoint;
  }

  return found;
}

int daw_screen_glyph_provide(void *ctx, const CTUI_VK_GLYPH_ASK *vk_glyph_ask) {
  DAW_SCREEN_GLYPHS *glyphs = ctx;
  if (vk_glyph_ask->n != 1) {
    return -1; /* an emoji sequence: its first codepoint asked next */
  }

  uint16_t glyph = 0;
  const int idx = font_for(glyphs, vk_glyph_ask->cps[0], &glyph);

  if (idx < 0) {
    return -1;
  }

  const CTUI_TTF *ttf = &glyphs->font[idx].ttf;
  /* fitted into the cell: its em shrunk until the font's line and the
   * glyph's advance fit, centred down it */
  const int w = vk_glyph_ask->cells * vk_glyph_ask->gw;
  float em = vk_glyph_ask->em;
  int cell_w;
  int ch;
  int base;
  ctui_ttf_cell(ttf, em, &cell_w, &ch, &base);

  float fit = 1.0f;
  if (ch > vk_glyph_ask->gh) {
    fit = (float)vk_glyph_ask->gh / (float)ch;
  }

  if (cell_w > w && (float)w / (float)cell_w < fit) {
    fit = (float)w / (float)cell_w;
  }

  if (fit < 1.0f) {
    em *= fit;
    ctui_ttf_cell(ttf, em, &cell_w, &ch, &base);
    base += (vk_glyph_ask->gh - ch) / 2;
  }

  else {
    base = vk_glyph_ask->base;
  }

  return ctui_ttf_draw(ttf, glyph, em, w, vk_glyph_ask->gh, base, 0,
                       vk_glyph_ask->cov) == 0
             ? CTUI_VK_GLYPH_COV
             : -1;
}

#else
typedef int daw_screen_glyphs_none; /* not an empty file */
#endif
