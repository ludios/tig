# Syntax highlighting: status and rejected ideas

Syntax highlighting works end to end on `prime`: truecolor (`rgb:RRGGBB`, `set truecolor`, extended pairs), an SGR decoder for syntax mode, and the shiki daemon with its C client in `tools/tig-syntax-filter/`. The design and the non-goals for v1 are in `doc/slop/syntax-highlighting-plan.md`. `doc/slop/performance-ideas.md` ranks the performance work by measurements, and says which ideas are still open.

To try the working tree's filter (see `tools/tig-syntax-filter/README.md`):

	pnpm -C tools/tig-syntax-filter install
	make -C tools/tig-syntax-filter/client
	PATH=$PWD/tools/tig-syntax-filter/bin:$PATH TIGRC_USER=contrib/tig-syntax.tigrc TERM=xterm-direct src/tig show

Without the PATH change, tig runs whatever `tig-syntax-filter` is on PATH, such as the installed one. The daemon runs from source through node's type stripping.

## Rejected by measurement

Don't propose these again without new numbers.

- Caching the decoded and split sides of a diff in the daemon (2026-09-28). On a warm revisit of a 742 KB file, the NUL scan, the UTF-8 decoding and the line splitting cost 0.5 ms of 7.3 ms, while `git show` costs 5.8 ms.
- The Node and V8 flags that BM12 measured (item 10 in `performance-ideas.md`).
- bun instead of node (2026-09-29; bun 1.4.2 against node 26.10.0). The output was identical and tokenization took the same time, since most of it is Oniguruma's WASM. Peak RSS was 45 % higher. bun's faster cold start matters little, because tig already warms the daemon up when it starts (B4). bun 1.3.13 and older can't run the daemon at all: their `node:net` server ignores `allowHalfOpen` and closes the socket when the client half-closes, so diffs fall back to raw.
- Compiling the daemon ahead of time with porffor (2026-09-29). Porffor didn't support `node:` modules or WebAssembly, and its JavaScript regex path crashed on shiki. Write-up and repros: `doc/slop/porffor-evaluation.md`. Porffor's AI_POLICY rejects LLM-written issues and PRs, so any report has to come from the user.
- mimalloc for tig and for the git it spawns (BM11).
- Rust highlighters other than ferriki: see "Rust TextMate highlighters versus shiki.md".
