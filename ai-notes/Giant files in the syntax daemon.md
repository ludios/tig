# Giant files in the syntax daemon

On 2026-11-24 the user asked for highlighting on the diffs of giant bundled JavaScript files in `~/code/crawling/claude-code-size-analysis/code-history`: `extension.js` (167k lines, 6 MB) and `webview/index.js` (330k lines, 11 MB, with one line of 27k characters). The largest file section in its 383 commits is 13.8 MB (commit c4b63c29796a).

How the daemon copes (in `tools/tig-syntax-filter/src/highlight.ts`):

- For each document, it caches the grammar state at every line start, and the rendered lines. A retry or a deeper request resumes from there.
- `highlight_sides()` copies one side's states to the other where the lines and their start states are equal, as VS Code does.
- Like VS Code, it leaves lines of 20,000 or more UTF-16 units untokenized.
- `HighlightPass.store()` builds a cache entry that always fits: the longest prefix of states that fits, then the renderings in line order. It logs a warning when it keeps only a prefix.
- A pass checks its deadline and cancellation before every line, but it awaits only when it yields (after 128 grammar runs or 50 ms, whichever comes first; copied states don't count as runs). When it awaited on every line, a language load could rebuild the grammar without the pass noticing.
- Limits: 32 MiB per section and per source file. A section of more than twice `TIG_SYNTAX_MAX_LINES` lines streams raw.

**The user's decision:** when a giant section needs more than the budget, tig waits instead of showing it raw. The budget went from 10 s to 45 s, which is under the client's frame deadline of 60 s.

Measured on xclank: JavaScript tokenizes at about 24k lines/s. A cold HEAD takes 27–30 s, a neighbouring commit 4–10 s, and a revisit about 0.1 s. The 13.8 MB section takes 22–25 s and about 1.1 GB of RSS; browsing holds about 650 MB. Copying states helps `extension.js` little: its grammar stack is about 120 deep, and states rarely reconverge. VS Code wouldn't tokenize `index.js` at all (its largeFileOptimizations stop at 300k lines or 20 MB).

Offered, not done:

- worker threads (A3);
- a cache-only peer for a side without rows, so that pure insertions can reuse the warm preimage;
- accounting state size per grammar (the estimate of 80 B per line is low for HTML, which takes about 320 B);
- coordinating concurrent prefetch passes on shared blobs.

Traps:

- The TypeScript grammar is pathologically slow on long string literals; use `//` comments in long-line tests.
- In `grammar_rebuild` tests, loading ruby also loads lua (ruby embeds it), so a later `ensure_lang("lua")` rebuilds nothing. Use a language that only markdown embeds, such as abap.
