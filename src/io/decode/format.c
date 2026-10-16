#include "format.h"

#include <math.h>
#include <string.h>
#include <strings.h>

static int has_ext(const char *path, const char *ext) {
  size_t plen = strlen(path), elen = strlen(ext);
  return plen > elen && strcasecmp(path + plen - elen, ext) == 0;
}

int mus_format_is_recognized(const char *path) {
  const char *base = strrchr(path, '/');
  base = base ? base + 1 : path;
  if (base[0] == '.' && base[1] == '_') {
    return 0; /* macOS's AppleDouble file beside the real one */
  }
  return has_ext(path, ".wav") || has_ext(path, ".flac") || has_ext(path, ".mp3") ||
         has_ext(path, ".aif") || has_ext(path, ".aiff") || has_ext(path, ".aifc") ||
         has_ext(path, ".ogg") || has_ext(path, ".oga") || has_ext(path, ".opus");
}

/* a decimal number at the start of s (blanks before it, a sign, digits,
 * one '.', digits), into *out: 1 if there were digits. By hand rather
 * than strtod(): that reads the locale's decimal point, and a tag's is
 * always '.'. */
static int read_decimal(const char *s, double *out) {
  while (*s == ' ' || *s == '\t') {
    s++;
  }
  double sign = 1.0;
  if (*s == '+' || *s == '-') {
    sign = *s == '-' ? -1.0 : 1.0;
    s++;
  }
  double v = 0.0, scale = 1.0;
  int digits = 0, frac = 0;
  for (; *s; s++) {
    if (*s >= '0' && *s <= '9') {
      if (digits < 15) { /* past that only the noise changes */
        if (frac) {
          scale /= 10.0;
          v += (*s - '0') * scale;
        } else {
          v = v * 10.0 + (*s - '0');
        }
      }
      digits++;
    } else if (*s == '.' && !frac) {
      frac = 1;
    } else {
      break;
    }
  }
  *out = sign * v;
  return digits > 0;
}

int mus_replaygain_tag(MUS_REPLAYGAIN *rg, const char *key, const char *value) {
  static const struct {
    const char *key;
    int bit;
  } keys[] = {
      {"REPLAYGAIN_TRACK_GAIN", MUS_RG_TRACK_GAIN},
      {"REPLAYGAIN_TRACK_PEAK", MUS_RG_TRACK_PEAK},
      {"REPLAYGAIN_ALBUM_GAIN", MUS_RG_ALBUM_GAIN},
      {"REPLAYGAIN_ALBUM_PEAK", MUS_RG_ALBUM_PEAK},
  };
  for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
    if (strcasecmp(key, keys[i].key) != 0) {
      continue;
    }
    double v;
    if (!read_decimal(value, &v)) {
      return 1;
    }
    int gain = keys[i].bit == MUS_RG_TRACK_GAIN || keys[i].bit == MUS_RG_ALBUM_GAIN;
    double lo = gain ? -60.0 : 0.0, hi = gain ? 60.0 : 100.0;
    float f = (float)(v < lo ? lo : (v > hi ? hi : v));
    switch (keys[i].bit) {
    case MUS_RG_TRACK_GAIN:
      rg->track_gain = f;
      break;
    case MUS_RG_TRACK_PEAK:
      rg->track_peak = f;
      break;
    case MUS_RG_ALBUM_GAIN:
      rg->album_gain = f;
      break;
    default:
      rg->album_peak = f;
      break;
    }
    rg->have |= keys[i].bit;
    return 1;
  }
  return 0;
}

static const char *const RG_MODES[MUS_RG_MODE_COUNT] = {"off", "track", "album", "by_order"};

const char *mus_rg_mode_name(MUS_RG_MODE m) {
  return m >= 0 && m < MUS_RG_MODE_COUNT ? RG_MODES[m] : NULL;
}

int mus_rg_mode_parse(const char *name) {
  for (int i = 0; name && i < MUS_RG_MODE_COUNT; i++) {
    if (strcmp(name, RG_MODES[i]) == 0) {
      return i;
    }
  }
  return -1;
}

MUS_REPLAYGAIN mus_replaygain_merge(const MUS_REPLAYGAIN *tags, const MUS_REPLAYGAIN *scan) {
  MUS_REPLAYGAIN m = *tags;
  if (!scan) {
    return m;
  }
  int fill = scan->have & ~tags->have;
  if (fill & MUS_RG_TRACK_GAIN) {
    m.track_gain = scan->track_gain;
  }
  if (fill & MUS_RG_TRACK_PEAK) {
    m.track_peak = scan->track_peak;
  }
  if (fill & MUS_RG_ALBUM_GAIN) {
    m.album_gain = scan->album_gain;
  }
  if (fill & MUS_RG_ALBUM_PEAK) {
    m.album_peak = scan->album_peak;
  }
  m.have |= fill;
  return m;
}

MUS_RG_APPLIED mus_replaygain_applied(const MUS_REPLAYGAIN *rg, const MUS_RG_SETTINGS *s,
                                      int album) {
  MUS_RG_APPLIED a = {.db = 0.0f, .linear = 1.0f, .source = MUS_RG_SRC_NONE};
  if (!s || s->mode == MUS_RG_OFF) {
    return a;
  }
  int have_track = rg && (rg->have & MUS_RG_TRACK_GAIN);
  int have_album = rg && (rg->have & MUS_RG_ALBUM_GAIN);
  float peak = 0.0f;
  if (have_album && (album || !have_track)) {
    a.source = MUS_RG_SRC_ALBUM;
    a.db = rg->album_gain + s->preamp_db;
    peak = (rg->have & MUS_RG_ALBUM_PEAK) ? rg->album_peak : 0.0f;
  } else if (have_track) {
    a.source = MUS_RG_SRC_TRACK;
    a.db = rg->track_gain + s->preamp_db;
    peak = (rg->have & MUS_RG_TRACK_PEAK) ? rg->track_peak : 0.0f;
  } else {
    a.source = MUS_RG_SRC_UNTAGGED;
    a.db = s->preamp_untagged_db;
  }
  a.linear = powf(10.0f, a.db / 20.0f);
  if (s->prevent_clipping && peak > 0.0f && a.linear * peak > 1.0f) {
    a.linear = 1.0f / peak;
    a.db = 20.0f * log10f(a.linear);
  }
  return a;
}
