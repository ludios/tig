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
#include "tig/util.h"
#include "tig/graph.h"
#include "compat/hashtab.h"

/* What a symbol looks like.  The commits come first: they don't have a
 * color of their own. */
enum graph_glyph {
	GRAPH_COMMIT,
	GRAPH_COMMIT_BOUNDARY,
	GRAPH_COMMIT_INITIAL,
	GRAPH_COMMIT_MERGE,
	GRAPH_BLANK,
	GRAPH_CROSS_MERGE,
	GRAPH_CROSS_OVER,
	GRAPH_FORKS,
	GRAPH_HORIZONTAL_BAR,
	GRAPH_MERGE,
	GRAPH_MULTI_BRANCH,
	GRAPH_MULTI_MERGE,
	GRAPH_TURN_DOWN,
	GRAPH_TURN_DOWN_CROSS_OVER,
	GRAPH_TURN_LEFT,
	GRAPH_VERTICAL_BAR,
	GRAPH_VERTICAL_MERGE,
	GRAPH_GLYPHS,
};

/* A glyph and its color.  The main view keeps one of these for each lane
 * of each commit, which are a thousand for a commit of nixpkgs, so they
 * must be small. */
struct graph_symbol {
	unsigned char code;		/* See graph_make_symbol(). */
};

/* What is known about a column when its symbol is made. */
struct graph_cell {
	int color;

	bool commit;
	bool boundary;
	bool initial;
	bool merge;

	bool continued_down;
	bool continued_up;
	bool continued_right;
	bool continued_left;
	bool continued_up_left;

	bool parent_down;
	bool parent_right;

	bool below_commit;
	bool flanked;
	bool next_right;
	bool matches_commit;

	bool shift_left;
	bool continue_shift;
	bool below_shift;

	bool new_column;
	bool empty;
};

/* A commit ID that the graph has seen.  There is one of these for each ID,
 * so that IDs can be compared by pointer. */
struct graph_id {
	int color;			/* The color of its lanes, or -1 when it has none. */

	/* Where graph_generate_symbols() last saw it, on its way ... */
	int prev_left;			/* to the right through prev_row, or -1. */
	int left;			/* to the right through row, or -1. */
	int right;			/* back to the left through row, or W. */
	int next_right;			/* back to the left through next_row, or W. */

	char rev[];			/* The SHA1. */
};

struct graph_column {
	struct graph_id *id;		/* The parent, or NULL when the column is empty. */
	bool boundary;			/* Whether the commit that added the column is a boundary commit. */
	bool shift_left;		/* Whether the lane moved to the left in this row. */
};

struct graph_row {
	size_t size;
	struct graph_column *columns;
};

struct graph_v2 {
	struct graph api;
	struct graph_row row;
	struct graph_row parents;
	struct graph_row prev_row;
	struct graph_row next_row;
	size_t position;
	size_t prev_position;
	struct graph_id *id;
	struct graph_id *empty;		/* What the empty columns have in common: a color and a position. */
	htab_t ids;			/* All struct graph_id by their revs. */
	size_t colors[GRAPH_COLORS];	/* How many ids have each color. */
	struct graph_cell *cells;	/* Scratch space of graph_generate_symbols(). */
	size_t cells_size;		/* How many columns it has room for. */
	bool has_parents;
	bool is_boundary;
};

DEFINE_ALLOCATOR(realloc_graph_columns, struct graph_column, 32)
DEFINE_ALLOCATOR(realloc_graph_symbols, struct graph_symbol, 1)
DEFINE_ALLOCATOR(realloc_graph_cells, struct graph_cell, 32)

static int
graph_id_eq(const void *entry, const void *element)
{
	const struct graph_id *id = entry;

	return !strcmp(id->rev, element);
}

static hashval_t
graph_id_hash(const void *entry)
{
	const struct graph_id *id = entry;

	return htab_hash_string(id->rev);
}

/* The graph's one struct graph_id for `rev`. */
static struct graph_id *
graph_get_id(struct graph_v2 *graph, const char *rev)
{
	void **slot;

	if (!graph->ids) {
		graph->ids = htab_create_alloc(500, graph_id_hash, graph_id_eq, free, calloc, free);
		if (!graph->ids) {
			die("Failed to allocate graph IDs");
		}
		graph->empty = graph_get_id(graph, "");
	}

	slot = htab_find_slot_with_hash(graph->ids, rev, htab_hash_string(rev), INSERT);
	if (slot && !*slot) {
		size_t size = strlen(rev) + 1;
		struct graph_id *id = malloc(sizeof(*id) + size);

		if (id) {
			id->color = -1;
			memcpy(id->rev, rev, size);
		}
		*slot = id;
	}
	if (!slot || !*slot) {
		die("Failed to allocate a graph ID");
	}

	return *slot;
}

/* The color of the lanes of `id`: the least used one if it has none yet. */
static int
graph_get_color(struct graph_v2 *graph, struct graph_id *id)
{
	if (id->color < 0) {
		int i;

		id->color = 0;
		for (i = 1; i < ARRAY_SIZE(graph->colors); i++) {
			if (graph->colors[i] < graph->colors[id->color]) {
				id->color = i;
			}
		}
		graph->colors[id->color]++;
	}

	return id->color;
}

/* Let the color of `id` go, if it has one. */
static void
graph_release_color(struct graph_v2 *graph, struct graph_id *id)
{
	if (id->color >= 0) {
		assert(graph->colors[id->color] > 0);
		graph->colors[id->color]--;
		id->color = -1;
	}
}

static void
graph_row_free(struct graph_row *row)
{
	free(row->columns);
	memset(row, 0, sizeof(*row));
}

/* Free what only the rows to come would need, leaving an empty graph
 * behind.  Safe to call more than once. */
static void
done_graph_rendering(struct graph *graph_ref)
{
	struct graph_v2 *graph = graph_ref->private;

	graph_row_free(&graph->prev_row);
	graph_row_free(&graph->row);
	graph_row_free(&graph->next_row);
	graph_row_free(&graph->parents);
	free(graph->cells);
	graph->cells = NULL;
	graph->cells_size = 0;
	if (graph->ids) {
		htab_delete(graph->ids);
	}
	graph->ids = NULL;
	graph->id = graph->empty = NULL;
	memset(graph->colors, 0, sizeof(graph->colors));
}

static void
done_graph(struct graph *graph_ref)
{
	done_graph_rendering(graph_ref);
	free(graph_ref->private);
}

#define graph_column_has_commit(col) ((col)->id)

static size_t
graph_find_column_by_id(struct graph_row *row, const struct graph_id *id)
{
	size_t free_column = row->size;
	size_t i;

	for (i = 0; i < row->size; i++) {
		if (!graph_column_has_commit(&row->columns[i]) && free_column == row->size)
			free_column = i;
		else if (row->columns[i].id == id)
			return i;
	}

	return free_column;
}

static size_t
graph_find_free_column(struct graph_row *row)
{
	size_t i;

	for (i = 0; i < row->size; i++) {
		if (!graph_column_has_commit(&row->columns[i]))
			return i;
	}

	return row->size;
}

static struct graph_column *
graph_insert_column(struct graph_v2 *graph, struct graph_row *row, size_t pos, struct graph_id *id)
{
	struct graph_column *column;

	if (!realloc_graph_columns(&row->columns, row->size, 1))
		return NULL;

	column = &row->columns[pos];
	if (pos < row->size) {
		memmove(column + 1, column, sizeof(*column) * (row->size - pos));
	}

	row->size++;
	memset(column, 0, sizeof(*column));
	column->id = id;
	column->boundary = graph->is_boundary;

	return column;
}

static bool
graph_add_parent(struct graph *graph_ref, const char *parent)
{
	struct graph_v2 *graph = graph_ref->private;

	if (graph->has_parents)
		return true;
	return graph_insert_column(graph, &graph->parents, graph->parents.size,
				   parent ? graph_get_id(graph, parent) : NULL) != NULL;
}

static bool
graph_needs_expansion(struct graph_v2 *graph)
{
	return graph->position + graph->parents.size > graph->row.size;
}

static bool
graph_expand(struct graph_v2 *graph)
{
	while (graph_needs_expansion(graph)) {
		if (!graph_insert_column(graph, &graph->prev_row, graph->prev_row.size, NULL))
			return false;

		if (!graph_insert_column(graph, &graph->row, graph->row.size, NULL))
			return false;

		if (!graph_insert_column(graph, &graph->next_row, graph->next_row.size, NULL))
			return false;
	}

	return true;
}

static bool
graph_needs_collapsing(struct graph_v2 *graph)
{
	return graph->row.size > 1
	    && !graph_column_has_commit(&graph->row.columns[graph->row.size - 1]);
}

static bool
graph_collapse(struct graph_v2 *graph)
{
	while (graph_needs_collapsing(graph)) {
		graph->prev_row.size--;
		graph->row.size--;
		graph->next_row.size--;
	}

	return true;
}

static void
graph_row_clear_commit(struct graph_row *row, const struct graph_id *id)
{
	int i;

	for (i = 0; i < row->size; i++) {
		if (row->columns[i].id == id) {
			row->columns[i].id = NULL;
		}
	}
}

static void
graph_insert_parents(struct graph_v2 *graph)
{
	struct graph_row *prev_row = &graph->prev_row;
	struct graph_row *row = &graph->row;
	struct graph_row *next_row = &graph->next_row;
	struct graph_row *parents = &graph->parents;
	int i;

	for (i = 0; i < parents->size; i++) {
		struct graph_column *new = &parents->columns[i];

		if (graph_column_has_commit(new)) {
			size_t match = graph_find_free_column(next_row);

			if (match == next_row->size && graph_column_has_commit(&next_row->columns[next_row->size - 1])) {
				graph_insert_column(graph, next_row, next_row->size, new->id);
				graph_insert_column(graph, row, row->size, NULL);
				graph_insert_column(graph, prev_row, prev_row->size, NULL);
			} else {
				next_row->columns[match] = *new;
			}
		}
	}
}

static bool
commit_is_in_row(const struct graph_id *id, struct graph_row *row)
{
	int i;

	for (i = 0; i < row->size; i++) {
		if (!graph_column_has_commit(&row->columns[i]))
			continue;

		if (id == row->columns[i].id)
			return true;
	}
	return false;
}

static void
graph_remove_collapsed_columns(struct graph_v2 *graph)
{
	struct graph_row *row = &graph->next_row;
	int i;

	for (i = row->size - 1; i > 0; i--) {
		if (i == graph->position)
			continue;

		if (i == graph->position + 1)
			continue;

		if (row->columns[i].id == graph->id)
			continue;

		if (row->columns[i].id != row->columns[i - 1].id)
			continue;

		if (commit_is_in_row(row->columns[i].id, &graph->parents) && !graph_column_has_commit(&graph->prev_row.columns[i]))
			continue;

		if (row->columns[i - 1].id != graph->prev_row.columns[i - 1].id || graph->prev_row.columns[i - 1].shift_left) {
			if (i + 1 >= row->size)
				memset(&row->columns[i], 0, sizeof(row->columns[i]));
			else
				row->columns[i] = row->columns[i + 1];
		}
	}
}

static void
graph_fill_empty_columns(struct graph_v2 *graph)
{
	struct graph_row *row = &graph->next_row;
	int i;

	for (i = row->size - 2; i >= 0; i--) {
		if (!graph_column_has_commit(&row->columns[i])) {
			row->columns[i] = row->columns[i + 1];
		}
	}
}

static void
graph_generate_next_row(struct graph_v2 *graph)
{
	graph_row_clear_commit(&graph->next_row, graph->id);
	graph_insert_parents(graph);
	graph_remove_collapsed_columns(graph);
	graph_fill_empty_columns(graph);
}

static int
commits_in_row(struct graph_row *row)
{
	int count = 0;
	int i;

	for (i = 0; i < row->size;i++) {
		if (graph_column_has_commit(&row->columns[i]))
			count++;
	}

	return count;
}

static void
graph_commit_next_row(struct graph_v2 *graph)
{
	int i;

	for (i = 0; i < graph->row.size; i++) {
		graph->prev_row.columns[i] = graph->row.columns[i];

		if (i == graph->position && commits_in_row(&graph->parents) > 0)
			graph->prev_row.columns[i] = graph->next_row.columns[i];

		if (!graph_column_has_commit(&graph->prev_row.columns[i]))
			graph->prev_row.columns[i] = graph->next_row.columns[i];

		graph->row.columns[i] = graph->next_row.columns[i];
	}

	graph->prev_position = graph->position;
}

static bool
continued_down(struct graph_row *row, struct graph_row *next_row, int pos)
{
	if (row->columns[pos].id != next_row->columns[pos].id)
		return false;

	if (row->columns[pos].shift_left)
		return false;

	return true;
}

static bool
below_commit(int pos, struct graph_v2 *graph)
{
	if (pos != graph->prev_position)
		return false;

	if (graph->row.columns[pos].id != graph->prev_row.columns[pos].id)
		return false;

	return true;
}

/* The id of `column`, with one that all empty columns share. */
static struct graph_id *
graph_column_id(struct graph_v2 *graph, const struct graph_column *column)
{
	return graph_column_has_commit(column) ? column->id : graph->empty;
}

static bool
graph_cell_forks(const struct graph_cell *cell)
{
	if (!cell->continued_down)
		return false;

	if (!cell->continued_right)
		return false;

	if (!cell->continued_up)
		return false;

	return true;
}

static bool
graph_cell_cross_merge(const struct graph_cell *cell)
{
	return cell->merge
	    && cell->parent_down
	    && cell->continued_up
	    && cell->continued_left
	    && cell->continued_right
	    && !cell->empty
	    && !cell->next_right
	    && !(cell->shift_left && cell->continued_up_left);
}

static bool
graph_cell_vertical_merge(const struct graph_cell *cell)
{
	return cell->merge
	    && cell->parent_down
	    && cell->continued_up
	    && cell->continued_left
	    && !cell->continued_right
	    && cell->matches_commit
	    && !cell->empty
	    && !cell->next_right
	    && !(cell->shift_left && cell->continued_up_left);
}

static bool
graph_cell_cross_over(const struct graph_cell *cell)
{
	if (cell->empty)
		return false;

	if (!cell->continued_down)
		return false;

	if (!cell->continued_up && !cell->new_column && !cell->below_commit)
		return false;

	if (cell->shift_left)
		return false;

	if (cell->parent_right && cell->merge)
		return true;

	if (cell->flanked)
		return true;

	return false;
}

static bool
graph_cell_turn_left(const struct graph_cell *cell)
{
	if (cell->matches_commit && cell->continued_right && !cell->continued_down)
		return false;

	if (cell->continue_shift)
		return false;

	if (cell->continued_up || cell->new_column || cell->below_commit) {
		if (cell->matches_commit)
			return true;

		if (cell->shift_left)
			return true;
	}

	return false;
}

static bool
graph_cell_turn_down_cross_over(const struct graph_cell *cell)
{
	if (!cell->continued_down)
		return false;

	if (!cell->continued_right)
		return false;

	if (!cell->parent_right && !cell->flanked)
		return false;

	if (cell->flanked)
		return true;

	if (cell->merge)
		return true;

	return false;
}

static bool
graph_cell_turn_down(const struct graph_cell *cell)
{
	if (!cell->continued_down)
		return false;

	if (!cell->continued_right)
		return false;

	return true;
}

static bool
graph_cell_merge(const struct graph_cell *cell)
{
	if (cell->continued_down)
		return false;

	if (!cell->parent_down)
		return false;

	if (cell->parent_right)
		return false;

	if (cell->continued_right)
		return false;

	return true;
}

static bool
graph_cell_multi_merge(const struct graph_cell *cell)
{
	if (!cell->parent_down)
		return false;

	if (!cell->parent_right && !cell->continued_right)
		return false;

	return true;
}

static bool
graph_cell_vertical_bar(const struct graph_cell *cell)
{
	if (cell->empty)
		return false;

	if (cell->shift_left)
		return false;

	if (!cell->continued_down)
		return false;

	if (cell->continued_up)
		return true;

	if (cell->parent_right)
		return false;

	if (cell->flanked)
		return false;

	if (cell->continued_right)
		return false;

	return true;
}

static bool
graph_cell_horizontal_bar(const struct graph_cell *cell)
{
	if (!cell->next_right)
		return false;

	if (cell->shift_left)
		return true;

	if (cell->continued_down)
		return false;

	if (!cell->parent_right && !cell->continued_right)
		return false;

	if ((cell->continued_up && !cell->continued_up_left))
		return false;

	if (!cell->below_commit)
		return true;

	return false;
}

static bool
graph_cell_multi_branch(const struct graph_cell *cell)
{
	if (cell->continued_down)
		return false;

	if (!cell->continued_right)
		return false;

	if (cell->below_shift)
		return false;

	if (cell->continued_up || cell->new_column || cell->below_commit) {
		if (cell->matches_commit)
			return true;

		if (cell->shift_left)
			return true;
	}

	return false;
}

static enum graph_glyph
graph_cell_glyph(const struct graph_cell *cell)
{
	if (cell->commit) {
		if (cell->boundary)
			return GRAPH_COMMIT_BOUNDARY;
		if (cell->initial)
			return GRAPH_COMMIT_INITIAL;
		if (cell->merge)
			return GRAPH_COMMIT_MERGE;
		return GRAPH_COMMIT;
	}

	if (graph_cell_cross_merge(cell))
		return GRAPH_CROSS_MERGE;

	if (graph_cell_vertical_merge(cell))
		return GRAPH_VERTICAL_MERGE;

	if (graph_cell_cross_over(cell))
		return GRAPH_CROSS_OVER;

	if (graph_cell_vertical_bar(cell))
		return GRAPH_VERTICAL_BAR;

	if (graph_cell_turn_left(cell))
		return GRAPH_TURN_LEFT;

	if (graph_cell_multi_branch(cell))
		return GRAPH_MULTI_BRANCH;

	if (graph_cell_horizontal_bar(cell))
		return GRAPH_HORIZONTAL_BAR;

	if (graph_cell_forks(cell))
		return GRAPH_FORKS;

	if (graph_cell_turn_down_cross_over(cell))
		return GRAPH_TURN_DOWN_CROSS_OVER;

	if (graph_cell_turn_down(cell))
		return GRAPH_TURN_DOWN;

	if (graph_cell_merge(cell))
		return GRAPH_MERGE;

	if (graph_cell_multi_merge(cell))
		return GRAPH_MULTI_MERGE;

	return GRAPH_BLANK;
}

/* The symbol for `glyph` in `color`, which commits ignore. */
static struct graph_symbol
graph_make_symbol(enum graph_glyph glyph, int color)
{
	struct graph_symbol symbol;

	assert(0 <= color && color < GRAPH_COLORS);
	assert(GRAPH_BLANK + (GRAPH_GLYPHS - GRAPH_BLANK) * GRAPH_COLORS <= UCHAR_MAX + 1);
	symbol.code = glyph < GRAPH_BLANK ? glyph
		    : GRAPH_BLANK + (glyph - GRAPH_BLANK) * GRAPH_COLORS + color;

	return symbol;
}

static enum graph_glyph
graph_symbol_glyph(const struct graph_symbol *symbol)
{
	return symbol->code < GRAPH_BLANK ? symbol->code
	     : GRAPH_BLANK + (symbol->code - GRAPH_BLANK) / GRAPH_COLORS;
}

static int
graph_symbol_color(const struct graph_symbol *symbol)
{
	return symbol->code < GRAPH_BLANK ? GRAPH_COMMIT_COLOR
	     : (symbol->code - GRAPH_BLANK) % GRAPH_COLORS;
}

/* Append the symbols of `row` to `canvas`, and set the shift_left of row's
 * columns.  What a symbol looks like depends on which other columns have
 * the same id: one walk through the rows to the right finds those on the
 * left of each column, and one back to the left those on its right.
 * Empty columns count as having the same id. */
static void
graph_generate_symbols(struct graph_v2 *graph, struct graph_canvas *canvas)
{
	struct graph_row *prev_row = &graph->prev_row;
	struct graph_row *row = &graph->row;
	struct graph_row *next_row = &graph->next_row;
	struct graph_row *parents = &graph->parents;
	int commits = commits_in_row(parents);
	int size = row->size;
	int commit_pos = graph->position;
	int commit_first = size;	/* First column of row with the commit's id. */
	int commit_last = -1;		/* Last column of row with the commit's id. */
	int new_parent_last = -1;	/* Last column that turns into a parent in next_row. */
	int pos;

	assert(prev_row->size == size);
	assert(next_row->size == size);
	assert(0 <= commit_pos && commit_pos < size);

	if (graph->cells_size < size) {
		if (!realloc_graph_cells(&graph->cells, graph->cells_size, size - graph->cells_size)) {
			die("Failed to allocate graph cells");
		}
		graph->cells_size = size;
	}
	if (!realloc_graph_symbols(&canvas->symbols, canvas->size, size)) {
		die("Failed to allocate graph symbols");
	}
	canvas->is_merge = commits > 1;

	for (pos = 0; pos < size; pos++) {
		struct graph_id *id = graph_column_id(graph, &row->columns[pos]);

		graph_column_id(graph, &prev_row->columns[pos])->prev_left = -1;
		graph_column_id(graph, &next_row->columns[pos])->next_right = size;
		id->prev_left = id->left = -1;
		id->right = size;
	}

	for (pos = 0; pos < size; pos++) {
		struct graph_column *column = &row->columns[pos];
		const struct graph_column *prev = &prev_row->columns[pos];
		const struct graph_column *next = &next_row->columns[pos];
		struct graph_id *id = graph_column_id(graph, column);
		struct graph_id *prev_id = graph_column_id(graph, prev);
		struct graph_cell *cell = &graph->cells[pos];

		cell->empty = !graph_column_has_commit(column);
		cell->matches_commit = column->id == graph->id;
		cell->continued_up = continued_down(prev_row, row, pos);
		cell->continued_down = column->id == next->id;
		cell->continued_left = !cell->empty && id->left >= (pos < commit_pos ? 0 : commit_pos);
		cell->continued_up_left = graph_column_has_commit(prev) && prev_id->prev_left >= 0;
		cell->parent_down = commit_is_in_row(next->id, parents);
		cell->color = graph_get_color(graph, cell->empty ? graph_column_id(graph, next) : id);

		/* The lane moves to the left when the nearest column of its
		 * on the left didn't continue down from prev_row. */
		column->shift_left = !cell->empty && id->left >= 0 && !graph->cells[id->left].continued_up;

		if (cell->matches_commit) {
			commit_first = MIN(commit_first, pos);
			commit_last = pos;
		}
		if (cell->parent_down && !cell->continued_down) {
			new_parent_last = pos;
		}
		prev_id->prev_left = id->left = pos;
	}

	canvas->size += size;
	for (pos = size - 1; pos >= 0; pos--) {
		const struct graph_column *column = &row->columns[pos];
		const struct graph_column *prev = &prev_row->columns[pos];
		const struct graph_column *next = &next_row->columns[pos];
		struct graph_id *id = graph_column_id(graph, column);
		struct graph_id *next_id = graph_column_id(graph, next);
		struct graph_cell *cell = &graph->cells[pos];

		cell->commit = pos == commit_pos;
		cell->boundary = next->boundary;
		cell->initial = commits < 1;
		cell->merge = commits > 1;

		cell->continued_right = id->right < (pos < commit_pos ? commit_pos : size);
		cell->next_right = next_id->next_right < size;
		cell->parent_right = pos > commit_pos && pos < new_parent_last;
		cell->below_commit = below_commit(pos, graph);
		cell->flanked = pos < commit_pos ? commit_first < pos : commit_last > pos;

		cell->shift_left = column->shift_left;
		cell->continue_shift = pos + 1 < size && column[1].shift_left;
		cell->below_shift = prev->shift_left;
		cell->new_column = !graph_column_has_commit(prev) || id->prev_left < pos;

		canvas->symbols[canvas->size - size + pos] = graph_make_symbol(graph_cell_glyph(cell), cell->color);
		id->right = next_id->next_right = pos;
	}

	graph_release_color(graph, graph->id);
}

static bool
graph_render_parents(struct graph *graph_ref, struct graph_canvas *canvas)
{
	struct graph_v2 *graph = graph_ref->private;

	if (graph->parents.size == 0 &&
	    !graph_add_parent(graph_ref, NULL))
		return false;

	if (!graph_expand(graph))
		return false;

	graph_generate_next_row(graph);
	graph_generate_symbols(graph, canvas);
	graph_commit_next_row(graph);

	graph->parents.size = graph->position = 0;

	if (!graph_collapse(graph))
		return false;

	return true;
}

static bool
graph_add_commit(struct graph *graph_ref, struct graph_canvas *canvas,
		 const char *id, const char *parents, bool is_boundary)
{
	struct graph_v2 *graph = graph_ref->private;
	int has_parents = 0;

	graph->id = graph_get_id(graph, id);
	graph->position = graph_find_column_by_id(&graph->row, graph->id);
	graph->is_boundary = is_boundary;
	graph->has_parents = false;

	while ((parents = strchr(parents, ' '))) {
		char parent[SIZEOF_REV] = {0};
		parents++;
		string_copy_rev(parent, parents);
		if (!graph_add_parent(graph_ref, *parent ? parent : NULL))
			return false;
		has_parents++;
	}

	graph->has_parents = has_parents > 0;

	return true;
}

/* The chars of each glyph. */
static const struct {
	const char *utf8;
	const char *ascii;
} graph_glyphs[GRAPH_GLYPHS] = {
	[GRAPH_COMMIT]			= { " ∙", " *" },
	[GRAPH_COMMIT_BOUNDARY]		= { " ◯", " o" },
	[GRAPH_COMMIT_INITIAL]		= { " ◎", " I" },
	[GRAPH_COMMIT_MERGE]		= { " ●", " M" },
	[GRAPH_BLANK]			= { "  ", "  " },
	[GRAPH_CROSS_MERGE]		= { "─┼", "-+" },
	[GRAPH_CROSS_OVER]		= { "─│", "-|" },
	[GRAPH_FORKS]			= { " ├", " +" },
	[GRAPH_HORIZONTAL_BAR]		= { "──", "--" },
	[GRAPH_MERGE]			= { "─╮", "-." },
	[GRAPH_MULTI_BRANCH]		= { "─┴", "-+" },
	[GRAPH_MULTI_MERGE]		= { "─┬", "-+" },
	[GRAPH_TURN_DOWN]		= { " ╭", " ." },
	[GRAPH_TURN_DOWN_CROSS_OVER]	= { "─╭", "-." },
	[GRAPH_TURN_LEFT]		= { "─╯", "-'" },
	[GRAPH_VERTICAL_BAR]		= { " │", " |" },
	[GRAPH_VERTICAL_MERGE]		= { "─┤", "-|" },
};

static const char *
graph_symbol_to_utf8(const struct graph_symbol *symbol)
{
	return graph_glyphs[graph_symbol_glyph(symbol)].utf8;
}

static const chtype *
graph_symbol_to_chtype(const struct graph_symbol *symbol)
{
	/* Not static, because the terminal decides what the ACS names stand for. */
	const chtype glyphs[GRAPH_GLYPHS][2] = {
		[GRAPH_COMMIT]			= { ' ',	'o' },
		[GRAPH_COMMIT_BOUNDARY]		= { ' ',	'o' },
		[GRAPH_COMMIT_INITIAL]		= { ' ',	'I' },
		[GRAPH_COMMIT_MERGE]		= { ' ',	'M' },
		[GRAPH_BLANK]			= { ' ',	' ' },
		[GRAPH_CROSS_MERGE]		= { ACS_HLINE,	ACS_PLUS },
		[GRAPH_CROSS_OVER]		= { ACS_HLINE,	ACS_VLINE },
		[GRAPH_FORKS]			= { ' ',	ACS_LTEE },
		[GRAPH_HORIZONTAL_BAR]		= { ACS_HLINE,	ACS_HLINE },
		[GRAPH_MERGE]			= { ACS_HLINE,	ACS_URCORNER },
		[GRAPH_MULTI_BRANCH]		= { ACS_HLINE,	ACS_BTEE },
		[GRAPH_MULTI_MERGE]		= { ACS_HLINE,	ACS_TTEE },
		[GRAPH_TURN_DOWN]		= { ' ',	ACS_ULCORNER },
		[GRAPH_TURN_DOWN_CROSS_OVER]	= { ACS_HLINE,	ACS_ULCORNER },
		[GRAPH_TURN_LEFT]		= { ACS_HLINE,	ACS_LRCORNER },
		[GRAPH_VERTICAL_BAR]		= { ' ',	ACS_VLINE },
		[GRAPH_VERTICAL_MERGE]		= { ACS_HLINE,	ACS_RTEE },
	};
	static chtype graphics[2];

	memcpy(graphics, glyphs[graph_symbol_glyph(symbol)], sizeof(graphics));
	return graphics;
}

static const char *
graph_symbol_to_ascii(const struct graph_symbol *symbol)
{
	return graph_glyphs[graph_symbol_glyph(symbol)].ascii;
}

static void
graph_foreach_symbol(const struct graph *graph, const struct graph_canvas *canvas,
		     graph_symbol_iterator_fn fn, void *data)
{
	int i;

	for (i = 0; i < canvas->size; i++) {
		const struct graph_symbol *symbol = &canvas->symbols[i];

		if (fn(data, graph, symbol, graph_symbol_color(symbol), i == 0))
			break;
	}
}

struct graph *
init_graph_v2(void)
{
	struct graph_v2 *graph = calloc(1, sizeof(*graph));
	struct graph *api = NULL;

	if (graph) {
		api = &graph->api;

		api->private = graph;
		api->done = done_graph;
		api->done_rendering = done_graph_rendering;
		api->add_commit = graph_add_commit;
		api->add_parent = graph_add_parent;
		api->render_parents = graph_render_parents;
		api->foreach_symbol = graph_foreach_symbol;
		api->symbol_to_ascii = graph_symbol_to_ascii;
		api->symbol_to_utf8 = graph_symbol_to_utf8;
		api->symbol_to_chtype = graph_symbol_to_chtype;
	}

	return api;
}

/* vim: set ts=8 sw=8 noexpandtab: */
