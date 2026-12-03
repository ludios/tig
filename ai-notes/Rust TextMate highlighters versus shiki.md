# Rust TextMate highlighters versus shiki

Checked on 2026-12-03: should `tools/tig-syntax-filter` drop shiki for irosashi, giallo,
oxlight or Pierre's Highlights? **No.** Don't propose it again without new numbers.

## irosashi 0.3.2 (d04f4582d4a7) on ferroni 2.9.1, measured

Both engines got the same inputs: the grammars that shiki 4.6.0 loads, the vendored Template
Toolkit grammars, and One Monokai with the daemon's comment override. The shiki side ran
`tokenizeLine2()` as `src/highlight.ts` does. Timings are from `aclank` while it was idle.

- **Colours**: equal on 483,847 of 484,022 lines (2,640 files, 91 languages, sampled from
  the repositories in `~/code` and `~/cloned`). The other 175 lines come from two irosashi bugs:
  - Swift, 167 lines in 25 of 40 files. `handle_begin_rule()` in `tokenizer/line.rs` stores the
    end of the begin match as the pushed frame's `\G` anchor. vscode-textmate stores the anchor
    that was current before the push, and restores it when the frame pops. So `class A: B {`
    doesn't close its inheritance clause.
  - HTML, 8 lines in 1 file: with the Vue grammars loaded, `vue-directives` is not injected
    inside `<math>` elements (an injection selector with several comma-separated groups).
- **Theme**: a theme without `editor.foreground` (One Monokai) gets `#000000` as its default
  foreground; shiki and VS Code use `#bbbbbb` for a dark theme. The comparison set the key.
- **Speed, ordinary files**: 4.80 s against shiki's 14.26 s for the corpus (3.0×; per
  language from 0.9× for C# to 10.8× for Handlebars).
- **Speed, giant bundled JS** (`claude-code-size-analysis/code-history`): slower.
  `extension.js` 11.8 s against 6.5 s; `webview/index.js` 5.6 s against 3.5 s. 58% of
  irosashi's time is theme matching: it resolves every new scope stack (up to 811 scopes deep
  here) against all theme rules, where vscode-textmate derives a pushed scope's style from its
  parent's. ferroni itself takes 24% (about 2.8 s; Oniguruma WASM takes about 4.8 s in shiki).
- **Memory for a state per line** (what the daemon's line-start cache keeps): the process
  grows to 4.9 GB for the two files, against shiki's 0.41 GB. irosashi's `StateStack` is a flat
  `Arc<[StackFrame]>` copied whenever the stack changes; vscode-textmate's states share their
  parent frames. Without kept states: 55 MB against 376 MB.
- **Limits**: irosashi has a maximum line length but doesn't have a time limit per line, and
  doesn't set ferroni's regex limits.
- **Maturity**: one author, 63 commits since 2026-09-12. Its "234 of 234 grammars" claim
  rests on one sample file per grammar under two GitHub themes.

## A long line stalls shiki for seconds; ferroni doesn't

A TypeScript line `const s = "x…x";` with 19,000 x's takes shiki 5.4 s, although
`LINE_TIME_LIMIT_MS` is 500: vscode-textmate checks the limit between regex searches, and here
one Oniguruma search takes the whole time. ferroni needs 8 ms for the same line.

## The other candidates (read, not run)

- **giallo** 0.6.0 uses `fancy-regex`, not C Oniguruma (its README is stale). Its line
  tokenizer is private, and its state is a `Vec` of frames without equality. EUPL-1.2.
- **oxlight** calls C Oniguruma natively (`onig` crate), exposes whole-document calls only,
  and skips empty lines (`test/empty_lines.test.ts` shows why that is wrong). Apache-2.0,
  one week old.
- **Pierre's Highlights**: hand-written lexers, Zed-style theme keys, can't load TextMate
  grammars. 63–92% colour agreement with shiki in hunk's test.

## Untried idea

ferroni as the regex engine beneath shiki's tokenizer (shiki's `engine` option takes a custom
scanner; ferroni has a multi-pattern scanner with UTF-16 positions). That would keep the
tokenizer, the theme matching and the state cache. From the numbers above, expect less than
1.5× on the giant JS files and more on ordinary files; it would also fix the long-line stall.
It needs a native addon or a WASM build of ferroni, and its packaging in Nix.

## Redoing the comparison

The harness was left in `/tmp/iro-eval` on `xclank` and `aclank` and will not survive.
It is small: a node script that writes shiki's loaded grammars as JSON, a node tokenizer and a
Rust tokenizer that each write `[utf16_start, colour, font_style]` runs per line, and a script
that compares them per character outside whitespace. Traps:

- Register in irosashi only the grammars that shiki has loaded. Registering all of shiki's
  grammars adds injections (`es-tag-html` into TypeScript) that shiki doesn't apply.
- Build with a Rust of 1.94 or later (`aclank` has 1.85; the binary built on `xclank` runs there).
- `xclank` under load 20–50 distorts the ratio; use `aclank`.
