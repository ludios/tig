# Giant files in the syntax daemon

On 2026-11-24 the user asked for highlighting on the diffs of giant bundled JavaScript files in `~/code/crawling/claude-code-size-analysis/code-history`: `extension.js` (167k lines, 6 MB) and `webview/index.js` (330k lines, 11 MB, with one line of 27k characters). The largest file section in its 383 commits is 13.8 MB (commit c4b63c29796a).

How the daemon copes (in `tools/tig-syntax-filter/src/highlight.ts`):

- For each document, it caches the grammar state at the start of each line that it has tokenized, and the lines that it has rendered, within the cache's budget (`TIG_SYNTAX_LINE_CACHE_MB`). A retry or a deeper request resumes from the last cached state.
- `highlight_sides()` copies a state from one side to the other where the two sides' lines are aligned, have the same text and language, and start in equal states. This relies on the rule that VS Code's retokenization after an edit relies on: the same text from the same state ends in the same state.
- The side that goes first, or is alone, copies states in the same way from the last version of the file that was rendered (`last_versions`, since 2026-12-25). `align_versions()` guesses which lines correspond. Only a reference to that version is kept, because the lines of a giant file take more memory than its states; reading them again takes a fraction of a second.
- Like VS Code, it leaves lines of 20,000 or more UTF-16 units untokenized.
- `HighlightPass.store()` builds a cache entry that always fits: the longest prefix of states that fits, then as many renderings as fit beside them. When it has to cut the states short, it logs a warning that names `TIG_SYNTAX_LINE_CACHE_MB`.
- A pass checks its deadline and cancellation before every line, but it awaits only when it yields (after 128 grammar runs or 50 ms, whichever comes first; copied states don't count as runs). When it awaited on every line, a language load could rebuild the grammar without the pass noticing.
- A request for a document that another pass is already tokenizing at least as deeply waits for that pass (`passes_inflight`); a deeper request starts its own pass.
- Limits: 32 MiB per source file (`MAX_BLOB_BYTES` in `git.ts`) and, by default, 32 MiB per section (`TIG_SYNTAX_MAX_SECTION_BYTES`). A section of more than twice `TIG_SYNTAX_MAX_LINES` lines streams raw.

**The user's decision:** when a giant section needs more than the budget, wait longer before showing it raw. The budget went from 10 s to 45 s, which is under the client's frame deadline of 60 s. A side that still isn't done after 45 s is shown raw, and the next visit resumes from the cached states.

Measured on xclank: JavaScript tokenizes at about 24k lines/s. A cold HEAD takes 27–30 s, a neighbouring commit 4–10 s, and a revisit about 0.1 s. The 13.8 MB section takes 22–25 s and about 1.1 GB of RSS; browsing holds about 650 MB. Copying states helps `extension.js` little: its grammar stack is about 120 deep, and states rarely reconverge. VS Code wouldn't tokenize `index.js` at all: its largeFileOptimizations apply above 300k lines or 20 Mi UTF-16 units of text.

Offered, not done:

- worker threads (A3);
- accounting state size per grammar (the estimate of 80 B per line is low for HTML, which takes about 320 B);
- letting a deeper request join a shallower pass on the same document, instead of starting a second pass.

Traps:

- The TypeScript grammar is pathologically slow on long string literals; use `//` comments in long-line tests.
- In `grammar_rebuild` tests, loading ruby also loads lua (ruby embeds it), so a later `ensure_lang("lua")` doesn't rebuild the grammar. Use a language that only markdown embeds, such as abap.
