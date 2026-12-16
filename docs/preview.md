# CrimsonLad 0.1.0 preview

This Linux x86-64 preview runs the included original Virtual Boy diagnostic in
RetroArch. The diagnostic presents the left eye in red. The static rectangle
and a changing center marker show that the cartridge is running. Press a
control to brighten its cell in the bottom row and hear a tone while held.

## Run the preview

Verify the archive against the SHA-256 file from the same release, then extract
it and run this command from the extracted directory.

```sh
retroarch -L ./crimsonlad_libretro.so ./crimsonlad-diagnostic.vb
```

For RetroArch's menus, put the shared library in its **Cores** directory and
the matching `.info` file in **Core Info**. Use **Load Core** and select
**Virtual Boy (CrimsonLad)**, then open the included `.vb` file.

| RetroPad | Virtual Boy |
| --- | --- |
| D-pad | Left D-pad |
| Right stick | Right D-pad |
| A, B, L, R, Start, Select | Corresponding guest buttons |

From left to right the cells are left pad up, down, left and right, then
right pad up, down, left and right, then A, B, L, R, Select and Start.
Use RetroArch's configured quit controls to leave the preview.

## Verification scope

The installed Linux smoke launches the release archive's core and cartridge
in RetroArch on a virtual X11 display. It checks that the locator renders
and that a simulated key changes and restores the expected control cell.
A separate consumer of the installed module checks the video/input/PCM
callbacks and two independent pad mappings. The included build information
identifies the source revision and compiler.

This preview qualifies the bundled diagnostic. Commercial game
compatibility, save states, physical controllers, optical stereo and Steam
Deck ES-DE routing are outside its verified scope.
