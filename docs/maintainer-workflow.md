# Maintainer workflow

After cloning, run `git config core.hooksPath .githooks` once. Run
`tools/check.sh` locally. GitHub Actions runs the same gate from a full
source checkout. Add the implementation's checks to this entry point when
they become available.

The hooks and CI reject reserved private paths in the source index and
reachable history. Hooks can be bypassed. Require the Actions job when
configuring branch protection. Review staged content and package contents as
well, since a path check cannot recognize private material copied to an
ordinary source file or log. Use explicit package inputs.

Keep machine-specific assets in ignored local directories or external storage.
The source-only clone contains everything needed to run the source gate.

Pull requests run the Linux jobs only, and `gate` is the check to require.
macOS and Windows (`platforms.yml`) run weekly when `main` has changed, on
manual dispatch and before a release. Dispatch them by hand after changing
platform-specific code. Windows has no sanitizers, analyzer or per-test
watchdog there; the job timeout bounds it. `release.yml` creates a draft
prerelease only after all three platforms pass, and refuses an existing tag or
release. It rebuilds the archive, so qualify the draft's own asset before
publishing it.
