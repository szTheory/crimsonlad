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

To check a cartridge's picture and D-pad response, build
`tools/check-picture.c` with `src/machine.c`, `src/devices.c` and
`src/libretro.c`. It takes a ROM and an expectation file, drives the core as a
libretro frontend, prints numbers and fixed text, has a 120-second watchdog and
writes no file. It exits 0 when the check passes, 2 when it fails or the
watchdog ends it, which it reports as `picture check timed out`, and 1 on a
usage, file or refusal error. A uniform or black picture always fails, and a
direction that states no change is refused. The
expectation has one line for each of ten keys, where a region is
`count x0 y0 x1 y1`:

| Key | Fields |
| --- | --- |
| `budget` | frames from reset to the picture |
| `press`, `after_press` | frames a direction is pressed, then released |
| `hold`, `after_hold` | frames a direction is held, then released |
| `picture` | region of lit pixels, then a hash of 16 hex digits |
| `up`, `down`, `left`, `right` | region that got darker, then region that got brighter |

The gate runs it on authored pad cartridges. Runs on locally held cartridges,
and their expectations, stay outside the public tree and outside CI.

The hooks and CI reject reserved private paths in the source index and
reachable history. Hooks can be bypassed. Require the Actions job when
configuring branch protection. Review staged content and package contents as
well, since a path check cannot recognize private material copied to an
ordinary source file or log. Use explicit package inputs.

`tools/check.sh` runs `tools/check-content.sh` over every tracked file. The
scan refuses home paths, email addresses, private-key or token patterns and
ROM or save names, and prints only the file, line and class. A path that is
not a readable regular file, such as a symlink, is refused rather than
skipped. The two authored home-path matches are listed with reasons in
`tools/check-content.allow`; an entry whose file is missing or whose scanned
file no longer matches fails the gate.

Keep machine-specific assets in ignored local directories or external storage.
The source-only clone contains everything needed to run the source gate.

Every source change lands through a pull request, and pull requests run the
Linux jobs only. The `pr-title` job runs on `pull_request` only, checks out no
pull-request code, holds no token and passes the title through an environment
variable. It accepts `type(scope)!: subject`, where the type is one of `build`,
`chore`, `ci`, `docs`, `feat`, `fix`, `perf`, `refactor`, `revert`, `style` and
`test`, the subject is non-empty, and a title edit re-runs it. The `gate`
check is the single required context, and it accepts only the
event-appropriate success and skipped combinations. Do not add a `paths:` or
`branches:` filter, because a skipped required check leaves the merge pending.

macOS and Windows (`platforms.yml`) run weekly when `main` has changed, on
manual dispatch and before a release. Dispatch them by hand after changing
platform-specific code. Windows has no sanitizers, analyzer or per-test
watchdog there; the job timeout bounds it. `release.yml` creates a draft
prerelease only after all three platforms pass, and refuses an existing tag or
release. The preview builds the archive from source; `publish-preview` carries
the exact tested bytes into the draft, so qualify the draft's own asset before
publishing it.

The checked-in ruleset at `.github/rulesets/main.json` requires a pull request,
a squash-only merge, linear history, the `gate` context pinned to the GitHub
Actions app and zero bypass actors. This phase applies it with
`enforcement: disabled`, so direct pushes to `main` remain possible until
Phase 30 activates it at a blocking-human checkpoint. The checked-in value is
the source of truth.

`tools/check-ruleset.sh` validates that shape offline in the canonical gate. The
`ruleset` job in `platforms.yml` runs the unauthenticated live comparison weekly
and on dispatch. The unauthenticated read does not expose `bypass_actors`, so
the static check pins it empty and the live check prints an explicit note; do
not add a write token for it.

To create the ruleset, run
`gh api --method POST repos/{owner}/{repo}/rulesets --input .github/rulesets/main.json`,
and to update it use `--method PUT` with the ruleset id. Read it back to
confirm. Enable auto-merge and squash-only merges with
`gh api --method PATCH repos/{owner}/{repo} -F allow_auto_merge=true -F allow_squash_merge=true`.

An accepted limit: a pull request that edits `.github/workflows/` or
`tools/check*.sh` runs its own version of the checks, so review those paths
explicitly.

`RELEASE-NOTES.md` is tracked at the repository root; its first heading is
`# CrimsonLad <version>` and its body is the draft release text.
`tools/check-release-notes.sh` refuses missing, empty or `CORE_VERSION`-mismatched
notes, and `release.yml` passes the file with `--notes-file`. The preview runs
in parallel with the source gate. `publish-preview` needs both checks and
uploads the release-named artifact only after they pass.

`tools/check-records.sh` and `tools/check-qualification-record.sh` refuse the
specific record gaps their phases name. The records check refuses a missing or
draft v0.13 validation record and a summary whose requirement IDs do not match
the traceability; the qualification check refuses a missing field or a
conflated push and dispatch run. Both run their mutation controls in every
checkout against synthetic fixtures, so the hosted gate proves each refusal
without the planning tree. Their real targets are the ignored v0.13 archive and
the ignored qualification record; each real check runs only when its target is
present and prints an explicit skip line otherwise.
