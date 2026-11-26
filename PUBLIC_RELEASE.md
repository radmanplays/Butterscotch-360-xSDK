# Public release readiness

This fork is maintained on `xbox360`. This file records what has been done to
make the tree publishable and what still needs a decision before it is made
public.

## Done

- Authorship: every commit authored by the porting agent on this branch has
  been re-authored to `radmanplays <95340057+radmanplays@users.noreply.github.com>`.
- Upstream `Butterscotch/main` has been merged into `xbox360` (including its
  single-allocation Wuffs BZ2 decoder fix), and the xSDK pin in `deps/xsdk.rev`
  has been moved to the currently built revision.
- A nightly GitHub Actions workflow (`.github/workflows/nightly-xbox360.yml`)
  builds the XEX and publishes it as a release named `Nightly <commit subject>`,
  tagged at that commit, with per-game copy instructions in the release notes
  and as an uploaded `INSTALL-XBOX360.txt`.
- Licenses: `THIRD_PARTY_NOTICES.md` lists vendored components and licenses;
  the previously missing `vendor/bzip2/LICENSE` has been added; README's stale
  "no game data" claim has been corrected.
- Personal workspace paths in docs have been replaced with `<workspace>`.
- Two clean out-of-tree builds produced byte-identical XEX files, SHA-256
  `192f3af9fcf8f87d3ddac00d446f15f503e0e87763e4fa7732184e345ce55620`.

## Still blocking

**Verdict: HOLD.** The `tests/` tree contains data and screenshots made from
commercial games (notably `tests/deltarune-chapter4-105-beta/`,
`tests/undertale-ptbr-winpack/`, `tests/underfavela/`,
`tests/loritta-and-the-stars/` and the `com.gamemaker.exe` binary in
`tests/array_copy/`). These fixtures came from upstream and are referenced by
`tests/tests.conf`, so deleting them silently would break the existing test
suite. Removing or replacing them is a deliberate upstream-compatible change
and needs an explicit decision:

1. keep them (they are already public in the upstream repository), or
2. drop those test entries and delete the fixtures before publishing, or
3. move them to a private fixture repository and make the test suite skip
   missing fixtures.

Do not publish a binary-only archive that includes `tests/` game data. Until
one of the options above is chosen, the public-repository verdict stays HOLD.

## Verification limits

Rendering and the controller fix were checked in Xenia Edge, not on a physical
Xbox 360. Undertale boots and renders; Deltarune and Pizza Tower stall inside
Xenia Edge before the port writes its log, so their original hardware BZ2
crash fix still needs a physical console retest. Do not advertise hardware
support for those two titles on the basis of emulator runs.
