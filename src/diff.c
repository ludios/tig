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

#include "tig/argv.h"
#include "tig/refdb.h"
#include "tig/repo.h"
#include "tig/options.h"
#include "tig/display.h"
#include "tig/parse.h"
#include "tig/pager.h"
#include "tig/diff.h"
#include "tig/draw.h"
#include "tig/apps.h"

static enum status_code
diff_open(struct view *view, enum open_flags flags)
{
	const char *diff_argv[] = {
		"git", "show", encoding_arg, "--pretty=fuller", "--root",
			"--patch-with-stat", use_mailmap_arg(),
			show_notes_arg(), diff_context_arg(), ignore_space_arg(),
			DIFF_ARGS, "%(cmdlineargs)", "--no-color", word_diff_arg(),
			"%(commit)", "--", "%(fileargs)", NULL
	};
	enum status_code code;

	diff_save_line(view, view->private, flags);

	code = begin_update(view, NULL, diff_argv, flags | OPEN_WITH_STDERR);
	if (code != SUCCESS)
		return code;

	return diff_init_highlight(view, view->private);
}

enum status_code
diff_init_highlight(struct view *view, struct diff_state *state)
{
	struct app_external *app;
	struct io io;
	bool syntax = false;

	if (opt_word_diff)
		return SUCCESS;

	if (opt_diff_syntax_filter && *opt_diff_syntax_filter) {
		static bool reported_missing;

		app = app_syntax_filter_load(opt_diff_syntax_filter);
		if (!*app->argv) {
			/* Unlike diff-highlight below, a missing filter must
			 * not leave the view empty: render the plain diff.
			 * report() dies when no view is displayed yet, so the
			 * very first load stays silent. */
			if (!reported_missing && display[current_view]) {
				reported_missing = true;
				report("diff-syntax-filter %s not found; showing plain diff",
				       opt_diff_syntax_filter);
			}
			return SUCCESS;
		}
		syntax = true;

	} else if (opt_diff_highlight && *opt_diff_highlight) {
		app = app_diff_highlight_load(opt_diff_highlight);

		/* XXX This empty string keeps valgrind happy while preserving earlier
		 * behavior of test diff/diff-highlight-test:diff-highlight-misconfigured.
		 * Simpler would be to return error when user misconfigured, though we
		 * don't want tig to fail when diff-highlight isn't present.  io_exec
		 * below does not return error when app->argv[0] is empty or null as the
		 * conditional might suggest. */
		if (!*app->argv)
			app->argv[0] = "";

	} else {
		return SUCCESS;
	}

	if (!io_exec(&io, IO_RP, view->dir, app->env, app->argv, view->io.pipe))
		return error("Failed to run %s", syntax ? opt_diff_syntax_filter : opt_diff_highlight);

	state->view_io = view->io;
	view->io = io;
	state->highlight = true;
	state->syntax = syntax;

	return SUCCESS;
}

/*
 * Finish what diff_init_highlight() started, if it started a program:
 * `view` was loading the output of a command, `state->view_io`, through
 * that program, `view->pipe`.  That output has ended, or with `force_stop`,
 * tig is stopping the loading, and end_update() then stops the program.
 *
 * Returns whether the view has the whole output of the command, as far as
 * that depends on the program.  Tells the user if the program failed.
 */
bool
diff_done_highlight(struct view *view, struct diff_state *state, bool force_stop)
{
	bool syntax = state->syntax;
	bool cut_short;

	if (!state->highlight) {
		return !force_stop;
	}

	/* What the view may load next doesn't go through the program. */
	state->highlight = state->syntax = false;

	/* If a signal ends the command (it has no exit status then), this one
	 * or a SIGPIPE, the program ended before it had read everything. */
	io_kill(&state->view_io);
	cut_short = !io_done(&state->view_io) && !state->view_io.status;

	if (force_stop) {
		return false;
	}

	if (!io_wait(view->pipe) || cut_short) {
		report("Failed to run the %s program", syntax ? "diff-syntax-filter" : "diff-highlight");
		return false;
	}

	return true;
}

struct diff_stat_context {
	const char *text;
	enum line_type type;
	bool skip;
	int syntax_style;
	size_t cells;
	size_t skipped_len;	/* With skip: bytes of diff_skipped_text in use. */
};

/*
 * Make the growable buffer `*buf`, of `*size` bytes, hold at least `need`
 * bytes, at least doubling it when it grows so that appending stays
 * linear.  Returns false when out of memory, leaving the buffer as it was.
 */
static bool
diff_reserve(char **buf, size_t *size, size_t need)
{
	size_t new_size;
	char *tmp;

	if (need <= *size) {
		return true;
	}
	new_size = MAX(need, *size * 2);
	tmp = realloc(*buf, new_size);
	if (!tmp) {
		return false;
	}
	*buf = tmp;
	*size = new_size;
	return true;
}

/* Storage for the one line under construction, reused from line to line;
 * diff_common_add_line() copies it into the line.  diff_cells holds the
 * cells; with skip, diff_skipped_text holds the cells' text, i.e. the line
 * without its markup, NUL-terminated. */
static struct box_cell diff_cells[8192];
static char *diff_skipped_text;
static size_t diff_skipped_size;

/* Append `length` bytes from `text` to diff_skipped_text.  Returns false
 * when out of memory. */
static bool
diff_common_append_skipped(struct diff_stat_context *context, const char *text, size_t length)
{
	if (!diff_reserve(&diff_skipped_text, &diff_skipped_size, context->skipped_len + length + 1)) {
		return false;
	}
	memcpy(diff_skipped_text + context->skipped_len, text, length);
	context->skipped_len += length;
	diff_skipped_text[context->skipped_len] = 0;
	return true;
}

static bool
diff_common_add_cell(struct diff_stat_context *context, size_t length, bool allow_empty)
{
	if (!allow_empty && (length == 0)) {
		return true;
	}
	if (context->cells >= ARRAY_SIZE(diff_cells)) {
		report("Too many diff cells, truncating");
		return false;
	}
	if (context->skip && !diff_common_append_skipped(context, context->text, length)) {
		return false;
	}
	diff_cells[context->cells].length = length;
	diff_cells[context->cells].type = context->type;
	diff_cells[context->cells].syntax_style = context->syntax_style;
	context->cells++;
	return true;
}

/* Add the line built in `context`.  Its stored text is `text` itself,
 * unless the context skipped markup: then it is the cells' text that
 * diff_common_add_cell() accumulated. */
static struct line *
diff_common_add_line(struct view *view, const char *text, enum line_type type, struct diff_stat_context *context)
{
	const char *line_text = text;
	struct line *line;
	struct box *box;

	if (context->skip) {
		line_text = context->skipped_len ? diff_skipped_text : "";
	}
	line = add_line_text_at(view, view->lines, line_text, type, context->cells);
	if (!line) {
		return NULL;
	}

	box = line->data;
	if (context->cells) {
		memcpy(box->cell, diff_cells, sizeof(struct box_cell) * context->cells);
	}
	box->cells = context->cells;
	return line;
}

static bool
diff_common_add_cell_until(struct diff_stat_context *context, const char *s, enum line_type next_type)
{
	const char *sep = strstr(context->text, s);

	if (sep == NULL)
		return false;

	if (!diff_common_add_cell(context, sep - context->text, false))
		return false;

	context->text = sep + (context->skip ? strlen(s) : 0);
	context->type = next_type;

	return true;
}

static bool
diff_common_read_diff_stat_part(struct diff_stat_context *context, char c, enum line_type next_type)
{
	const char *sep = c == '|' ? strrchr(context->text, c) : strchr(context->text, c);

	if (sep == NULL)
		return false;

	diff_common_add_cell(context, sep - context->text, false);
	context->text = sep;
	context->type = next_type;

	return true;
}

static struct line *
diff_common_read_diff_stat(struct view *view, const char *text)
{
	struct diff_stat_context context = { text, LINE_DIFF_STAT };

	diff_common_read_diff_stat_part(&context, '|', LINE_DEFAULT);
	if (diff_common_read_diff_stat_part(&context, 'B', LINE_DEFAULT)) {
		/* Handle binary diffstat: Bin <deleted> -> <added> bytes */
		diff_common_read_diff_stat_part(&context, ' ', LINE_DIFF_DEL);
		diff_common_read_diff_stat_part(&context, '-', LINE_DEFAULT);
		diff_common_read_diff_stat_part(&context, ' ', LINE_DIFF_ADD);
		diff_common_read_diff_stat_part(&context, 'b', LINE_DEFAULT);

	} else {
		diff_common_read_diff_stat_part(&context, '+', LINE_DIFF_ADD);
		diff_common_read_diff_stat_part(&context, '-', LINE_DIFF_DEL);
	}
	diff_common_add_cell(&context, strlen(context.text), false);

	return diff_common_add_line(view, text, LINE_DIFF_STAT, &context);
}

struct line *
diff_common_add_diff_stat(struct view *view, const char *text, size_t offset)
{
	const char *start = text + offset;
	const char *data = start + strspn(start, " ");
	size_t len = strlen(data);
	const char *pipe = strchr(data, '|');

	/* Ensure that '|' is present and the file name part contains
	 * non-space characters. */
	if (!pipe || pipe == data)
		return NULL;

	/* Detect remaining part of a diff stat line:
	 *
	 *	added                    |   40 +++++++++++
	 *	remove                   |  124 --------------------------
	 *	updated                  |   14 +----
	 *	rename.from => rename.to |    0
	 *	.../truncated file name  |   11 ++---
	 *	binary add               |  Bin 0 -> 1234 bytes
	 *	binary update            |  Bin 1234 -> 2345 bytes
	 *	binary copy              |  Bin
	 *	unmerged                 | Unmerged
	 */
	if ((data[len - 1] == '-' || data[len - 1] == '+') ||
	    strstr(pipe, " 0") || strstr(pipe, "Bin") || strstr(pipe, "Unmerged") ||
	    (data[len - 1] == '0' && (strstr(data, "=>") || !prefixcmp(data, "..."))))
		return diff_common_read_diff_stat(view, text);
	return NULL;
}

static bool
diff_common_read_diff_wdiff_group(struct diff_stat_context *context)
{
	const char *sep_add = strstr(context->text, "{+");
	const char *sep_del = strstr(context->text, "[-");
	const char *sep;
	enum line_type next_type;
	const char *end_delimiter;
	const char *end_sep;
	size_t len;

	if (sep_add == NULL && sep_del == NULL)
		return false;

	if (sep_del == NULL || (sep_add != NULL && sep_add < sep_del)) {
		sep = sep_add;
		next_type = LINE_DIFF_ADD;
		end_delimiter = "+}";
	} else {
		sep = sep_del;
		next_type = LINE_DIFF_DEL;
		end_delimiter = "-]";
	}

	diff_common_add_cell(context, sep - context->text, false);

	context->type = next_type;
	context->text = sep;

	// workaround for a single }/] change
	end_sep = strstr(context->text + sizeof("{+") - 1, end_delimiter);

	if (end_sep == NULL) {
		// diff is not terminated
		len = strlen(context->text);
	} else {
		// separators are included in the add/del highlight
		len = end_sep - context->text + sizeof("+}") - 1;
	}

	diff_common_add_cell(context, len, false);

	if (end_sep == NULL) {
		context->text += len;
	} else {
		context->text = end_sep + sizeof("+}") - 1;
	}
	context->type = LINE_DEFAULT;

	return true;
}

static bool
diff_common_read_diff_wdiff(struct view *view, const char *text)
{
	struct diff_stat_context context = { text, LINE_DEFAULT };

	/* Detect remaining part of a word diff line:
	 *
	 *	added {+new +} text
	 *	removed[- something -] from the file
	 *	replaced [-some-]{+same+} text
	 *	there could be [-one-] diff part{+s+} in the {+any +} line
	 */
	while (diff_common_read_diff_wdiff_group(&context))
		;

	diff_common_add_cell(&context, strlen(context.text), true);
	return diff_common_add_line(view, text, LINE_DEFAULT, &context);
}

/* SGR parameter standing for a literal ESC byte of diff content; see
 * diff-syntax-filter in tigrc(5). */
#define SGR_LITERAL_ESC 999
#define SGR_LITERAL_ESC_MARKER "\x1b[999m"

/* True when every ESC in `text` only begins the literal-ESC marker. */
static bool
diff_syntax_only_markers(const char *text)
{
	const char *esc;

	for (esc = strchr(text, 0x1b); esc; esc = strchr(esc + 1, 0x1b)) {
		if (prefixcmp(esc, SGR_LITERAL_ESC_MARKER)) {
			return false;
		}
	}
	return true;
}

/*
 * Replace literal-ESC markers with ESC bytes on a line that has no other
 * escapes.  Non-hunk lines (commit message, diff stat, hunk headers) never
 * reach the SGR decoder, so this keeps their stored text lossless.  The
 * resulting ESC bytes are content, not escapes to decode.  Returns a
 * buffer valid until the next call, or NULL when out of memory.
 */
static const char *
diff_syntax_unframe(const char *data)
{
	static char *buf;
	static size_t bufsize;
	size_t out = 0;

	/* Unframing only ever shrinks. */
	if (!diff_reserve(&buf, &bufsize, strlen(data) + 1)) {
		return NULL;
	}

	while (*data) {
		if (*data == 0x1b && !prefixcmp(data, SGR_LITERAL_ESC_MARKER)) {
			buf[out++] = 0x1b;
			data += STRING_SIZE(SGR_LITERAL_ESC_MARKER);
		} else {
			buf[out++] = *data++;
		}
	}
	buf[out] = 0;
	return buf;
}

/*
 * Decode one escape sequence starting at `esc` (which points at an ESC
 * byte).  Only "CSI <params> m" sequences are interpreted; anything else is
 * stripped.  Parameters update the (fg, attr) SGR state; the private
 * SGR_LITERAL_ESC parameter sets *literal_esc, telling the caller to store
 * a real ESC byte as content.  Returns a pointer just past the sequence.
 */
static const char *
diff_syntax_decode_sgr(const char *esc, int *fg, int *attr, bool *literal_esc)
{
	int params[16];
	int nparams = 0;
	int value = 0;
	bool have_value = false;
	const char *p = esc + 1;
	int i;

	if (*p != '[')
		return p;

	for (p++; isdigit((unsigned char) *p) || *p == ';' || *p == ':'; p++) {
		if (isdigit((unsigned char) *p)) {
			if (value < 100000)
				value = value * 10 + (*p - '0');
			have_value = true;
		} else {
			if (nparams < ARRAY_SIZE(params))
				params[nparams++] = have_value ? value : 0;
			value = 0;
			have_value = false;
		}
	}
	if (*p != 'm')
		return *p ? p + 1 : p;
	if (have_value || nparams == 0) {
		if (nparams < ARRAY_SIZE(params))
			params[nparams++] = have_value ? value : 0;
	}

	for (i = 0; i < nparams; i++) {
		switch (params[i]) {
		case 0:
			*fg = COLOR_DEFAULT;
			*attr = 0;
			break;
		case 1:
			*attr |= A_BOLD;
			break;
		case 3:
#ifdef A_ITALIC
			*attr |= A_ITALIC;
#endif
			break;
		case 4:
			*attr |= A_UNDERLINE;
			break;
		case 22:
			*attr &= ~(A_BOLD | A_DIM);
			break;
		case 23:
#ifdef A_ITALIC
			*attr &= ~A_ITALIC;
#endif
			break;
		case 24:
			*attr &= ~A_UNDERLINE;
			break;
		case 38:
			if (i + 4 < nparams && params[i + 1] == 2) {
				*fg = COLOR_RGB_FLAG
				    | ((params[i + 2] & 0xff) << 16)
				    | ((params[i + 3] & 0xff) << 8)
				    |  (params[i + 4] & 0xff);
				i += 4;
			} else if (i + 2 < nparams && params[i + 1] == 5) {
				*fg = params[i + 2] & 0xff;
				i += 2;
			}
			break;
		case 39:
			*fg = COLOR_DEFAULT;
			break;
		case SGR_LITERAL_ESC:
			*literal_esc = true;
			break;
		default:
			break;
		}
	}

	return p + 1;
}

/* Append a literal ESC byte as a 1-byte cell carrying the current style.
 * diff_common_add_cell() copies from context->text, so point it at a
 * static ESC for the duration of the call. */
static bool
diff_common_add_literal_esc(struct diff_stat_context *context)
{
	const char *saved = context->text;
	bool ok;

	context->text = "\x1b";
	ok = diff_common_add_cell(context, 1, false);
	context->text = saved;
	return ok;
}

/*
 * Turn a diff line containing SGR sequences from a diff-syntax-filter into
 * a line whose cells carry ephemeral syntax styles.  The stored text has
 * all escape sequences stripped (and literal-ESC markers restored), so
 * search and export operate on the original content.
 */
static bool
diff_common_syntax(struct view *view, const char *text, enum line_type type)
{
	struct diff_stat_context context = { text, type, true };
	int fg = COLOR_DEFAULT;
	int attr = 0;

	while (true) {
		const char *esc = strchr(context.text, 0x1b);
		bool literal_esc = false;

		if (!esc)
			break;
		if (!diff_common_add_cell(&context, esc - context.text, false))
			break;
		context.text = diff_syntax_decode_sgr(esc, &fg, &attr, &literal_esc);
		context.syntax_style = (fg == COLOR_DEFAULT && !attr)
					? 0 : syntax_style_get(view->keymap->name, fg, attr, type);
		if (literal_esc && !diff_common_add_literal_esc(&context))
			break;
	}

	diff_common_add_cell(&context, strlen(context.text), true);
	return diff_common_add_line(view, text, type, &context) != NULL;
}

static bool
diff_common_highlight(struct view *view, const char *text, enum line_type type)
{
	struct diff_stat_context context = { text, type, true };
	enum line_type hi_type = type == LINE_DIFF_ADD
				 ? LINE_DIFF_ADD_HIGHLIGHT : LINE_DIFF_DEL_HIGHLIGHT;
	const char *codes[] = { "\x1b[7m", "\x1b[27m" };
	const enum line_type types[] = { hi_type, type };
	int i;

	for (i = 0; diff_common_add_cell_until(&context, codes[i], types[i]); i = (i + 1) % 2)
		;

	diff_common_add_cell(&context, strlen(context.text), true);
	return diff_common_add_line(view, text, type, &context);
}

bool
diff_common_read(struct view *view, const char *data, struct diff_state *state)
{
	enum line_type type;
	bool unframed = false;

	if (state->syntax && strchr(data, 0x1b) && diff_syntax_only_markers(data)) {
		data = diff_syntax_unframe(data);
		if (!data) {
			return false;
		}
		unframed = true;
	}

	type = get_line_type(data);

	/* ADD2 and DEL2 are only valid in combined diff hunks */
	if (!state->combined_diff && (type == LINE_DIFF_ADD2 || type == LINE_DIFF_DEL2))
		type = LINE_DEFAULT;

	/* DEL_FILE, ADD_FILE and START are only valid outside diff chunks */
	if (state->reading_diff_chunk) {
		if (type == LINE_DIFF_DEL_FILE || type == LINE_DIFF_START)
			type = LINE_DIFF_DEL;
		else if (type == LINE_DIFF_ADD_FILE)
			type = LINE_DIFF_ADD;
	}

	if (!view->lines && type != LINE_COMMIT)
		state->reading_diff_stat = true;

	/* combined diffs lack LINE_DIFF_START and we don't know
	 * if this is a combined diff until we see a "@@@" */
	if (!state->after_diff && data[0] == ' ' && data[1] != ' ')
		state->reading_diff_stat = true;

	if (state->reading_diff_stat) {
		if (diff_common_add_diff_stat(view, data, 0))
			return true;
		state->reading_diff_stat = false;

	} else if (type == LINE_DIFF_START) {
		state->reading_diff_stat = true;
	}

	if (!state->after_commit_title && !prefixcmp(data, "    ")) {
		struct line *line;

		if (!pager_common_read(view, data, LINE_DEFAULT, &line))
			return false;
		line->commit_title = 1;
		state->after_commit_title = true;
		return true;
	}

	if (type == LINE_DIFF_HEADER) {
		state->after_diff = true;
		state->reading_diff_chunk = false;

	} else if (type == LINE_DIFF_CHUNK) {
		const unsigned int len = chunk_header_marker_length(data);
		const char *context = strstr(data + len, "@@");
		struct line *line =
			context ? add_line_text_at(view, view->lines, data, LINE_DIFF_CHUNK, len)
				: NULL;
		struct box *box;

		if (!line)
			return false;

		box = line->data;
		box->cell[0].length = (context + len) - data;
		box->cell[1].length = strlen(context + len);
		box->cell[box->cells++].type = LINE_DIFF_STAT;
		state->combined_diff = (len > 2);
		state->parents = len - 1;
		state->reading_diff_chunk = true;
		return true;

	} else if (type == LINE_COMMIT) {
		state->reading_diff_chunk = false;

	}

	if (opt_word_diff && state->reading_diff_chunk &&
	    /* combined diff format is not using word diff */
	    !state->combined_diff)
		return diff_common_read_diff_wdiff(view, data);

	if (!opt_diff_indicator && state->reading_diff_chunk &&
	    !state->stage)
		data += state->parents;

	if (unframed) {
		return pager_common_read(view, data, type, NULL);
	}

	if (state->syntax && strchr(data, 0x1b))
		return diff_common_syntax(view, data, type);

	if (state->highlight && strchr(data, 0x1b))
		return diff_common_highlight(view, data, type);

	return pager_common_read(view, data, type, NULL);
}

static bool
diff_find_stat_entry(struct view *view, struct line *line, enum line_type type)
{
	struct line *marker = find_next_line_by_type(view, line, type);

	return marker &&
		line == find_prev_line_by_type(view, marker, LINE_DIFF_HEADER);
}

static struct line *
diff_find_header_from_stat(struct view *view, struct line *line)
{
	if (line->type == LINE_DIFF_STAT) {
		int file_number = 0;

		while (view_has_line(view, line) && line->type == LINE_DIFF_STAT) {
			file_number += !line->wrapped;
			line--;
		}

		for (line = view->line; view_has_line(view, line); line++) {
			line = find_next_line_by_type(view, line, LINE_DIFF_HEADER);
			if (!line)
				break;

			if (diff_find_stat_entry(view, line, LINE_DIFF_INDEX)
			    || diff_find_stat_entry(view, line, LINE_DIFF_OLDMODE)
			    || diff_find_stat_entry(view, line, LINE_DIFF_SIMILARITY)) {
				if (file_number == 1) {
					break;
				}
				file_number--;
			}
		}

		return line;
	}

	return NULL;
}

enum request
diff_common_enter(struct view *view, enum request request, struct line *line)
{
	if (line->type == LINE_DIFF_STAT) {
		line = diff_find_header_from_stat(view, line);
		if (!line) {
			report("Failed to find file diff");
			return REQ_NONE;
		}

		select_view_line(view, line - view->line);
		report_clear();
		return REQ_NONE;

	} else {
		return pager_request(view, request, line);
	}
}

void
diff_save_line(struct view *view, struct diff_state *state, enum open_flags flags)
{
	if (flags & OPEN_RELOAD) {
		struct line *line = &view->line[view->pos.lineno];
		const char *file = view_has_line(view, line) ? diff_get_pathname(view, line, false) : NULL;

		if (file) {
			state->file = get_path(file);
			state->lineno = diff_get_lineno(view, line, false);
			state->pos = view->pos;
		}
	}
}

/*
 * Whether a line in a diff chunk is part of the old or the new file. In
 * combined diffs, the old file is the first parent: lines added or removed
 * relative to the second parent only (ADD2 and DEL2) are not marked in
 * the first column, ADD2 lines being in the first parent and DEL2 lines
 * not.
 */
static bool
diff_line_has_old(const struct line *line)
{
	return line->type != LINE_DIFF_ADD && line->type != LINE_DIFF_DEL2 &&
	       line->type != LINE_DIFF_NO_NEWLINE;
}

static bool
diff_line_has_new(const struct line *line)
{
	return line->type != LINE_DIFF_DEL && line->type != LINE_DIFF_DEL2 &&
	       line->type != LINE_DIFF_NO_NEWLINE;
}

void
diff_restore_line(struct view *view, struct diff_state *state)
{
	struct line *line;

	if (!state->file || !view->lines) {
		state->file = NULL;
		return;
	}

	line = &view->line[view->lines - 1];
	while ((line = find_prev_line_by_type(view, line, LINE_DIFF_HEADER))) {
		const char *file = diff_get_pathname(view, line, false);

		if (file && !strcmp(file, state->file))
			break;
		line--;
	}

	state->file = NULL;

	if (!line)
		return;

	while ((line = find_next_line_by_type(view, line, LINE_DIFF_CHUNK))) {
		unsigned int lineno = diff_get_lineno(view, line, false);

		for (line++; view_has_line(view, line) && (line->wrapped || line->type != LINE_DIFF_CHUNK); line++) {
			if (line->wrapped) {
				continue;
			}
			if (lineno == state->lineno) {
				unsigned long lineno = line - view->line;
				unsigned long offset = lineno - (state->pos.lineno - state->pos.offset);

				goto_view_line(view, offset, lineno);
				redraw_view(view);
				return;
			}
			if (diff_line_has_new(line))
				lineno++;
		}
	}
}

static bool
diff_read_describe(struct view *view, struct buffer *buffer, struct diff_state *state)
{
	struct line *line = find_next_line_by_type(view, view->line, LINE_PP_REFS);

	if (line && buffer) {
		const char *ref = string_trim(buffer->data);
		const char *sep = !strcmp("Refs: ", box_text(line)) ? "" : ", ";

		if (*ref && !append_line_format(view, line, "%s%s", sep, ref))
			return false;
	}

	return true;
}

static bool
diff_read(struct view *view, struct buffer *buf, bool force_stop)
{
	struct diff_state *state = view->private;

	if (state->adding_describe_ref)
		return diff_read_describe(view, buf, state);

	if (!buf) {
		/* What follows is for a complete diff, and it would wait for
		 * the program to end when tig wants to stop it. */
		if (!diff_done_highlight(view, state, force_stop)) {
			return true;
		}

		/* Fall back to retry if no diff will be shown. */
		if (view->lines == 0 && opt_file_args) {
			int pos = argv_size(view->argv)
				- argv_size(opt_file_args) - 1;

			if (pos > 0 && !strcmp(view->argv[pos], "--")) {
				for (; view->argv[pos]; pos++) {
					free((void *) view->argv[pos]);
					view->argv[pos] = NULL;
				}

				if (view->pipe)
					io_done(view->pipe);
				if (view_exec(view, 0))
					return false;
			}
		}

		if (view->env->blame_lineno) {
			state->file = get_path(view->env->file);
			state->lineno = view->env->blame_lineno;
			state->pos.offset = 0;
			state->pos.lineno = view->lines - 1;

			view->env->blame_lineno = 0;
		}

		diff_restore_line(view, state);

		if (!state->adding_describe_ref && !ref_list_contains_tag(view->vid)) {
			const char *describe_argv[] = { "git", "describe", "--tags", view->vid, NULL };
			enum status_code code = begin_update(view, NULL, describe_argv, OPEN_EXTRA);

			if (code != SUCCESS) {
				report("Failed to load describe data: %s", get_status_message(code));
				return true;
			}

			state->adding_describe_ref = true;
			return false;
		}

		return true;
	}

	return diff_common_read(view, buf->data, state);
}

static bool
diff_blame_line(const char *ref, const char *file, unsigned long lineno,
		struct blame_header *header, struct blame_commit *commit)
{
	char author[SIZEOF_STR] = "";
	char committer[SIZEOF_STR] = "";
	char line_arg[SIZEOF_STR];
	const char *blame_argv[] = {
		"git", "blame", encoding_arg, "-p", line_arg, ref, "--", file, NULL
	};
	struct io io;
	bool ok = false;
	struct buffer buf;

	if (!string_format(line_arg, "-L%lu,+1", lineno))
		return false;

	if (!io_run(&io, IO_RD, repo.exec_dir, NULL, blame_argv))
		return false;

	while (io_get(&io, &buf, '\n', true)) {
		if (header) {
			if (!parse_blame_header(header, buf.data))
				break;
			header = NULL;

		} else if (parse_blame_info(commit, author, committer, buf.data)) {
			ok = commit->filename != NULL;
			break;
		}
	}

	if (io_error(&io))
		ok = false;

	io_done(&io);
	return ok;
}

unsigned int
diff_get_lineno(struct view *view, struct line *line, bool old)
{
	const struct line *header, *chunk;
	unsigned int lineno;
	struct chunk_header chunk_header;

	line = line_first_row(line);

	/* Verify that we are after a diff header and one of its chunks */
	header = find_prev_line_by_type(view, line, LINE_DIFF_HEADER);
	chunk = find_prev_line_by_type(view, line, LINE_DIFF_CHUNK);
	if (!header || !chunk || chunk < header)
		return 0;

	/*
	 * In a chunk header, the number after the '+' sign is the number of its
	 * following line, in the new version of the file. We increment this
	 * number for each non-deletion line, until the given line position.
	 */
	if (!parse_chunk_header(&chunk_header, box_text(chunk)))
		return 0;

	lineno = old ? chunk_header.old.position : chunk_header.new.position;

	for (chunk++; chunk < line; chunk++) {
		if (chunk->wrapped) {
			continue;
		}
		if (old ? diff_line_has_old(chunk) : diff_line_has_new(chunk)) {
			lineno++;
		}
	}

	return lineno;
}

static enum request
diff_trace_origin(struct view *view, enum request request, struct line *line)
{
	struct line *commit_line = find_prev_line_by_type(view, line, LINE_COMMIT);
	char id[SIZEOF_REV];
	struct line *diff = find_prev_line_by_type(view, line, LINE_DIFF_HEADER);
	struct line *chunk = find_prev_line_by_type(view, line, LINE_DIFF_CHUNK);
	const char *chunk_data;
	int chunk_marker = line->type == LINE_DIFF_DEL ? '-' : '+';
	unsigned long lineno = 0;
	const char *file = NULL;
	char ref[SIZEOF_REF];
	struct blame_header header;
	struct blame_commit commit;

	if (!diff || !chunk || chunk == line || diff < commit_line) {
		report("The line to trace must be inside a diff chunk");
		return REQ_NONE;
	}

	file = diff_get_pathname(view, line, line->type == LINE_DIFF_DEL);

	if (!file) {
		report("Failed to read the file name");
		return REQ_NONE;
	}

	chunk_data = box_text(chunk);

	if (!parse_chunk_lineno(&lineno, chunk_data, chunk_marker)) {
		report("Failed to read the line number");
		return REQ_NONE;
	}

	if (lineno == 0) {
		report("This is the origin of the line");
		return REQ_NONE;
	}

	for (chunk += 1; chunk < line; chunk++) {
		if (chunk->wrapped) {
			continue;
		}
		if (chunk_marker == '-' ? diff_line_has_old(chunk) : diff_line_has_new(chunk)) {
			lineno++;
		}
	}

	if (commit_line)
		string_copy_rev_from_commit_line(id, box_text(commit_line));
	else
		string_copy(id, view->vid);

	if (chunk_marker == '-')
		string_format(ref, "%s^", id);
	else
		string_copy(ref, id);

	if (!diff_blame_line(ref, file, lineno, &header, &commit)) {
		report("Failed to read blame data");
		return REQ_NONE;
	}

	string_ncopy(view->env->file, commit.filename, strlen(commit.filename));
	string_copy_rev(request == REQ_VIEW_BLAME ? view->env->ref : view->env->commit, header.id);
	view->env->goto_lineno = header.orig_lineno - 1;

	return request;
}

const char *
diff_get_pathname(struct view *view, struct line *line, bool old)
{
	struct line *header;
	struct line *file;

	header = find_prev_line_in_commit_by_type(view, line, LINE_DIFF_HEADER);
	if (!header)
		return NULL;

	if (!old) {
		const char *dst;
		const char *prefixes[] = { "diff --cc ", "diff --combined " };
		int i;

		for (i = 0; i < ARRAY_SIZE(prefixes); i++) {
			dst = strstr(box_text(header), prefixes[i]);
			if (dst)
				return dst + strlen(prefixes[i]);
		}
	}

	file = find_next_line_in_diff_by_type(view, header + 1, old ? LINE_DIFF_DEL_FILE : LINE_DIFF_ADD_FILE);
	if (file) {
		const char *name;

		name = box_text(file);
		if (old ? !prefixcmp(name, "--- ") : !prefixcmp(name, "+++ "))
			name += STRING_SIZE("+++ ");

		if (opt_diff_noprefix)
			return name;

		/* Handle mnemonic prefixes, such as "b/" and "w/". */
		if (!prefixcmp(name, "a/") || !prefixcmp(name, "b/") || !prefixcmp(name, "i/") || !prefixcmp(name, "w/"))
			name += STRING_SIZE("a/");
		return name;
	}

	file = find_next_line_in_diff_by_type(view, header + 1, old ? LINE_DIFF_RENAME_FROM : LINE_DIFF_RENAME_TO);
	if (file) {
		const char *name;

		name = box_text(file);
		name += old ? STRING_SIZE("rename from ") : STRING_SIZE("rename to ");
		return name;
	}

	return NULL;
}

enum request
diff_common_edit(struct view *view, enum request request, struct line *line)
{
	const char *file;
	char path[SIZEOF_STR];
	unsigned int lineno;

	if (line->type == LINE_DIFF_STAT) {
		file = view->env->file;
		lineno = view->env->lineno;
	} else {
		file = diff_get_pathname(view, line, false);
		lineno = diff_get_lineno(view, line, false);
	}

	if (!file || !*file) {
		report("Nothing to edit");
		return REQ_NONE;
	}

	if (!string_concat_path(path, repo.cdup, file) || access(path, R_OK)) {
		report("Failed to open file: %s", file);
		return REQ_NONE;
	}

	open_editor(file, lineno);
	return REQ_NONE;
}

static enum request
diff_request(struct view *view, enum request request, struct line *line)
{
	switch (request) {
	case REQ_VIEW_BLAME:
	case REQ_VIEW_BLOB:
		if (line->type == LINE_DIFF_STAT) {
			string_copy_rev(request == REQ_VIEW_BLAME ? view->env->ref : view->env->commit, view->vid);
			view->env->goto_lineno = 0;
			return request;
		}
		return diff_trace_origin(view, request, line);

	case REQ_EDIT:
		return diff_common_edit(view, request, line);

	case REQ_ENTER:
		return diff_common_enter(view, request, line);

	case REQ_REFRESH:
		reload_view(view);
		return REQ_NONE;

	default:
		return pager_request(view, request, line);
	}
}

void
diff_common_select(struct view *view, struct line *line, const char *changes_msg)
{
	if (line->type == LINE_DIFF_STAT) {
		struct line *header = diff_find_header_from_stat(view, line);
		if (header) {
			const char *file = diff_get_pathname(view, header, false);

			if (file) {
				const char *old_file = diff_get_pathname(view, header, true);
				if (old_file)
					string_format(view->env->file_old, "%s", old_file);
				else
					view->env->file_old[0] = '\0';
				string_format(view->env->file, "%s", file);
				view->env->lineno = view->env->goto_lineno = 0;
				view->env->blob[0] = 0;
			}
		}

		string_format(view->ref, "Press '%s' to jump to file diff",
			      get_view_key(view, REQ_ENTER));
	} else {
		const char *file = diff_get_pathname(view, line, false);

		if (file) {
			const char *old_file = diff_get_pathname(view, line, true);
			if (old_file)
				string_format(view->env->file_old, "%s", old_file);
			else
				view->env->file_old[0] = '\0';
			if (changes_msg)
				string_format(view->ref, "%s to '%s'", changes_msg, file);
			string_format(view->env->file, "%s", file);
			view->env->lineno = view->env->goto_lineno = diff_get_lineno(view, line, false);
			if (view->env->goto_lineno > 0)
				view->env->goto_lineno--;
			view->env->lineno_old = diff_get_lineno(view, line, true);
			view->env->blob[0] = 0;
		} else {
			view->env->lineno = view->env->goto_lineno = line->lineno;
			string_ncopy(view->ref, view->ops->id, strlen(view->ops->id));
		}
	}
	pager_select(view, line);
}

static void
diff_select(struct view *view, struct line *line)
{
	diff_common_select(view, line, "Changes");
}

static struct view_ops diff_ops = {
	"line",
	argv_env.commit,
	VIEW_DIFF_LIKE | VIEW_ADD_DESCRIBE_REF | VIEW_ADD_PAGER_REFS | VIEW_FILE_FILTER | VIEW_REFRESH | VIEW_FLEX_WIDTH | VIEW_WRAPPABLE,
	sizeof(struct diff_state),
	diff_open,
	diff_read,
	view_column_draw,
	diff_request,
	view_column_grep,
	diff_select,
	NULL,
	view_column_bit(LINE_NUMBER) | view_column_bit(TEXT),
	pager_get_column_data,
};

DEFINE_VIEW(diff);

/* vim: set ts=8 sw=8 noexpandtab: */
