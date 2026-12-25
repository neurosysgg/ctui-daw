/* winsend: input to the focused window under wine, in order, through
 * SendInput (wine's own input queue: no X tool needed) -- what
 * tools/win-screen.sh drives ctui-daw.exe with. Args:
 *   vk:HEX           a key's press and release (a virtual-key code)
 *   mod:HEX+vk:HEX   one key held around another (ctrl 11, shift 10, alt 12)
 *   text:abc         chars, by the keys that type them (VkKeyScan)
 *   click:X,Y        a left click at the screen's pixel
 *   wait:MS
 * Cross-built by win-screen.sh (clang --target=x86_64-w64-mingw32). */
#define WIN32_LEAN_AND_MEAN
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static void key(WORD vk, int up) {
  INPUT in = {.type = INPUT_KEYBOARD};
  in.ki.wVk = vk;
  in.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
  in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
  SendInput(1, &in, sizeof in);
  Sleep(30);
}

int main(int argc, char **argv) {
  for (int i = 1; i < argc; i++) {
    const char *arg = argv[i];
    if (!strncmp(arg, "vk:", 3)) {
      WORD vk = (WORD)strtol(arg + 3, NULL, 16);
      key(vk, 0);
      key(vk, 1);
    }

    else if (!strncmp(arg, "mod:", 4)) {
      WORD word = (WORD)strtol(arg + 4, NULL, 16);
      const char *found = strstr(arg, "+vk:");
      WORD vk = found ? (WORD)strtol(found + 4, NULL, 16) : 0;

      key(word, 0);
      key(vk, 0);
      key(vk, 1);
      key(word, 1);
    }

    else if (!strncmp(arg, "text:", 5)) {
      for (const char *c = arg + 5; *c; c++) {
        SHORT the_short = VkKeyScanA(*c);
        if (the_short & 0x100) {
          key(VK_SHIFT, 0);
        }

        key((WORD)(the_short & 0xff), 0);
        key((WORD)(the_short & 0xff), 1);

        if (the_short & 0x100) {
          key(VK_SHIFT, 1);
        }
      }
    }

    else if (!strncmp(arg, "click:", 6)) {
      int x = atoi(arg + 6);
      int y = atoi(strchr(arg, ',') + 1);

      SetCursorPos(x, y);
      Sleep(50);
      INPUT in[2] = {{.type = INPUT_MOUSE}, {.type = INPUT_MOUSE}};

      in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
      in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
      SendInput(1, &in[0], sizeof in[0]);
      Sleep(60);
      SendInput(1, &in[1], sizeof in[1]);
    }

    else if (!strncmp(arg, "wait:", 5)) {
      Sleep((DWORD)atoi(arg + 5));
    }

    Sleep(80);
  }

  return 0;
}
