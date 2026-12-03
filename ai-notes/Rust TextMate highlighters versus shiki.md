# Rust TextMate highlighters versus shiki

Checked on 2026-12-03: should `tools/tig-syntax-filter` drop shiki for another highlighter? Measurements, method and harness: `doc/slop/benchmarks/BM13/README.md`.

- **ferriki** (`ferriki-textmate` crate, github.com/sebastian-software/ferriki): the one real candidate. Not adopted yet; see below.
- **irosashi, giallo, oxlight, Pierre's Highlights**: no. Don't propose them again without new numbers.

## ferriki

A port of vscode-textmate to Rust on the ferroni regex engine (a Rust port of Oniguruma, by the same author). Its API is vscode-textmate's: `SyncRegistry`, `Grammar::tokenize_line2()` returning UTF-16 offsets with packed metadata and a `stopped_early` flag, `StateStack::equals()`, a colour map. Its `tokenize_line2()`, `StateStack::equals()` and colour map match the calls that `tools/tig-syntax-filter/src/highlight.ts` makes on shiki (`tokenizeLine2()`, `StateStack.equals()`, the theme's `colorMap`); the registration of grammars, injections and the theme differs (see `doc/slop/benchmarks/BM13/ferriki/src/main.rs`).

Measured against the daemon's shiki path with the same grammars and theme:

- The same colours on all 484,022 lines of 2,640 files in 91 languages (Template Toolkit included), and on the 267,980 lines of the two giant bundled JavaScript files, except the lines of 20,000 or more UTF-16 units, which neither tokenizes.
- 2.7× as fast on the corpus, 3.5× and 3.9× on the giant files (1.86 s against 6.6 s for `extension.js`).
- Keeping the state after every line of the giant files raised its peak RSS by 16 MB, from 103 MB to 119 MB (shiki's: from 387 MB to 426 MB): its states share parent frames, like vscode-textmate's.
- The TypeScript line that stalls shiki for 5.5 s (next section) takes it 9 ms.
- `ferriki-textmate` doesn't use `unsafe`. ferroni does, mostly in its C-style API.

Not known yet:

- Whether resuming from saved states, and copying states between the sides of a diff, agree with shiki. BM13 runs each file once from its first line.
- Patterns that ferroni treats differently from Oniguruma. None showed in 91 of the daemon's 93 detectable languages (the corpus lacks graphql and zig). irosashi rewrites `[^\x00-\xff]` because ferroni rejects it (`crates/irosashi/src/regex/rewrite.rs` in irosashi's repository); of shiki's grammars, `ahk2` has that pattern, which the daemon doesn't detect.
- Memory with many grammars loaded: 1.48 GB after all 91 languages (654 MB with `RegexMode::Off`, which is faster on the corpus and slower on the giant files).
- Its time limit, like vscode-textmate's, doesn't interrupt a regex search. ferroni has search limits (retries, time) that could; nobody has tried them under ferriki.
- How to reach it from the daemon. Its npm package `@ferriki/core` copies shiki's high-level API: `codeToHtml`, a serialized `GrammarState` to continue from, a time limit; its type declarations don't show tokens or a per-line call (read, not run). So the crate would need a small native addon for the TypeScript daemon, or a tokenizer process beside it, or the daemon rewritten in Rust (3.8k lines plus tests); each needs Rust in the Nix package. A registry hands out its grammars as `Rc`, so they stay on the registry's thread.
- Maintenance: one author wrote 469 of its 517 commits since 2026-03-09, with AI assistance (41 commits by "Claude"). The engine would no longer be the Oniguruma that VS Code runs.

## A long line stalls shiki for seconds

A TypeScript line `const s = "x…x";` with 19,000 x's takes shiki 5.5 s, although `LINE_TIME_LIMIT_MS` is 500: vscode-textmate looks at the clock only between scanner searches, and here one Oniguruma search takes nearly all the time. The daemon's event loop is blocked meanwhile, for every client. `doc/slop/performance-ideas.md` records this as the exception to its finding that workers (A3) are not needed for responsiveness. Not fixed.

A smaller change than ferriki that might fix it, untried: ferroni as the regex engine beneath shiki's own tokenizer (shiki's `engine` option takes a custom scanner; ferroni has a multi-pattern scanner with UTF-16 positions). It keeps the tokenizer, the theme matching and the state cache, and needs a native addon or a WASM build of ferroni. Its gain is unknown: the calls cross a boundary per search, and a ferroni limit that stops a search must not be taken for "no match".

## Why not the others

- **irosashi** 0.3.2 (github.com/frostybee/irosashi), also on ferroni: 2.9× as fast as shiki on the corpus, but it takes 1.8× as long on `extension.js`, and 4.9 GB to keep a state per line of the giant files. It has two tokenizer bugs (Swift in 25 of 40 files; an HTML injection), gives `#000000` to a theme without `editor.foreground` (One Monokai; shiki and VS Code use `#bbbbbb` for a dark theme), and doesn't have a time limit per line. One author, three months old.
- **giallo** 0.6.0 (github.com/getzola/giallo; read, not run): it uses `fancy-regex` now, and doesn't call C Oniguruma (its README still says that it does). Its line tokenizer is private, and its state is a `Vec` of frames without an equality test. EUPL-1.2.
- **oxlight** 0.1.0 (github.com/oxmark/oxlight; read, not run): calls C Oniguruma natively (`onig` crate), exposes only whole-document calls, and skips empty lines, which `tools/tig-syntax-filter/test/empty_lines.test.ts` shows to be wrong. Apache-2.0.
- **Pierre's Highlights** (pierre.computer; not run): hand-written lexers and Zed-style theme keys; it can't load TextMate grammars. In the hunk diff viewer's trial (github.com/modem-dev/hunk/pull/1360), 63–92% of the visible characters got the colour that shiki gave them.
