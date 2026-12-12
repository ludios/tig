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

	/* A graph that doesn't leave room for a character of any width has
	 * the row to itself. */
	if (graph < length && width - (int) graph < 2) {
		return graph;
	}

	return graph + utf8_wrap_length(box->text + graph, length - graph,
					width - (int) graph, width - 1, opt_tab_size);
}

/* Wrap the line in row `first` to `width` columns.  The row must be the
 * last one of `view` and hold a whole line; the rows that the line needs
 * besides it are added after it.  Returns false when out of memory; the
 * line is then left without some of its rows. */
static bool
wrap_line(struct view *view, size_t first, int width)
{
	const struct line line = view->line[first];
	struct box *box = line.data;
	size_t length = box_text_length(box);
	size_t pos = wrap_first_row_length(&line, length, width);
	size_t cell = 0;	/* The first cell that reaches beyond `pos`, once the loop below has got to it, ... */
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

		row = add_line_at(view, view->lines, NULL, line.type, box_sizeof(NULL, cells, end - pos), true);
		if (!row) {
			return false;
		}
		row->wrapped = 1;
		row->lineno = line.lineno;
		/* The row may show something else on the screen by now. */
		row->cleareol = 1;
		/* wrap_rows() looks at each row of a line that has a search
		 * result. */
		row->search_result = line.search_result;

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

/* Make each line from row `from` on a single row again: remove the later
 * rows of each line, and let its first row draw all of it.  Row `from`, if
 * there is one, must be the first row of a line.  This doesn't allocate
 * anything, so it can't fail.  A search result on a removed row passes to
 * the first row of its line.
 *
 * `*followed` is the index of the first row of some line, or SIZE_MAX for
 * none; it is set to the index that the row has afterwards.
 *
 * Returns the number of rows removed. */
static size_t
wrap_remove_rows(struct view *view, size_t from, size_t *followed)
{
	size_t follow = *followed;
	size_t kept = from;
	size_t removed;
	size_t row;

	assert(from >= view->lines || !view->line[from].wrapped);

	for (row = from; row < view->lines; row++) {
		struct line *line = &view->line[row];
		struct box *box = line->data;

		if (line->wrapped) {
			view->line[kept - 1].search_result |= line->search_result;
			free(box);
			view->custom_lines--;
			continue;
		}
		if (row == follow) {
			*followed = kept;
		}
		box->wrap_at = 0;
		view->line[kept++] = *line;
	}
	removed = view->lines - kept;
	view->lines = kept;

	return removed;
}

/* Wrap each line from row `from` on to `width` columns.  There must be
 * such rows, and each of them must hold a whole line.
 *
 * `*followed` is the index of one of the rows, or SIZE_MAX for none; it is
 * set to the index that the row has afterwards.
 *
 * Returns false when out of memory; some lines are then left without rows
 * that they need. */
static bool
wrap_add_rows(struct view *view, size_t from, int width, size_t *followed)
{
	size_t follow = *followed;
	size_t count = view->lines - from;
	struct line *lines = malloc(count * sizeof(*lines));
	bool ok = true;
	size_t i;

	assert(count > 0);
	if (!lines) {
		return false;
	}
	memcpy(lines, &view->line[from], count * sizeof(*lines));
	view->lines = from;

	for (i = 0; i < count; i++) {
		/* With a size of 0, the new row takes over the box.  That
		 * only needs room in the array of rows, and tig exits when
		 * it can't get that. */
		struct line *line = add_line_at(view, view->lines, lines[i].data, lines[i].type, 0, false);
		size_t row = view->lines - 1;

		assert(line && !lines[i].wrapped);
		*line = lines[i];
		/* The row may show something else on the screen by now. */
		line->dirty = line->cleareol = 1;
		if (from + i == follow) {
			*followed = row;
		}
		if (ok && !wrap_line(view, row, width)) {
			ok = false;
		}
	}
	free(lines);

	return ok;
}

/* The number of bytes of its line that the row `line` draws. */
static size_t
wrap_row_length(const struct line *line)
{
	const struct box *box = line->data;

	return box->wrap_at ? box->wrap_at : box_text_length(box);
}

/* Wrap the lines from row `from` on to `*width` columns, or make each of
 * them a single row when `*width` is 0, which can't fail.  Row `from` must
 * be the first row of a line.  The selection stays on the text that it is
 * on: on the row that has the first byte of the selected row.
 *
 * Out of memory, every line of the view is made a single row instead, and
 * `*width` is set to 0.
 *
 * Returns true when rows were added or removed. */
static bool
wrap_rows(struct view *view, size_t from, int *width)
{
	size_t selected = view->pos.lineno;
	bool has_selected = selected < view->lines;
	size_t followed = SIZE_MAX;	/* The first row of the selected line. */
	size_t selected_byte = 0;	/* The byte of that line at which the selected row begins. */
	size_t removed;
	size_t unwrapped_rows;
	bool changed;
	size_t row;

	if (from >= view->lines) {
		return false;
	}
	if (has_selected) {
		const struct line *line = line_first_row(&view->line[selected]);

		followed = line - view->line;
		for (; line < &view->line[selected]; line++) {
			selected_byte += wrap_row_length(line);
		}
	}

	removed = wrap_remove_rows(view, from, &followed);
	unwrapped_rows = view->lines;
	if (*width && !wrap_add_rows(view, from, *width, &followed)) {
		from = 0;
		wrap_remove_rows(view, from, &followed);
		*width = 0;
		changed = true;
	} else {
		changed = removed > 0 || view->lines != unwrapped_rows;
	}
	if (!changed) {
		return false;
	}

	/* A search result belongs on the rows that show it.  Each row of a
	 * line that had one is marked. */
	for (row = from; *view->grep && row < view->lines; row++) {
		struct line *line = &view->line[row];

		if (line->search_result) {
			line->search_result = view->ops->grep(view, line);
		}
	}
	/* The search results are numbered by row. */
	reset_search(view);

	if (has_selected) {
		/* Select the row that now has the byte at which the selected
		 * row began, on the same row of the screen. */
		unsigned long screen_row = selected > view->pos.offset ? selected - view->pos.offset : 0;

		row = followed;
		while (row + 1 < view->lines && view->line[row + 1].wrapped &&
		       selected_byte >= wrap_row_length(&view->line[row])) {
			selected_byte -= wrap_row_length(&view->line[row]);
			row++;
		}
		goto_view_line(view, row > screen_row ? row - screen_row : 0, row);
	}

	return true;
}

bool
wrap_view(struct view *view)
{
	/* The rows from this one on were added since the last call.  When
	 * only they change, it is enough to draw the dirty rows. */
	size_t new_rows = view->wrapped_rows;
	int wanted_width;
	int width;
	size_t from;
	bool changed;

	if (!view_has_flags(view, VIEW_WRAPPABLE)) {
		return false;
	}

	/* The text column gets what the line-number column leaves. */
	view_column_info_refresh(view);
	width = wanted_width = wrap_wanted_width(view);

	/* The lines that are wrapped already stay as they are, unless
	 * something that moves the breaks has changed. */
	from = width == view->wrap_width && opt_tab_size == view->wrap_tab_size ? view->wrapped_rows : 0;
	changed = (width || view->wrap_width)
		&& wrap_rows(view, from, &width)
		&& (from < new_rows || width != wanted_width);

	/* Out of memory, `width` is 0 now, which makes the next call wrap
	 * all the lines again. */
	view->wrap_width = width;
	view->wrap_tab_size = opt_tab_size;
	view->wrapped_rows = view->lines;

	return changed;
}

void
wrap_line_changed(struct view *view, struct line *line)
{
	const struct box *box;
	size_t length;

	assert(view_has_line(view, line) && !line->wrapped);
	/* wrap_view() has not seen the line yet, and will take it as it is. */
	if (line - view->line >= view->wrapped_rows) {
		return;
	}
	box = line->data;
	length = box_text_length(box);
	if (box->wrap_at ||
	    (view->wrap_width > 0 && wrap_first_row_length(line, length, view->wrap_width) != length)) {
		/* This is not the width of any view. */
		view->wrap_width = -1;
	}
}

void
unwrap_view(struct view *view)
{
	int width = 0;

	if (view->wrap_width) {
		wrap_rows(view, 0, &width);
	}
	view->wrap_width = 0;
	view->wrapped_rows = view->lines;
}

/* vim: set ts=8 sw=8 noexpandtab: */
