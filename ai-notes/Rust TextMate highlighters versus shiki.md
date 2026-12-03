# Rust TextMate highlighters versus shiki

Checked on 2026-12-03: should `tools/tig-syntax-filter` drop shiki for another highlighter?
Measurements, method and harness: `doc/slop/benchmarks/BM13/README.md`.

- **ferriki** (`ferriki-textmate` crate, github.com/sebastian-software/ferriki): the one
  real candidate. Not adopted yet; see below.
- **irosashi, giallo, oxlight, Pierre's Highlights**: no. Don't propose them again without
  new numbers.

## ferriki

A port of vscode-textmate to Rust on the ferroni regex engine (a Rust port of Oniguruma, by
the same author). Its API is vscode-textmate's: `SyncRegistry`, `Grammar::tokenize_line2()`
returning UTF-16 offsets with packed metadata and a `stopped_early` flag,
`StateStack::equals()`, a colour map. So `tools/tig-syntax-filter/src/highlight.ts` maps onto
it call for call.

Measured against the daemon's shiki path with the same grammars and theme:

- The same colours on all 484,022 lines of 2,640 files in 91 languages (Template Toolkit
  included), and on the 267,980 lines of the two giant bundled JavaScript files.
- 2.8× as fast on the corpus, 3.5× and 3.9× on the giant files (1.84 s against 6.5 s for
  `extension.js`).
- Keeping the state after every line of the giant files costs it 17 MB (146 MB in all;
  shiki 412 MB): its states share parent frames, like vscode-textmate's.
- The TypeScript line that stalls shiki for 5.4 s (next section) takes it 9 ms.
- `ferriki-textmate` has no `unsafe`. ferroni has some, mostly in its C-style API.

Not known yet:

- Whether resuming from saved states, and copying states between the sides of a diff, agree
  with shiki. BM13 runs each file once from its first line.
- Languages outside the corpus. irosashi rewrites `[^\x00-\xff]` because ferroni rejects it
  (`crates/irosashi/src/regex/rewrite.rs`); shiki's `ahk2` grammar has that pattern, and
  `ahk2` was not in the corpus.
- Memory with many grammars loaded: 1.48 GB after all 91 languages (654 MB with
  `RegexMode::Off`, which is faster on the corpus and slower on the giant files).
- Its time limit, like vscode-textmate's, is checked only when a scanner search returns.
  ferroni has search limits (retries, time) that could bound a search; nobody has tried them
  under ferriki.
- How to reach it from the daemon. Its npm package `@ferriki/core` looked HTML-oriented
  (seen in its file list only). The crate would need a small native addon for the TypeScript
  daemon, or the daemon rewritten in Rust (3.8k lines plus tests); either needs Rust in the
  Nix package. `Grammar` is an `Rc`, so one thread.
- Maintenance: one author wrote 469 of its 517 commits since 2026-03-09, with AI assistance
  (41 commits by "Claude"). The engine would no longer be the Oniguruma that VS Code runs.

## A long line stalls shiki for seconds

A TypeScript line `const s = "x…x";` with 19,000 x's takes shiki 5.4 s, although
`LINE_TIME_LIMIT_MS` is 500: vscode-textmate checks the limit only when a scanner search
returns, and here one Oniguruma search takes nearly all the time. The daemon's event loop is
blocked meanwhile, for every client. `doc/slop/performance-ideas.md` says that workers (A3)
are not needed for responsiveness; this case is the exception. Not fixed.

## Why not the others

- **irosashi** 0.3.2 (github.com/frostybee/irosashi), also on ferroni: 3.0× as fast as shiki
  on the corpus, but 1.8× slower on `extension.js`, 4.9 GB to keep a state per line of the
  giant files, two tokenizer bugs (Swift in 25 of 40 files; an HTML injection), `#000000`
  for a theme without `editor.foreground` (One Monokai; shiki and VS Code use `#bbbbbb` for
  a dark theme), and it doesn't have a time limit per line. One author, three months old.
- **giallo** 0.6.0 (github.com/getzola/giallo; read, not run): it uses `fancy-regex` now, and
  doesn't call C Oniguruma (its README still says so). Its line tokenizer is private, and
  its state is a `Vec` of frames without an equality test.
- **oxlight** 0.1.0 (github.com/oxmark/oxlight; read, not run): calls C Oniguruma natively
  (`onig` crate), exposes only whole-document calls, and skips empty lines, which
  `tools/tig-syntax-filter/test/empty_lines.test.ts` shows to be wrong. Apache-2.0.
- **Pierre's Highlights** (pierre.computer; not run): hand-written lexers and Zed-style
  theme keys; it can't load TextMate grammars. In the hunk diff viewer's trial
  (github.com/modem-dev/hunk/pull/1360), 63–92% of the visible characters got the colour
  that shiki gave them.
