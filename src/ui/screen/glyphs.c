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
  DAW_SCREEN_GLYPHS *g = calloc(1, sizeof *g);
#ifndef _WIN32
  if (g) {
    g->fc = FcInitLoadConfigAndFonts();
  }
  if (g && !g->fc) {
    free(g);
    return NULL;
  }
#endif
  return g;
}

void daw_screen_glyphs_free(DAW_SCREEN_GLYPHS *g) {
  if (!g) {
    return;
  }
  for (int i = 0; i < g->n_font; i++) {
    free(g->font[i].data);
  }
#ifndef _WIN32
  FcConfigDestroy(g->fc);
#endif
  free(g);
}

/* path's bytes read and parsed as a font: its slot, or -1 */
static int load(DAW_SCREEN_GLYPHS *g, const char *path) {
  for (int i = 0; i < g->n_font; i++) {
    if (!strcmp(g->path[i], path)) {
      return i;
    }
  }
  if (g->n_font == FONTS) {
    return -1;
  }
  FILE *f = fopen(path, "rb");
  if (!f) {
    return -1;
  }
  uint8_t *data = NULL;
  long n = -1;
  if (!fseek(f, 0, SEEK_END) && (n = ftell(f)) > 0 && n < (64L << 20) &&
      !fseek(f, 0, SEEK_SET) && (data = malloc((size_t)n)) &&
      fread(data, 1, (size_t)n, f) != (size_t)n) {
    free(data);
    data = NULL;
  }
  fclose(f);
  FONT *ft = &g->font[g->n_font];
  if (!data || ctui_ttf_load(&ft->ttf, data, (size_t)n) != 0) {
    free(data);
    return -1;
  }
  ft->data = data;
  snprintf(g->path[g->n_font], sizeof g->path[0], "%s", path);
  return g->n_font++;
}

/* a loaded font with cp's glyph (*glyph), else one fontconfig names that
 * ttf.h can read: its slot, or -1 */
static int font_for(DAW_SCREEN_GLYPHS *g, uint32_t cp, uint16_t *glyph) {
  for (int i = 0; i < g->n_font; i++) {
    if ((*glyph = ctui_ttf_glyph(&g->font[i].ttf, cp))) {
      return i;
    }
  }
  for (int i = 0; i < g->n_miss; i++) {
    if (g->miss[i] == cp) {
      return -1;
    }
  }
  int found = -1;
#ifdef _WIN32
  const char *win = getenv("WINDIR");
  for (; g->tried < N_FALLBACK && found < 0; g->tried++) {
    char path[1024];
    snprintf(path, sizeof path, "%s/Fonts/%s", win ? win : "C:/Windows",
             FALLBACK[g->tried]);
    const int k = load(g, path);
    if (k >= 0 && (*glyph = ctui_ttf_glyph(&g->font[k].ttf, cp))) {
      found = k;
    }
  }
#else
  FcPattern *p = FcPatternCreate();
  FcCharSet *cs = FcCharSetCreate();
  FcFontSet *set = NULL;
  if (p && cs && FcCharSetAddChar(cs, cp) &&
      FcPatternAddCharSet(p, FC_CHARSET, cs) &&
      FcConfigSubstitute(g->fc, p, FcMatchPattern)) {
    FcDefaultSubstitute(p);
    FcResult r;
    set = FcFontSort(g->fc, p, FcFalse, NULL, &r);
  }
  for (int i = 0; set && i < set->nfont && found < 0; i++) {
    FcCharSet *has = NULL;
    FcChar8 *file = NULL;
    if (FcPatternGetCharSet(set->fonts[i], FC_CHARSET, 0, &has) !=
            FcResultMatch ||
        !FcCharSetHasChar(has, cp) ||
        FcPatternGetString(set->fonts[i], FC_FILE, 0, &file) != FcResultMatch) {
      continue;
    }
    const int k = load(g, (const char *)file);
    if (k >= 0 && (*glyph = ctui_ttf_glyph(&g->font[k].ttf, cp))) {
      found = k;
    }
  }
  if (set) {
    FcFontSetDestroy(set);
  }
  if (cs) {
    FcCharSetDestroy(cs);
  }
  if (p) {
    FcPatternDestroy(p);
  }
#endif
  if (found < 0 && g->n_miss < MISSES) {
    g->miss[g->n_miss++] = cp;
  }
  return found;
}

int daw_screen_glyph_provide(void *ctx, const CTUI_VK_GLYPH_ASK *a) {
  DAW_SCREEN_GLYPHS *g = ctx;
  if (a->n != 1) {
    return -1; /* an emoji sequence: its first codepoint asked next */
  }
  uint16_t glyph = 0;
  const int k = font_for(g, a->cps[0], &glyph);
  if (k < 0) {
    return -1;
  }
  const CTUI_TTF *f = &g->font[k].ttf;
  /* fitted into the cell: its em shrunk until the font's line and the
   * glyph's advance fit, centred down it */
  const int w = a->cells * a->gw;
  float em = a->em;
  int cw, ch, base;
  ctui_ttf_cell(f, em, &cw, &ch, &base);
  float fit = 1.0f;
  if (ch > a->gh) {
    fit = (float)a->gh / (float)ch;
  }
  if (cw > w && (float)w / (float)cw < fit) {
    fit = (float)w / (float)cw;
  }
  if (fit < 1.0f) {
    em *= fit;
    ctui_ttf_cell(f, em, &cw, &ch, &base);
    base += (a->gh - ch) / 2;
  } else {
    base = a->base;
  }
  return ctui_ttf_draw(f, glyph, em, w, a->gh, base, 0, a->cov) == 0
             ? CTUI_VK_GLYPH_COV
             : -1;
}

#else
typedef int daw_screen_glyphs_none; /* not an empty file */
#endif
