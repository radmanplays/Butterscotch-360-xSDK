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
  builds the XEX and publishes it as a release named `Nightly <short commit ID>`,
  tagged `nightly-<short commit ID>`. Per-game copy instructions are in
  `RELEASE-NOTES.md`; the only uploaded assets are `butterscotch.xex` and
  `SHA256SUMS`. There is no `INSTALL-XBOX360.txt` upload.
- An upstream-sync workflow (`.github/workflows/upstream-sync.yml`) runs every
  three days, checks Butterscotch upstream and xSDK with the official GitHub
  API, and opens or refreshes a single review PR. It only writes to this
  repository, never auto-merges, and does not open PRs in third-party repos.
- Licenses: `THIRD_PARTY_NOTICES.md` lists vendored components and licenses;
  the previously missing `vendor/bzip2/LICENSE` has been added; README's stale
  "no game data" claim has been corrected.
- Personal workspace paths in docs have been replaced with `<workspace>`.
- Two clean out-of-tree builds produced byte-identical XEX files, SHA-256
  `bb8d3f026b9cbca605a5f3c1fce29ee4507304d9658678d4a26bc5943c890e04`.
- TXTR handling now keeps a 96 MB LRU page cache with a 24 MB decode reserve,
  caches decompressed QOI streams on each texture, uses GM 2022.9's exact BZ2
  length for scratch allocation, and zeroes transparent RGB during QOI decode
  instead of in a second full-page pass. Verbose decode/page logs are opt-in on
  the console.
- Deltarune reports Windows to the VM so its `os_type`-guarded `game_change()`
  handoff loads `chapterN_windows/data.win`. Paths are normalized and support
  quoted/absolute `-game` values and `..` segments.
- Controller→keyboard emulation is on by default for every title, including
  gamepad-API titles; `{"keyboardMapping": false}` in `CONFIG.JSN` disables it.

## Resolved

Third-party game data from commercial titles (the Undertale PT-BR, Underfavela
and Deltarune Chapter 4 fixtures, plus the generated `com.gamemaker.exe`
binary) has been removed from `tests/`. Upstream CI already downloads these
bundles from a private URL and passes `--skip-commercial-games` when that
secret is absent, so the committed copies were redundant. The paths are now
in `.gitignore` to prevent accidental reintroduction. The JetBrains Mono font
license (`src/default_font/OFL.txt`) was added alongside the missing bzip2
license.

**Verdict: READY, pending your explicit decision to flip the repository from PRIVATE to public.**
No copyrighted game data, personal workspace paths or unlicensed third-party
assets are known to remain in the tree. If you want the commercial-game tests
to run, configure the upstream `COMMERCIAL_GAMES_URL` secret; the test suite
skips those cases otherwise.

## Verification limits

Maintainer verification was done in Xenia Edge; physical-console results below
are user-reported and not independently verified here. On 2026-11-27 the user
reported that Undertale runs fine on Xbox 360 hardware with only very small
visual glitches, Deltarune runs but is buggy and still being worked on, and
Pizza Tower is very slow/laggy with many visual bugs. No controlled fps figure
has been measured for that report.

Undertale, Deltarune and Pizza Tower boot far enough to write
`butterscotch.log`. Deltarune reaches `PLACE_CHAPTER_SELECT_2x` and decodes a
TXTR page through the fixed BZ2/QOI path; a clean Pizza Tower folder reached a
76 KB log with repeated BZ2/QOI decodes, TXTR page loads and LRU evictions. Real
guest frames were captured from the Xenia Edge child window for Undertale and
Deltarune. Xenia Edge needs `allow_game_relative_writes = true`, a local
`DC_LUT_AUTOFILL` patch and `postprocess_antialiasing` off. Root-window capture
on this Xvfb/llvmpipe host can stay black while the guest log advances, so
audible audio and actual input effects remain unverified here. Do not advertise
Deltarune or Pizza Tower as hardware-working: the user reports they still have
significant bugs/performance problems.
