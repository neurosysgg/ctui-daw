#ifndef DAW_UI_TEMPLATES_H
#define DAW_UI_TEMPLATES_H

#include <stddef.h>

/* Templates (notes/settings.md st5): a project saved as a template is a
 * project's folder in $XDG_DATA_HOME/ctui-daw/templates/ (~/.local/share/
 * ...), named by the folder -- File > Save as template... writes one, the
 * start screen lists them, and a new project starts from one: it's opened
 * untitled (its first save asks where, its samples copied there). */

#define DAW_TEMPLATES 64

typedef struct {
  char name[256];
  char path[4096];
} DAW_TEMPLATE;

/* the templates' folder (made or not): 1, 0 with no home */
int daw_templates_dir(char *out, size_t cap);
/* the folders there holding a project, by name (case aside): their count,
 * at most cap */
int daw_templates_list(DAW_TEMPLATE *out, int cap);
/* whether name will do as a template's: not empty, no '/', not starting
 * with '.', at most 200 bytes */
int daw_templates_name_ok(const char *name);

#endif
