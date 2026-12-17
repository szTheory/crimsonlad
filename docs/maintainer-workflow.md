# Maintainer workflow

After cloning, run `git config core.hooksPath .githooks` once. Run
`tools/check.sh` locally. GitHub Actions runs the same gate from a full
source checkout. Add the implementation's checks to this entry point when
they become available.

The gate needs clang or GCC and refuses other compilers. It runs the tests a
second time under AddressSanitizer and UndefinedBehaviorSanitizer, with a
canary control that must fail with a report.

The gate runs the authored witness cartridges from `fixtures/witness-cart.c`
through the libretro adapter built from source. `tools/smoke-linux.sh` runs
the same cartridges again against the installed core.

To probe a locally held cartridge, build `tools/replay.c` with
`src/machine.c` and `src/devices.c`. It takes a ROM path and a guest clock
budget, has a 60-second host watchdog and prints no path. It exits 0 when
the budget is reached, 2 on a guest stop and 1 on a usage or file error.

The hooks and CI reject reserved private paths in the source index and
reachable history. Hooks can be bypassed. Require the Actions job when
configuring branch protection. Review staged content and package contents as
well, since a path check cannot recognize private material copied to an
ordinary source file or log. Use explicit package inputs.

Keep machine-specific assets in ignored local directories or external storage.
The source-only clone contains everything needed to run the source gate.
