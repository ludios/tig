# Line wrapping

`wrap-lines` wraps every line of the text column in the diff, stage, log, blob and pager views (the views with `VIEW_WRAPPABLE`), whatever cells the line is made of. The code is `src/wrap.c`; `include/tig/wrap.h` explains the storage. `utf8_wrap_length()` in `src/string.c` picks where a row ends.

## What to know before changing it

- A view still draws one `struct line` on each screen row. The first row of a wrapped line holds the whole line (text and cells) and draws `box->wrap_at` bytes; each later row has `wrapped` set and holds a copy of its piece. So `box_text()` of a first row is the whole line, and code that walks the lines of a diff skips the rows that have `wrapped` set. `find_line_by_type()` already skips them, and `view_request()` and the `select` callbacks get the first row.
- `wrap_view()` wraps in place and does nothing when the wrapping is already right. It is called after each batch of lines read (`update_view`), at the end of `resize_display()`, and after an option changed at the prompt. Code that changes a line's text calls `wrap_line_changed()`; if that line then needs another number of rows, the whole view is wrapped again, which costs one more pass over all lines (an estimate: about 20 of the 92 ms below). In the diff view this happens when `git describe` adds a name to a "Refs:" line that then doesn't fit.
- The stage view unwraps the view around the requests that make a patch from the rows or change the rows (`stage_request`), instead of teaching that code about wrapped rows. `unwrap_view()` allocates nothing, so that this can't fail. Only in an unwrapped view may `add_line_at()` put a row between others; it asserts that.
- A row can be drawn before its line is wrapped (`pager-autoscroll` does that), so the rows that wrapping makes are marked `cleareol` as well as dirty.
- The break rule is VS Code's (`monospaceLineBreaksComputer.ts` in `~/cloned/vscode`), with one difference: a word that is too wide for a row of its own starts on the current row and is split there, where VS Code first moves it to the next row.
- The user chose the look on 2026-12-12: a `↪` marker in column 0 of each later row (`>` with `line-graphics = ascii`), and no indentation of those rows. A hanging indent like VS Code's `wrappingIndent: same` was offered and declined.
- The user has `tig.wrap-lines true` in `~/.config/git/config`, which a tigrc given through `TIGRC_USER` doesn't override. For a run without wrapping, set `GIT_CONFIG_GLOBAL=/dev/null`.

## Costs measured

Loading a 12 MB diff with 40k lines wider than 100 columns (`git show 5294f798 13f463b3 563b873b a0ad34ae ff8a7c3a`, 120 columns, 2026-12-12): 73 ms without wrapping, 92 ms with it; the wrapping that this replaced took 86 ms but skipped every highlighted line. Two things kept it at that: `wrap_view()` reports a change only for rows that were there at the last call, so that loading doesn't redraw the whole view for each batch, and `utf8_wrap_length()` returns early for a line that is too short to need a break.

## Not done

- Search highlights a match only within one row. A match that spans two rows is found, at the first row of its line, but isn't highlighted.
- `tig show +N` and the position restored after a reload are rows, not lines. `:<number>` and the blob view's line numbers are lines (`view_line_row()`).
