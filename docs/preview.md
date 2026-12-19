# CrimsonLad 0.2.1 preview

This Linux x86-64 preview runs the included original Virtual Boy diagnostic in
RetroArch. It can also launch from the normal Virtual Boy entry in ES-DE. The
diagnostic presents the left eye in red. The static rectangle and a small
marker in the top-right corner show that the cartridge is running. The left
D-pad is a cross of four large arrows; the right D-pad and the buttons are
cells in a row to the right. Press a control to brighten its arrow or cell and
hear a tone while held.

## Run the preview in RetroArch

Verify the archive against the SHA-256 file from the same release, then extract
it and run this command from the extracted directory.

```sh
retroarch -L ./crimsonlad_libretro.so ./crimsonlad-diagnostic.vb
```

For RetroArch's menus, put the shared library in its **Cores** directory. The
RetroArch Flatpak keeps that at
`~/.var/app/org.libretro.RetroArch/config/retroarch/cores/`. The Flatpak's
Core Info directory is read-only, so the `.info` file only appears in the menu
after you repoint **Settings > Directory > Core Info** at a writable
directory. The ES-DE route below does not need the `.info`.

## Run from ES-DE on a Steam Deck

The archive includes `es_systems.xml`, an original CrimsonLad configuration
for ES-DE. It is Apache-2.0 like the rest of this project; no ES-DE or
RetroArch file is copied or derived. The file values are functional
identifiers from ES-DE's documented schema.

1. Copy `crimsonlad_libretro.so` to
   `~/.var/app/org.libretro.RetroArch/config/retroarch/cores/`.
2. Put `.vb` or `.vboy` files in `~/ROMs/virtualboy/`.
3. Copy `es_systems.xml` to `~/ES-DE/custom_systems/es_systems.xml`, creating
   the directory if it does not exist.
4. Restart ES-DE. The normal **Nintendo Virtual Boy** entry now launches
   CrimsonLad first. The bundled Beetle VB and Mednafen commands stay
   available as alternatives.
5. If ES-DE still starts another core, clear a saved choice in **Other
   settings > Alternative emulators**.

If the core is missing, ES-DE reports that it could not find
`CRIMSONLAD_LIBRETRO.SO` and lists the paths it searched in
`~/ES-DE/logs/es_log.txt`.

## Built-in Steam Deck controls

RetroArch 1.22.2 on a Steam Deck ships no controller profile for the built-in
pad. It logs `Steam Deck Controller (10462/4613) not configured, using
fallback`, and the fallback map leaves the D-pad dead. Use one of these
supported settings:

- **Game Mode:** open RetroArch's **Settings > Input > RetroPad Binds > Port 1
  Controls**, set **Device Reservation Type** to **Reserved** and **Reserved
  Device** to **Steam Virtual Gamepad**.
- **Or** disable Steam Input for RetroArch (Game Mode: Controller settings for
  the app). The native pad is then mapped.

In Desktop Mode, Steam's Desktop layout sends non-steam applications to mouse
and keyboard. Use a gamepad layout or quit Steam.

To quit with the controller, set **Settings > Input > Hotkeys > Quit Gamepad
Combo** to Start + Select, then **Save Current Configuration**. The shipped
CrimsonLad profile below sets this for this core only.

### CrimsonLad-only controller profile

The archive includes `CrimsonLad.cfg`. Copy it to
`~/.var/app/org.libretro.RetroArch/config/retroarch/config/CrimsonLad/CrimsonLad.cfg`,
creating the directory if it does not exist. RetroArch loads it only while the
CrimsonLad core runs; the shared configuration and the controller profiles are
unchanged.

Select is a Virtual Boy button. If Select is also RetroArch's hotkey enable
button, RetroArch hides it from the core after the five-frame hotkey block
delay, so a held Select looks like a short press. The profile clears the
inherited controller shortcuts for this core only — Pause, Screenshot, exit,
FPS, menu, reset, rewind, run-ahead, fast-forward, state load and save, state
slot, and their axes — and unbinds the hotkey enable button. It sets the quit
combo to View + Menu (Start + Select, RetroArch value 4), which RetroArch
checks directly. The trade-off is that this core has no controller hotkeys;
the quit combo still works.

## Controller mapping

| RetroPad | Virtual Boy |
| --- | --- |
| D-pad | Left D-pad |
| Right stick | Right D-pad |
| A, B, L, R, Start, Select | Corresponding guest buttons |

The left D-pad is the cross of arrows on the left. From left to right the
remaining cells are right pad up, down, left and right, then A, B, L, R,
Select and Start.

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

The package tests extract the archive, check every member and the functional
`.info` fields, and launch the core from the shipped ES-DE command template in
RetroArch on a virtual display. They check that the locator renders and that a
simulated key changes and restores the expected D-pad arrow, and they fail
when the template and the launch diverge or the template names a missing
core. A separate consumer of the installed module checks the video, input and
PCM callbacks and all four D-pad directions and six buttons. The same consumer
runs authored witness cartridges against the installed module. Those
cartridges are not part of the package. The RetroArch run also captures the
frontend's audio output and requires silence while idle and sound while a key
is held.

The physical Deck pass recorded the built-in pad and the View + Menu quit. A
separate automated Deck probe captured the tone from the real HDMI sink: it
followed the lit arrow by a median 38.5 ms (range 24.0–47.2 ms) with the
default 64 ms audio buffer. That measures the software output; TV display and
speaker delay are outside it, and no person heard the sound. Commercial game
compatibility, save states, optical stereo and hosts other than Linux x86-64
are outside this preview's verified scope.
