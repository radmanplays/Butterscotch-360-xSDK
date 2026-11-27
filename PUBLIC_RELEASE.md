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
- An upstream-sync workflow (`.github/workflows/upstream-sync.yml`) runs every
  three days, checks Butterscotch upstream and xSDK with the official GitHub
  API, and opens or refreshes a single review PR. It only writes to this
  repository, never auto-merges, and does not open PRs in third-party repos.
- Licenses: `THIRD_PARTY_NOTICES.md` lists vendored components and licenses;
  the previously missing `vendor/bzip2/LICENSE` has been added; README's stale
  "no game data" claim has been corrected.
- Personal workspace paths in docs have been replaced with `<workspace>`.
- Two clean out-of-tree builds produced byte-identical XEX files, SHA-256
  `d7d39c4208783f9899b00aa4197df8d04813c4eaa600b9a16cdacba5b5e25446`.

## Resolved

Third-party game data from commercial titles (the Undertale PT-BR, Underfavela
and Deltarune Chapter 4 fixtures, plus the generated `com.gamemaker.exe`
binary) has been removed from `tests/`. Upstream CI already downloads these
bundles from a private URL and passes `--skip-commercial-games` when that
secret is absent, so the committed copies were redundant. The paths are now
in `.gitignore` to prevent accidental reintroduction. The JetBrains Mono font
license (`src/default_font/OFL.txt`) was added alongside the missing bzip2
license.

**Verdict: READY (pending your decision to flip the repository to public).**
No copyrighted game data, personal workspace paths or unlicensed third-party
assets are known to remain in the tree. If you want the commercial-game tests
to run, configure the upstream `COMMERCIAL_GAMES_URL` secret; the test suite
skips those cases otherwise.

## Verification limits

Rendering and the controller fix were checked in Xenia Edge, not on a physical
Xbox 360. All three games now boot far enough to write a `butterscotch.log`:
Undertale reaches `room_introstory`, Deltarune reaches the chapter-select room
and successfully decodes a TXTR page through the fixed BZ2/QOI path, and Pizza
Tower runs through its global init scripts with repeated BZ2/QOI decodes and
LRU page evictions. Both emulator checks used a clean folder with only the
XEX, `data.win` and `options.ini`; the large `mus/` tree in the Deltarune
distribution makes this Xenia Edge host stall.

Xenia's root-window capture on this Xvfb/llvmpipe host stays black even while
the guest log advances, so visible frame presentation and audible audio are
not verified here. The Deltarune/Pizza Tower hardware BZ2 crash fix still
needs a physical console retest. Do not advertise hardware support for those
two titles on the basis of emulator runs.
