# Line wrapping

`wrap-lines` wraps the lines of the text column in the diff, stage, log, blob and pager views (the views with `VIEW_WRAPPABLE`), whatever cells a line is made of. The code is `src/wrap.c`; `include/tig/wrap.h` explains the storage. `utf8_wrap_length()` in `src/string.c` picks where a row ends. Lines are not wrapped in a text column narrower than 3 columns.

## What to know before changing it

- A view still draws one `struct line` on each screen row. The first row of a wrapped line holds the whole line (text and cells) and draws `box->wrap_at` bytes; each later row has `wrapped` set and holds a copy of its piece. So `box_text()` of a first row is the whole line, and code that walks the lines of a diff skips the rows that have `wrapped` set. `find_line_by_type()` already skips them, and `view_request()` and the `select` callbacks get the first row.
- `wrap_view()` wraps in place and returns at once when the wrapping is already right. It is called after each batch of lines read (`update_view`), at the end of `resize_display()`, after a `:toggle` or `:set`, and by `pager-autoscroll` for each line. It compares the width of the text column and the tab size with those it last wrapped for.
- Code that changes a line's text calls `wrap_line_changed()`. If that line then needs another number of rows, the whole view is wrapped again, which costs one more pass over all lines. In the diff view this happens when `git describe` adds a name to a "Refs:" line that then doesn't fit.
- The line-number column of these views numbers lines, and is as wide as the largest line number needs (`view_column_info_update`). If it were as wide as the number of rows needs, wrapping would narrow the text column, and `wrap_view()` would need a loop.
- The stage view makes its patches by going from line to line (`stage_next_line`). Only splitting a chunk unwraps the view, because that code changes and inserts rows; `add_line_at()` asserts that a row is put between others only in an unwrapped view. `unwrap_view()` doesn't allocate, so it can't fail.
- A prompt handles a resize of the terminal, which rebuilds the rows. A `struct line *` held across a prompt is stale afterwards; `stage_revert()` looks its chunk up again.
- Each row is searched as the piece that it draws, with `REG_NOTBOL` and `REG_NOTEOL` where the line is broken, so that `^` and `$` only match at the ends of the line (`grep_wrapped_row` in `src/view.c`).
- Out of memory, every line is left as a single row, `wrap_width` is 0, and the next `wrap_view()` tries again.

## Decisions

- The user chose the look on 2026-12-12: a `↪` marker at the start of the text of each later row, and those rows are not indented. A hanging indent like VS Code's `wrappingIndent: same` was offered and declined. The marker is `>` with `line-graphics = ascii`, and when the terminal's character set is not UTF-8.
- The break rule is the one of VS Code's `monospaceLineBreaksComputer.ts` (in `~/cloned/vscode`) with its default break characters, with these differences: a word that is too wide for a row of its own starts on the current row and is split there, where VS Code first moves it to the next row; spaces and tabs that don't fit stay at the end of their row and are clipped, where VS Code lets them begin the next row; widths come from `utf8_decode_drawn()`, as for all drawing in tig.
- The user has `tig.wrap-lines true` in `~/.config/git/config`, which a tigrc given through `TIGRC_USER` doesn't override. For a run that must ignore it, set `GIT_CONFIG_GLOBAL=/dev/null`.

## Costs measured

`doc/slop/` has no benchmark for this; the numbers are from one run on xclank on 2026-12-12. Under `script -qec`, with `TIG_SCRIPT` naming a file that contains `:quit`, at 120 columns, tig loaded `git show 5294f798db19 13f463b34444 563b873be8cf a0ad34aec1be ff8a7c3a85ca` (12 MB, 40k lines wider than 100 columns) in 69 ms without wrapping and in 93 ms with it. The wrapping that this replaced took 82 ms, but skipped every line that had escapes. Two things keep the cost there: `wrap_view()` reports a change only for rows that were there at the last call, so that loading doesn't redraw the whole view for each batch, and `utf8_wrap_length()` returns early for a line that is too short to need a break.

## Not done

- Search highlights a match only within one row. A match that spans two rows is found, at the first row of its line, unless the search also matches within a later row of that line; it isn't highlighted.
- The selection stays on its text when lines are wrapped again, but it can end up one row off within its line after the width went back and forth, because each wrap starts from the first byte of the selected row.
- `tig show +N` and the position restored after a reload are rows, not lines. `:<number>`, `%(lineno)` and the blob view's line numbers are lines (`view_line_row()` turns the number of a line into its row). The "Line N matches" message of a search counts rows.
- Horizontal scrolling still shifts every row of a wrapped line.
- `commit-title-overflow` colours only the first row of a wrapped commit title.
- In the log view with a graph, later rows don't continue the graph.
- Split and maximize still reload the diff, stage and log views under a vertical split (`VIEW_FLEX_WIDTH`), now only to get a diff stat for the new width.
