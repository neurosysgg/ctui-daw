#ifndef DAW_FOLDER_H
#define DAW_FOLDER_H

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* A folder of samples into keymaps by its files' names (d2e; decided:
 * SFZ and folders). A name is read as tokens -- "v3" / "vel3" /
 * "#3" a velocity layer, "rr2" a round robin's turn, "C4" / "F#2" a note
 * (SFZ's spelling: C4 = 60), a last number ("Close Grand 10", "Bass (3)")
 * an index -- and what's left is the sound's name. Layers also come as
 * zero-padded numbers ("crash1 03"), a number before a dynamic's word
 * ("hatclosed 10 soft"), or the word alone ("subtle", "soft", "medium",
 * "hard", pp..ff).
 *
 * One sound (or every file named by a note): an INSTRUMENT, one keymap
 * across the keys. Its roots: the files' smpl chunks (unless all say the
 * same of several: a writer's default), else YIN (c-µdsp) on each
 * sample, the names keeping it honest -- a named note's pitch class is
 * certain (YIN picks the octave convention), numbered files step by
 * the median of YIN's steps (an octave slip of YIN's, a piano's
 * inharmonic bass, goes to the octave that step expects), a file it
 * can't read goes between its neighbours. Each root covers the keys halfway to
 * its neighbours, the layers split the velocities evenly, the turns are round
 * robins.
 *
 * Several sounds: a KIT, a keymap per sound (its layers and turns, one-
 * shots at C3 = 60, every key) on the note General MIDI gives it by name
 * (kick 36, snare 38, closed hat 42, ...; the rest from 36 up), for a
 * drum rack's pads. */

typedef struct {
  char sound[128];
  int layer; /* -1 none */
  int rr;    /* -1 none */
  int note;  /* named, -1 none */
  int index; /* the last number, -1 none */
} DAW_FOLDER_NAME;

/* a file's name (no folder; its extension dropped) read into tokens */
void daw_folder_name(const char *file, DAW_FOLDER_NAME *out);

/* the General MIDI drum note for a sound's name, used[] marking taken
 * notes (and marked by the call); 36 up when the name says nothing */
int daw_folder_gm_note(const char *sound, unsigned char used[128]);

typedef enum { DAW_FOLDER_INSTRUMENT, DAW_FOLDER_KIT } DAW_FOLDER_KIND;

typedef struct {
  DAW_KEYMAP *map;
  int note;
} DAW_FOLDER_PAD;

typedef struct {
  DAW_FOLDER_KIND kind;
  DAW_KEYMAP *map;      /* an instrument's */
  DAW_FOLDER_PAD *pads; /* a kit's (malloc'd: daw_folder_free) */
  size_t n_pads;
  size_t files, missing; /* audio files seen, not read */
  int roots_from;        /* an instrument's: 's' smpl, 'y' YIN, 'n' names */
} DAW_FOLDER;

/* dir's audio files (not its subfolders) into keymaps of p's, samples
 * read up to head frames each (0: whole). 0 with the reason in err. */
int daw_folder_load(DAW_PROJECT *project, const char *dir, uint64_t head,
                    DAW_FOLDER *out, char *err, size_t errlen);
void daw_folder_free(DAW_FOLDER *folder);

/* one file as a keymap of p's (named after it): every key, its root the
 * smpl chunk's, else YIN's, else C3; one_shot for a drum pad (rooted on
 * C3, plays to its end). NULL with the reason in err. */
DAW_KEYMAP *daw_folder_single(DAW_PROJECT *project, const char *path,
                              uint64_t head, int one_shot, char *err,
                              size_t errlen);

/* a keymap played: a daw.sampler on it at the end of `chain`, its
 * envelope the one the keymap asks for (SFZ's ampeg_*); NULL out of
 * memory */
DAW_DEVICE *daw_sampler_add(DAW_CHAIN *chain, const DAW_KEYMAP *keymap);

/* what `folder` loaded, at the end of `chain`: an instrument's sampler, or a
 * kit's drum rack -- a pad per sound on its note, a sampler in each, the
 * hats (42, 44, 46) one choke group; NULL out of memory */
DAW_DEVICE *daw_folder_add_device(DAW_CHAIN *chain, const DAW_FOLDER *folder);

#endif
