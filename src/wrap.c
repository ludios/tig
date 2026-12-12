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

#include "tig/tig.h"
#include "tig/draw.h"
#include "tig/options.h"
#include "tig/search.h"
#include "tig/view.h"
#include "tig/wrap.h"

/* The narrowest text column in which lines are wrapped.  A row after the
 * first gives one column to the marker, and the rest must still fit a
 * double-width character. */
#define WRAP_MIN_WIDTH	3

/* The width that the lines of `view` are to be wrapped to, which is the
 * number of columns that the view has for text.  Returns 0 when the lines
 * are not to be wrapped. */
static int
wrap_wanted_width(struct view *view)
{
	struct view_column *column;
	int width = view->width;

	if (!opt_wrap_lines || !view_has_flags(view, VIEW_WRAPPABLE)) {
		return 0;
	}
	for (column = view->columns; column; column = column->next) {
		if (column->type == VIEW_COLUMN_LINE_NUMBER && !column->hidden) {
			width -= draw_lineno_width(column);
		}
	}

	return width >= WRAP_MIN_WIDTH ? width : 0;
}

/* Remove the rows after row `first`, which must all be later rows of the
 * line that row `first` holds, and make row `first` draw the whole line. */
static void
wrap_undo_line(struct view *view, size_t first)
{
	struct box *box = view->line[first].data;

	while (view->lines > first + 1) {
		struct line *row = &view->line[--view->lines];

		assert(row->wrapped);
		free(row->data);
		view->custom_lines--;
	}
	box->wrap_at = 0;
}

/* The number of bytes of the line in `line`, which holds the whole line,
 * that its first row draws when the line is wrapped to `width` columns: all
 * `length` bytes of it when the line fits in one row. */
static size_t
wrap_first_row_length(const struct line *line, size_t length, int width)
{
	const struct box *box = line->data;
	/* The graph of a log is drawn apart from the text after it, which
	 * therefore has tab stops of its own. */
	size_t graph = line->graph_indent ? MIN(get_graph_indent(box->text), length) : 0;

	return graph + utf8_wrap_length(box->text + graph, length - graph,
					width - (int) graph, width - 1, opt_tab_size);
}

/* Wrap the line in row `first` to `width` columns.  The row must be the
 * last one of `view` and hold a whole line; the rows that the line needs
 * besides it are added after it.  Returns false when out of memory, leaving
 * the line as a single row. */
static bool
wrap_line(struct view *view, size_t first, int width)
{
	struct box *box = view->line[first].data;
	enum line_type type = view->line[first].type;
	unsigned int lineno = view->line[first].lineno;
	size_t length = box_text_length(box);
	size_t pos = wrap_first_row_length(&view->line[first], length, width);
	size_t cell = 0;	/* The first cell that reaches beyond `pos`, ... */
	size_t cell_start = 0;	/* ... and the offset in the text at which it starts. */

	assert(first + 1 == view->lines);
	if (pos == length) {
		return true;
	}
	box->wrap_at = pos;

	while (pos < length) {
		size_t end = pos + utf8_wrap_length(box->text + pos, length - pos,
						    width - 1, width - 1, opt_tab_size);
		size_t cells = 0;
		size_t cells_end;
		struct line *row;
		struct box *row_box;

		while (cell_start + box->cell[cell].length <= pos) {
			cell_start += box->cell[cell++].length;
		}
		for (cells_end = cell_start; cells_end < end; cells++) {
			cells_end += box->cell[cell + cells].length;
		}

		row = add_line_at(view, view->lines, NULL, type, box_sizeof(NULL, cells, end - pos), true);
		if (!row) {
			wrap_undo_line(view, first);
			return false;
		}
		row->wrapped = 1;
		row->cleareol = 1;
		row->lineno = lineno;

		/* The row gets the cells that it has text of, with the first
		 * and the last cut down to that text. */
		row_box = row->data;
		memcpy(row_box->cell, &box->cell[cell], cells * sizeof(*box->cell));
		row_box->cells = cells;
		row_box->cell[0].length -= pos - cell_start;
		row_box->cell[cells - 1].length -= cells_end - end;
		box_text_copy(row_box, cells, box->text + pos, end - pos);

		pos = end;
	}

	return true;
}

/* Wrap the lines from row `from` on to `width` columns, or make each of
 * them a single row when `width` is 0.  Row `from` must be the first row of
 * a line.  Out of memory, lines are left as single rows, and lines that
 * can't be kept at all are dropped.
 *
 * Returns true when rows were added or removed. */
static bool
wrap_rows(struct view *view, size_t from, int width)
{
	size_t old_lines = view->lines - from;
	size_t selected = view->pos.lineno;
	bool has_selected = from <= selected && selected < view->lines;
	size_t new_selected = selected;
	bool changed = false;
	struct line *old;
	size_t i, next;

	if (!old_lines) {
		return false;
	}
	assert(!view->line[from].wrapped);

	old = malloc(old_lines * sizeof(*old));
	if (!old) {
		return false;
	}
	memcpy(old, &view->line[from], old_lines * sizeof(*old));
	view->lines = from;
	if (has_selected) {
		selected = line_first_row(&old[selected - from]) - old;
	}

	for (i = 0; i < old_lines; i = next) {
		struct box *box = old[i].data;
		bool matched = old[i].search_result;
		struct line *line;
		size_t first;

		for (next = i + 1; next < old_lines && old[next].wrapped; next++) {
			matched |= old[next].search_result;
			free(old[next].data);
			view->custom_lines--;
			changed = true;
		}

		/* Passing no size makes the new row take over the box. */
		line = add_line_at(view, view->lines, box, old[i].type, 0, false);
		if (!line) {
			free(box);
			changed = true;
			continue;
		}
		/* The row may show something else on the screen by now. */
		*line = old[i];
		line->dirty = line->cleareol = 1;
		box->wrap_at = 0;
		first = view->lines - 1;
		if (has_selected && i == selected) {
			new_selected = first;
		}

		if (width && !wrap_line(view, first, width)) {
			width = 0;
		}
		if (view->lines > first + 1) {
			changed = true;
		}

		/* Keep the search results on the rows that show them. */
		for (; matched && *view->grep && first < view->lines; first++) {
			view->line[first].search_result = view->ops->grep(view, &view->line[first]);
		}
	}
	free(old);

	if (!changed) {
		return false;
	}

	/* More rows can take more digits to number. */
	if (view->lines > from) {
		view_column_info_update(view, &view->line[view->lines - 1]);
	}
	if (has_selected) {
		/* Keep the selected line on the row of the screen that its
		 * first row was on. */
		unsigned long screen_row = selected + from > view->pos.offset
					 ? selected + from - view->pos.offset : 0;

		goto_view_line(view, new_selected > screen_row ? new_selected - screen_row : 0, new_selected);
	}
	/* The search results are numbered by row. */
	reset_search(view);

	return true;
}

bool
wrap_view(struct view *view)
{
	/* The rows from this one on were added since the last call.  When
	 * only they change, it is enough to draw the dirty rows. */
	size_t new_rows = view->wrapped_rows;
	bool changed = false;
	int width;

	if (!view_has_flags(view, VIEW_WRAPPABLE)) {
		return false;
	}

	/* The text column gets what the line-number column leaves. */
	view_column_info_refresh(view);

	/* Wrapping adds rows, more rows can widen the line-number column,
	 * and that narrows the text column: hence the loop.  The column
	 * never narrows here, so the loop ends. */
	while ((width = wrap_wanted_width(view)) != view->wrap_width ||
	       view->wrapped_rows < view->lines) {
		size_t from = width == view->wrap_width ? view->wrapped_rows : 0;

		if ((width || view->wrap_width) && wrap_rows(view, from, width) && from < new_rows) {
			changed = true;
		}
		view->wrap_width = width;
		view->wrapped_rows = view->lines;
	}

	return changed;
}

void
wrap_view_again(struct view *view)
{
	/* Lines that are not wrapped stay as they are. */
	if (view->wrap_width) {
		view->wrap_width = -1;
	}
}

void
wrap_line_changed(struct view *view, struct line *line)
{
	const struct box *box = line->data;
	size_t length = box_text_length(box);

	assert(!line->wrapped);
	/* A line that wasn't wrapped yet gets wrapped as it is now. */
	if (line - view->line >= view->wrapped_rows) {
		return;
	}
	if (box->wrap_at ||
	    (view->wrap_width > 0 && wrap_first_row_length(line, length, view->wrap_width) != length)) {
		wrap_view_again(view);
	}
}

void
unwrap_view(struct view *view)
{
	if (view->wrap_width) {
		wrap_rows(view, 0, 0);
	}
	view->wrap_width = 0;
	view->wrapped_rows = view->lines;
}

/* vim: set ts=8 sw=8 noexpandtab: */
