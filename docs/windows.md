# ctui-daw on Windows

Windows 10 (1903 or newer) or 11, 64-bit, and a processor with AVX2.

## Starting it

Unpack the folder anywhere you can write and keep its files together. There is
nothing to install.

- `ctui-daw.exe` opens the program. A project's folder or a `.flp`,
  `.dawproject`, `.mid` or `.tar.gz` dropped on it opens that.
- `ctui-daw.com` is the same program for a command line: `ctui-daw render SONG
  OUT.wav` in a terminal in this folder (PowerShell: `.\ctui-daw`). `ctui-daw
  --help` lists the commands.
- `ctui-daw-vst3.exe` is what each VST3 plugin runs in. The program starts it.

The programs aren't signed, so Windows may ask before it runs them the first time.

## The window needs Vulkan

A graphics card's driver brings it. The command line works without.

A virtual machine often has none. Two things give it one drawn by the processor:

1. Vulkan's loader (`vulkan-1.dll`): `winget install KhronosGroup.VulkanRT`.
2. Mesa's software driver, lavapipe: `mesa-lavapipe-x64-VERSION.7z` from
   <https://github.com/mmozeiko/build-mesa/releases>, unpacked anywhere. Then, in
   PowerShell, with the path of the `lvp_icd.x86_64.json` in it:

   ```powershell
   $env:VK_DRIVER_FILES = "C:\path\to\lvp_icd.x86_64.json"
   .\ctui-daw.exe
   ```

   Not from a terminal run as administrator: Vulkan ignores the variable there.

Neither is part of ctui-daw.

## Sound and MIDI

The sound goes to Windows' default output and follows it when it changes.
File > Settings... has the exclusive driver (`wasapi-exclusive`: the output to
itself, shorter delays). There's no ASIO. MIDI goes through Windows' own ports.

## Plugins

VST3s, 64-bit, from `%COMMONPROGRAMFILES%\VST3` and
`%LOCALAPPDATA%\Programs\Common\VST3`; see [plugins.md](plugins.md).

## Where things are kept

| What | Where |
| --- | --- |
| Settings, your presets, themes and templates | `%APPDATA%\ctui-daw` |
| Caches, the log, autosaves | `%LOCALAPPDATA%\ctui-daw` |
| Projects | `Music\ctui-daw` in your user folder |

To remove ctui-daw, delete its folder, and those above if you want them gone too.
