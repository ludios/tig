# BM13: Rust TextMate tokenizers against shiki (2026-12-03)

Question: could a Rust TextMate tokenizer replace shiki in the syntax
daemon?  Two were run: irosashi and ferriki-textmate, both on the ferroni
regex engine (a Rust port of Oniguruma).  Answer: irosashi cannot; ferriki
gave the same colours as shiki on every line compared, and tokenized the
corpus 2.7 times as fast and the two giant files 3.5 and 3.9 times as fast.
The conclusions are in `ai-notes/Rust TextMate highlighters versus shiki.md`.

Each tokenizer gets the same inputs and runs each file once from its first
line, one line at a time, with the calls that
`tools/tig-syntax-filter/src/highlight.ts` makes.  What the daemon does
around those calls is not exercised: its caches, resuming from a saved
state, copying states between the two sides of a diff, and loading
grammars on demand (`shiki_tok.ts` loads every language of the list before
the first file, so each file runs under one final set of grammars).

## Files

- `corpus.ts` — makes the list of files: up to N tracked files per language
  from the given git checkouts.  The language is what the daemon's
  `detect_lang()` gives the file's name; only for a name without an
  extension does `corpus.ts` also give it the first line.
- `dump.ts` — writes the grammars that shiki loads for those languages, the
  vendored grammars, and the daemon's theme, as JSON for the candidates.
- `shiki_tok.ts`, `irosashi/`, `ferriki/` — the three tokenizers.  Each
  writes, per source line, the runs of `[utf16_start, colour, font_style]`,
  and a summary with the time per file.  That time covers getting the
  grammar ready (once per language), tokenizing, and turning the tokens
  into runs, which the three tools do a little differently; reading the
  file and writing the output are outside it.
- `compare.py` — compares two outputs: `strict` counts lines whose runs
  differ; `visible` and `chars` (UTF-16 units) leave out differences on
  spaces and tabs.  A line that either tool marks as timed out is counted
  under `tmo`, and later differing lines of that file are not counted as
  differences.
- `from_filter.ts` — lets the scripts use the shiki that
  `tools/tig-syntax-filter` has installed.
- `results/` — `compare.py`'s per-language tables for the corpus, from
  `aclank`.

## Running it

It needs `pnpm install` in `tools/tig-syntax-filter`, Rust 1.94 or later
for both candidates, and Linux (the Rust tools read `/proc/self/status`).

	cd doc/slop/benchmarks/BM13
	(cd irosashi && cargo build --release); (cd ferriki && cargo build --release)
	W=/tmp/bm13; mkdir -p $W/shiki $W/iro $W/fer
	node corpus.ts 40 REPO... > $W/list.tsv
	node dump.ts $W/list.tsv $W/assets
	node shiki_tok.ts $W/assets $W/list.tsv $W/shiki
	irosashi/target/release/iro_tok $W/assets $W/list.tsv $W/iro
	ferriki/target/release/fer_tok $W/assets $W/list.tsv $W/fer
	python3 -I compare.py $W/list.tsv $W/shiki $W/iro --examples 3
	python3 -I compare.py $W/list.tsv $W/shiki $W/fer --examples 3

For the other rows of the table: write a list by hand (one row per file:
language, path, a name for the output file, separated by tabs) and give it
its own assets directory; set `KEEP=1` for any tool, `MODE=off` for
`fer_tok`, and `LINE_MS=0` to turn the time limit off.

Traps:

- Copy the corpus (e.g. `cut -f2 list.tsv | rsync -aL --files-from=- / COPY/`)
  and put the copies' paths in the list before running anything.  Other
  sessions edit the checkouts: one file changed between two runs here, and
  showed up as a colour difference.
- `dump.ts` must write only the grammars that shiki loaded.  With all of
  shiki's grammars registered, a candidate applies injections that shiki
  doesn't (`es-tag-html` into TypeScript).
- `aclank` has Rust 1.85; the binaries built on `xclank` run there.
- `xclank` at load 20 to 50 distorted the ratios.  Check `uptime`.

## Inputs and machine

- shiki 4.6.0 under node 26.14.0; irosashi d04f4582d4a7 (0.3.2); ferriki
  d9e5f5c26b66 (1.4.1 plus 2 commits); both with ferroni 2.9.1.
- Corpus: 2,640 files, 91 languages, 484,022 lines, 21.7 MB, from the 241
  git checkouts in `~/code` (to depth 4) and `~/cloned` on `xclank`, with
  `corpus.ts 40`.  104 grammars.  The list is not kept: it names paths of
  that machine.  It covers 91 of the daemon's 93 detectable languages:
  those checkouts don't track a graphql or zig file of a usable size.
- Giant files: `extension.js` (166,800 lines, 5.8 MB, git blob
  88878a8f0f4b) and `webview/index.js` (101,180 lines, 3.4 MB, blob
  22caf8049e45) of `~/code/crawling/claude-code-size-analysis/code-history`
  at 148c9ace39a3.
- Long line: `const s = "x…x";` with 19,000 x's, as TypeScript.
- `aclank`: AMD Ryzen 9 9955HX, idle (load 0.2 to 0.6).  Times are sums of
  the per-file times, except the whole-process row; two runs each, within
  1%.  Memory is the process's peak resident set size.  The giant files
  and the long line each ran with only their own language's grammars.

## Results

| | shiki | irosashi | ferriki, mode `prepared` | ferriki, mode `off` |
|---|---|---|---|---|
| Corpus, time | 14.28 s | 4.85 s | 5.30 s | 3.91 s |
| Corpus, whole process | 15.1 s | 5.0 s | 5.7 s | 4.2 s |
| Corpus, lines coloured differently | | 175 | 0 | 0 |
| Corpus, memory | 1.44 GB | 138 MB | 1.48 GB | 653 MB |
| `extension.js`, time | 6.6 s | 11.6 s | 1.86 s | 2.85 s |
| `webview/index.js`, time | 3.6 s | 5.5 s | 0.91 s | 1.56 s |
| Giant files, lines coloured differently | | 0 | 0 | 0 |
| Giant files, memory | 387 MB | 50 MB | 103 MB | 50 MB |
| Giant files, memory with `KEEP` | 426 MB | 4.86 GB | 119 MB | 67 MB |
| Long line, time | 5.5 s | 8 ms | 9 ms | 6 ms |

The tools didn't hit a time limit on the corpus or the giant files, so every
line there was compared, except those of 20,000 UTF-16 units or more, which
none of the tools tokenizes.  On the long line, shiki hit its limit
(after 5.5 s); with `LINE_MS=0` it gave the colours that ferriki gave.

`KEEP` makes a tokenizer keep the state after every line.  The daemon's
cache of line-start states keeps as many, within a byte budget.  ferriki's mode is its `RegexMode`:
`prepared` (its default) and `auto` build prefilter automata for the
scanners and measured the same; `off` doesn't build them.

### irosashi

The 175 lines are two bugs:

- Swift (167 lines in 25 of 40 files): `handle_begin_rule()` in
  `crates/irosashi/src/tokenizer/line.rs` stores the end of the begin match
  as the pushed frame's `\G` anchor.  vscode-textmate stores the anchor that
  was current before the push, and restores that when the frame pops.  In
  `class A: B {` the inheritance clause then stays open past the `{`.
- HTML (8 lines in 1 file): `run_line()` in the same file doesn't match
  injections while it tokenizes a capture again (`top_level` is false);
  vscode-textmate does.  With the Vue grammars loaded, shiki gives the
  `style` attribute of `<mrow style="…">` inside `<math>` the scopes of
  `vue-directives`, and irosashi doesn't.

On the giant files, 58% of irosashi's time on `extension.js` is theme
matching: it resolves every new scope stack (up to 811 scopes deep there)
against all theme rules, where vscode-textmate derives the style of a
pushed scope from its parent's.  ferroni takes 24% (about 2.8 s; from one
`perf` profile).
Its state is a flat `Arc<[StackFrame]>`, copied whenever the stack changes;
hence the 4.9 GB.  vscode-textmate's and ferriki's states share their
parent frames.

### The long line

`LINE_TIME_LIMIT_MS` (500) doesn't bound this line in shiki:
vscode-textmate looks at the clock only between scanner searches, and here
one Oniguruma search takes nearly all of the 5.5 s.  ferriki looks at the
clock in more places (also while it checks `while` rules and tokenizes
captures), but doesn't interrupt a search either.  It is fast here because
ferroni finishes this search in milliseconds; why, was not looked into.
