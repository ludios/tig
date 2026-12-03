# BM13: Rust TextMate tokenizers against shiki (2026-12-03)

Question: could a Rust TextMate tokenizer replace shiki in the syntax
daemon?  Two were run: irosashi and ferriki-textmate, both on the ferroni
regex engine (a Rust port of Oniguruma).  Answer: irosashi cannot; ferriki
gave the same colours as shiki on every line and was 2.2 to 3.9 times as
fast.  The conclusions are in
`ai-notes/Rust TextMate highlighters versus shiki.md`.

Each tokenizer gets the same inputs and runs each file once from its first
line, one line at a time, as `tools/tig-syntax-filter/src/highlight.ts`
does.  The daemon's caches, state resumption and copying of states between
the two sides of a diff are not exercised.

## Files

- `corpus.ts` — makes the list of files: up to N tracked files per language
  from the given git checkouts, with the language that the daemon's
  `detect_lang()` gives each.
- `dump.ts` — writes the grammars that shiki loads for those languages, the
  vendored grammars, and the daemon's theme, as JSON for the candidates.
- `shiki_tok.ts`, `irosashi/`, `ferriki/` — the three tokenizers.  Each
  writes, per source line, the runs of `[utf16_start, colour, font_style]`,
  and a summary with the tokenization time per file (reading the file and
  writing the output are outside it).
- `compare.py` — compares two outputs: `strict` counts lines whose runs
  differ; `visible` and `chars` leave out differences on spaces and tabs.
- `from_filter.ts` — lets the scripts use the shiki that
  `tools/tig-syntax-filter` has installed.
- `results/` — the per-language tables for the corpus, from `aclank`.

## Running it

	cd doc/slop/benchmarks/BM13
	(cd irosashi && cargo build --release); (cd ferriki && cargo build --release)
	W=/tmp/bm13; mkdir -p $W/shiki $W/iro $W/fer
	node corpus.ts 40 REPO... > $W/list.tsv
	node dump.ts $W/list.tsv $W/assets
	node shiki_tok.ts $W/assets $W/list.tsv $W/shiki
	irosashi/target/release/iro_tok $W/assets $W/list.tsv $W/iro
	ferriki/target/release/fer_tok $W/assets $W/list.tsv $W/fer
	python3 -I compare.py $W/list.tsv $W/shiki $W/fer --examples 3

Traps:

- Copy the corpus first (`rsync -aL --files-from`) and list the copies.
  Other sessions edit the checkouts: one file changed between two runs
  here, and showed up as a colour difference.
- `dump.ts` must write only the grammars that shiki loaded.  With all of
  shiki's grammars registered, a candidate applies injections that shiki
  doesn't (`es-tag-html` into TypeScript).
- irosashi needs Rust 1.94 or later.  `aclank` has 1.85; the binaries built
  on `xclank` run there.
- `xclank` at load 20 to 50 distorted the ratios.  Check `uptime`.

## Inputs and machine

- shiki 4.6.0 under node 26.14.0; irosashi d04f4582d4a7 (0.3.2); ferriki
  d9e5f5c26b66 (1.4.1 plus 2 commits); both with ferroni 2.9.1.
- Corpus: 2,640 files, 91 languages, 484,022 lines, 21.7 MB, from the 241
  git checkouts in `~/code` (to depth 4) and `~/cloned` on `xclank`, with
  `corpus.ts 40`.  104 grammars.
- Giant files: `extension.js` (166,800 lines, 5.8 MB, git blob
  88878a8f0f4b) and `webview/index.js` (101,180 lines, 3.4 MB, blob
  22caf8049e45) of `~/code/crawling/claude-code-size-analysis/code-history`
  at 148c9ace39a3.
- Long line: `const s = "x…x";` with 19,000 x's, as TypeScript.
- `aclank`: AMD Ryzen 9 9955HX, idle (load 0.3 to 0.6).  Times are sums of
  the per-file tokenization times; three runs of the corpus were within
  0.4%, two runs of the giant files within 1%.  Memory is the process's
  peak resident set size.

## Results

| | shiki | irosashi | ferriki, mode `prepared` | ferriki, mode `off` |
|---|---|---|---|---|
| Corpus, time | 14.25 s | 4.80 s | 5.06 s | 3.70 s |
| Corpus, lines coloured differently | | 175 | 0 | 0 |
| Corpus, memory | 1.41 GB | 139 MB | 1.48 GB | 654 MB |
| `extension.js`, time | 6.5 s | 11.8 s | 1.84 s | 2.86 s |
| `webview/index.js`, time | 3.5 s | 5.6 s | 0.90 s | 1.58 s |
| Giant files, lines coloured differently | | 0 | 0 | 0 |
| Giant files, memory | 376 MB | 55 MB | 129 MB | 77 MB |
| Giant files, memory with `KEEP` | 412 MB | 4.9 GB | 146 MB | not run |
| Long line, time | 5.4 s | 8 ms | 9 ms | 6 ms |

`KEEP` makes a tokenizer keep the state after every line, as the daemon's
cache of line-start states does.  ferriki's mode is its `RegexMode`:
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
pushed scope from its parent's.  ferroni takes 24% (2.8 s of the 11.8 s).
Its state is a flat `Arc<[StackFrame]>`, copied whenever the stack changes;
hence the 4.9 GB.  vscode-textmate's and ferriki's states share their
parent frames.

### The long line

`LINE_TIME_LIMIT_MS` (500) doesn't bound this line in shiki: the limit is
checked when a scanner search returns, and one Oniguruma search takes most
of the 5.4 s.  ferriki checks its limit at the same places, so it doesn't
bound a search either; ferroni just doesn't backtrack as badly on this
pattern and input.
