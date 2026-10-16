#ifndef MUS_PLAYER_FORMAT_H
#define MUS_PLAYER_FORMAT_H

/* shared between every decoder/output/sink stage. Internal representation
 * between all stages is always interleaved float32, regardless of the
 * source file's on-disk bit depth -- ports examples_apps/player's
 * CTUI_AUDIO_FORMAT/CTUI_TRACK_INFO verbatim under the MUS_ prefix (see
 * DESIGN.md's "Resolved"). */
typedef struct MUS_AUDIO_FORMAT {
  int sample_rate;
  int channels;
} MUS_AUDIO_FORMAT;

/* common Vorbis-comment/ID3-equivalent tag set. Fixed-size/POD like
 * title -- MUS_PLAYER_STATUS (this struct embedded) is memcpy'd whole
 * through the snapshot seqlock every GUI tick, so every field needs a
 * self-contained lifetime, no pointers. Every MUS_DECODER::open() must
 * set all of these explicitly (empty string / 0 = unknown), even if it
 * never populates them (see wav.c) -- the caller's TRACK struct persists
 * across tracks, so a stale value from a previous track would otherwise
 * leak through. */
/* ReplayGain from a file's tags (REPLAYGAIN_TRACK_GAIN "-6.50 dB", ...):
 * gains in dB, peaks linear; `have` says which were there. Read here,
 * applied later (the overhaul's m6). */
enum {
  MUS_RG_TRACK_GAIN = 1,
  MUS_RG_TRACK_PEAK = 2,
  MUS_RG_ALBUM_GAIN = 4,
  MUS_RG_ALBUM_PEAK = 8,
};

typedef struct MUS_REPLAYGAIN {
  float track_gain, track_peak;
  float album_gain, album_peak;
  int have; /* MUS_RG_* */
} MUS_REPLAYGAIN;

/* one tag: if key (any case) is one of the four REPLAYGAIN_* keys and
 * value reads as a number ("-6.50 dB", "+0.3dB", "0.988"; not the
 * locale's, a '.' always), sets that field and its `have` bit. Returns 1
 * if the key was a ReplayGain one (value read or not), 0 otherwise.
 * Gains are kept within +-60 dB, peaks within 0..100. */
int mus_replaygain_tag(MUS_REPLAYGAIN *rg, const char *key, const char *value);

/* a file's tags with what a scan found (scan NULL: none) filling in the
 * values the tags lack, field by field: the tags always win (the
 * overhaul's m6 part 5b; the scanner's results never go into the file) */
MUS_REPLAYGAIN mus_replaygain_merge(const MUS_REPLAYGAIN *tags, const MUS_REPLAYGAIN *scan);

/* how ReplayGain is applied (the config's "replaygain"). OFF is 0, so a
 * zeroed player applies none. BY_ORDER is foobar2000's "by playback
 * order": the album's gain, the track's under shuffle-tracks and random
 * (an album's quiet intro stays quiet; a shuffle comes out even). */
typedef enum {
  MUS_RG_OFF,
  MUS_RG_TRACK,
  MUS_RG_ALBUM,
  MUS_RG_BY_ORDER,
  MUS_RG_MODE_COUNT,
} MUS_RG_MODE;

/* "off", "track", "album", "by_order"; NULL past the end */
const char *mus_rg_mode_name(MUS_RG_MODE m);
/* the name -> the mode; -1 for anything else */
int mus_rg_mode_parse(const char *name);

typedef struct MUS_RG_SETTINGS {
  MUS_RG_MODE mode;
  float preamp_db;          /* added to a tagged track's gain */
  float preamp_untagged_db; /* a track with none: this alone */
  int prevent_clipping;     /* the gain kept to 1 / the peak (when known) */
} MUS_RG_SETTINGS;

/* where the gain applied came from */
typedef enum {
  MUS_RG_SRC_NONE,     /* off: nothing applied */
  MUS_RG_SRC_TRACK,    /* the track's gain */
  MUS_RG_SRC_ALBUM,    /* the album's */
  MUS_RG_SRC_UNTAGGED, /* no gain known: preamp_untagged_db */
} MUS_RG_SOURCE;

typedef struct MUS_RG_APPLIED {
  float db;     /* what's applied, the clipping cap included */
  float linear; /* the same as a factor: 10^(db / 20) */
  MUS_RG_SOURCE source;
} MUS_RG_APPLIED;

/* the gain for a track with rg, under s; album = the album's wanted (the
 * mode resolved: player.c knows the order). The wanted one missing, the
 * other is used; neither, the untagged preamp. The clipping cap uses the
 * peak that goes with the gain used, and only when the tags give it. */
MUS_RG_APPLIED mus_replaygain_applied(const MUS_REPLAYGAIN *rg, const MUS_RG_SETTINGS *s,
                                      int album);

typedef struct MUS_TRACK_INFO {
  char title[128];
  char artist[128];
  char album[128];
  char album_artist[128];
  char genre[64];
  char date[32]; /* verbatim tag value, e.g. "2019" or "2019-03-14" --
                  * Vorbis DATE/YEAR isn't reliably just a year, so this
                  * stays a string rather than an int */
  int track_number; /* 0 = unknown/unset */
  int disc_number;  /* 0 = unknown/unset */
  int bitrate;
  double duration_sec;
  char sample_format[32]; /* e.g. "16-bit PCM" */
  char codec[16];         /* "PCM", "FLAC", "MP3" */
  MUS_REPLAYGAIN rg;
  /* ctui-daw: a sampler's chunk (WAV's "smpl"): the note that plays it
   * unpitched and its first loop, in frames [loop_start, loop_end);
   * has_root / has_loop 0 when the file says nothing */
  int has_root, root_note, fine_cents;
  int has_loop;
  unsigned long loop_start, loop_end;
} MUS_TRACK_INFO;

/* true iff `path`'s extension is one player-core actually knows how to
 * decode (".wav" / ".flac" / ".mp3" / ".aif" / ".aiff" / ".aifc", or a
 * loaded decoder plugin's -- plugins.h; case-insensitive), and it isn't macOS's "._name" AppleDouble file
 * (resource fork junk beside the real one, 234 of them in one library).
 * The one place "recognized audio file" is defined: shared by the
 * library browser's file filter and the playlist's recursive library_dir
 * scan (see gui/main.c/player/playlist.c) so the two never drift out of
 * sync as formats are added. Picking the decoder for a path already known
 * playable is decoders/any.c's mus_decoder_for(). */
int mus_format_is_recognized(const char *path);

#endif
