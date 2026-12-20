# CrimsonLad 0.2.1

CrimsonLad 0.2.1 is a Linux x86-64 preview of a Virtual Boy core for RetroArch.

## Source gate results

The canonical source gate passed on the release revision: the public-tree check,
the content scan, the compiler warnings, the sanitizer runs, the static
analyzer, the adapter property tests and the picture checker all reported
success. The core source, the info file and the package guide name version
0.2.1.

## Installed results

The clean Linux x86-64 archive passed the canonical gate and an installed smoke
run in Ubuntu 24.04 with RetroArch 1.18.0 in a container. The archive extracts
to ten members, its own manifest verifies, and the packaged core loads the
bundled diagnostic, draws the locator, responds to scripted input and produces
audio. A Steam Deck pass recorded the built-in pad and the View + Menu quit on
a payload byte-identical to this one.

## Not verified

Hosted CI on this final revision and publication of the release are separate
maintainer decisions and are not claimed here. Commercial game compatibility,
save states, optical stereo and hosts other than Linux x86-64 remain outside
this preview's verified scope.
