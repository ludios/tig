/* Copyright (c) 2006-2026 Jonas Fonseca <jonas.fonseca@gmail.com>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of
 * the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#ifndef TIG_WRAP_H
#define TIG_WRAP_H

#include "tig/view.h"

/*
 * Wrapping of lines that are too wide for their view (the `wrap-lines`
 * option), in the views that have VIEW_WRAPPABLE.
 *
 * A view draws one `struct line` on each row of the screen, so a wrapped
 * line takes several of them, one after the other:
 *
 *  - The first row holds the whole line: all of its text and cells.  It
 *    draws only the first `wrap_at` bytes of the text.
 *  - Each later row has `wrapped` set, and holds a copy of just the piece of
 *    the line that it draws.
 *
 * Code that reads the lines of a view therefore skips the rows that have
 * `wrapped` set, and never has to join rows.  line_first_row() gives the
 * row that holds the line of any row.
 */

/* Wrap the lines of `view` for the width that its text column has now, or
 * make each line a single row again when the lines are not to be wrapped.
 * Call this after the width or an option changed, and after lines were
 * added or changed; it does nothing when the wrapping is already right.
 * Keeps the selected line selected.
 *
 * Returns true when the whole view has to be drawn again: rows were added
 * or removed, and not just for lines added since the last call.  Otherwise
 * it is enough to draw the dirty rows. */
bool wrap_view(struct view *view);

/* Have the next wrap_view() wrap all the lines of `view` again, if they are
 * wrapped now.  For when something else than the width of the view moves
 * the breaks: the tab size, say. */
void wrap_view_again(struct view *view);

/* Tell that the text of `line`, a line of `view`, has changed.  `line` must
 * be the first row of its line.  If wrap_view() has wrapped the line, or the
 * line no longer fits in one row, the next wrap_view() wraps all the lines
 * of the view again. */
void wrap_line_changed(struct view *view, struct line *line);

/* Make each line of `view` a single row again, until the next wrap_view().
 * For code that reads or changes the lines of a view row by row; only in
 * such a view may add_line_at() put a row between others.  This can't
 * fail. */
void unwrap_view(struct view *view);

#endif
/* vim: set ts=8 sw=8 noexpandtab: */
