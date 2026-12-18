# CrimsonLad 0.2.0 preview

This Linux x86-64 preview runs the included original Virtual Boy diagnostic in
RetroArch. The diagnostic presents the left eye in red. The static rectangle
and a small marker in the top-right corner show that the cartridge is running.
The left D-pad is a cross of four large arrows; the right D-pad and the
buttons are cells in a row to the right. Press a control to brighten its
arrow or cell and hear a tone while held.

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

The left D-pad is the cross of arrows on the left. From left to right the
remaining cells are right pad up, down, left and right, then A, B, L, R,
Select and Start. Use RetroArch's configured quit controls to leave the
preview.

## Picture and sound

The core runs at 50 frames per second. It presents the left eye in red on a
flat screen and plays one sound channel.

The core option **Average displayed buffers** is on by default. It averages
the two displayed buffers, and only for programs that enable drawing, so
moving content can show as two dim positions. Turning it off shows each
buffer as displayed. Programs without drawing enabled, including the bundled
diagnostic, look the same either way.

If a program reaches something the core does not support, the core stops it,
keeps the last picture and shows one message with the reason and guest address.

## Verification scope

The installed Linux smoke launches the release archive's core and cartridge
in RetroArch on a virtual X11 display. It checks that the locator renders
and that a simulated key changes and restores the expected D-pad arrow.
A separate consumer of the installed module checks the video/input/PCM
callbacks and two independent pad mappings. The same consumer runs authored
witness cartridges against the installed module, covering display status,
the interrupt stop, double and single buffer drawing, and storage and
instructions. Those cartridges are not part of the package. The RetroArch run
also captures the frontend's audio output and requires silence while idle and
sound while a key is held. Sound was not heard on a real device. The included
build information identifies the source revision and compiler.

This preview qualifies the bundled diagnostic. Commercial game
compatibility, save states, physical controllers, optical stereo and Steam
Deck ES-DE routing are outside its verified scope.
