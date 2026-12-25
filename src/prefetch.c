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
#include "tig/argv.h"
#include "tig/io.h"
#include "tig/options.h"
#include "tig/apps.h"
#include "tig/prefetch.h"

#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* How many commits past the selection to keep warm. */
#define PREFETCH_JOBS		2
/* How long the selection must sit still before prefetching starts; rapid
 * navigation only ever restarts this clock. */
#define PREFETCH_DEBOUNCE_MS	150

struct prefetch_job {
	char id[SIZEOF_REV];
	/* The processes of `git show <id> | <filter>`, each the leader of a
	 * process group; 0 = not running, and reaped. */
	pid_t git;
	pid_t filter;
};

static struct prefetch_job prefetch_jobs[PREFETCH_JOBS];
static pid_t prefetch_warmup;	/* The filter started at startup; 0 = not running. */
static char prefetch_pending[PREFETCH_JOBS][SIZEOF_REV];
static size_t prefetch_pending_count;
static long long prefetch_pending_since;

static bool
prefetch_job_active(const struct prefetch_job *job)
{
	return job->git > 0 || job->filter > 0;
}

/* Whether there is any process left to reap. */
static bool
prefetch_active(void)
{
	int i;

	for (i = 0; i < PREFETCH_JOBS; i++) {
		if (prefetch_job_active(&prefetch_jobs[i])) {
			return true;
		}
	}
	return prefetch_warmup > 0;
}

static long long
prefetch_now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Reap the process `*pid` and set `*pid` to 0, unless it is still running. */
static void
prefetch_reap_process(pid_t *pid)
{
	if (*pid > 0 && waitpid(*pid, NULL, WNOHANG) != 0) {
		*pid = 0;
	}
}

/* Reap the processes that have finished; never blocks.  A finished job's id
 * is retained as a memo so re-selecting the same commit does not respawn a
 * prefetch whose results the daemon already caches. */
static void
prefetch_reap(void)
{
	int i;

	for (i = 0; i < PREFETCH_JOBS; i++) {
		prefetch_reap_process(&prefetch_jobs[i].git);
		prefetch_reap_process(&prefetch_jobs[i].filter);
	}
	prefetch_reap_process(&prefetch_warmup);
}

/* Forget a job, and kill its pipeline if that is still running.  The daemon
 * cancels work for a client killed mid-request.  This doesn't wait for the
 * processes to end, so the slot is free again after a later
 * prefetch_reap(). */
static void
prefetch_clear(struct prefetch_job *job)
{
	if (job->filter > 0) {
		kill(-job->filter, SIGKILL);
	}
	if (job->git > 0) {
		kill(-job->git, SIGKILL);
	}
	job->id[0] = 0;
}

/* Exit handler: running pipelines must not outlive tig. */
static void
prefetch_shutdown(void)
{
	int i;

	for (i = 0; i < PREFETCH_JOBS; i++) {
		prefetch_clear(&prefetch_jobs[i]);
	}
}

static bool
prefetch_id_in(const char *id, const char *ids[], size_t ids_len)
{
	size_t i;

	for (i = 0; i < ids_len; i++)
		if (!strcmp(id, ids[i]))
			return true;
	return false;
}

/* Start `git show <id> | <filter> > /dev/null` in `job`, an empty slot.
 * Returns whether that worked. */
static bool
prefetch_start(struct prefetch_job *job, const char *id, struct app_external *app)
{
	/* The options of the diff view that change the hunks, diff-options
	 * included, so that the prefetch warms what the diff view will
	 * request. */
	const char *show_argv[] = {
		"git", "show", encoding_arg, "--pretty=fuller", "--root",
			"--patch-with-stat", show_notes_arg(),
			diff_context_arg(), ignore_space_arg(), NULL
	};
	const char **argv = NULL;
	struct io git, filter;

	assert(!prefetch_job_active(job));
	job->id[0] = 0;

	/* This leaves out each "" that an option helper returns when its
	 * option is off, which git would take for a revision. */
	argv_append_array(&argv, show_argv);
	if (opt_diff_options) {
		argv_append_array(&argv, opt_diff_options);
	}
	argv_append(&argv, "--no-color");
	argv_append(&argv, id);

	if (io_exec(&git, IO_RD, NULL, NULL, argv, IO_RD_OWN_GROUP)) {
		job->git = git.pid;
		if (io_exec(&filter, IO_BP, NULL, app->env, app->argv, git.pipe)) {
			job->filter = filter.pid;
			string_copy_rev(job->id, id);
		}
		/* Only the filter reads from git. */
		close(git.pipe);
	}
	argv_free(argv);
	free(argv);

	if (!job->filter) {
		prefetch_clear(job);
		return false;
	}
	return true;
}

/* Run the filter once with empty, discarded input: it spawns the daemon
 * (if needed) and exits. */
void
prefetch_warmup_filter(void)
{
	struct app_external *app;
	struct io io;

	if (opt_word_diff || !opt_diff_syntax_filter || !*opt_diff_syntax_filter) {
		return;
	}
	app = app_syntax_filter_load(opt_diff_syntax_filter);
	if (*app->argv && io_exec(&io, IO_BP, NULL, app->env, app->argv, -1)) {
		prefetch_warmup = io.pid;
	}
}

void
prefetch_request(const char *ids[], size_t ids_len)
{
	size_t i;
	int job;

	if (!opt_diff_prefetch || opt_word_diff ||
	    !opt_diff_syntax_filter || !*opt_diff_syntax_filter ||
	    (opt_file_args && opt_file_args[0])) {
		/* Disabled (or the diff is file-filtered, which the prefetch
		 * pipeline does not replicate): cancel and forget everything,
		 * so a live :set change takes effect immediately. */
		for (job = 0; job < PREFETCH_JOBS; job++) {
			prefetch_clear(&prefetch_jobs[job]);
		}
		prefetch_pending_count = 0;
		return;
	}

	prefetch_reap();

	/* Forget prefetches the new selection doesn't want, killing running
	 * ones. */
	for (job = 0; job < PREFETCH_JOBS; job++) {
		if (!prefetch_id_in(prefetch_jobs[job].id, ids, ids_len)) {
			prefetch_clear(&prefetch_jobs[job]);
		}
	}

	prefetch_pending_count = 0;
	for (i = 0; i < ids_len && i < PREFETCH_JOBS; i++) {
		bool known = false;

		for (job = 0; job < PREFETCH_JOBS; job++)
			if (!strcmp(prefetch_jobs[job].id, ids[i]))
				known = true;
		if (known)
			continue;
		string_copy_rev(prefetch_pending[prefetch_pending_count], ids[i]);
		prefetch_pending_count++;
	}
	prefetch_pending_since = prefetch_now_ms();
}

int
prefetch_adjust_delay(int delay)
{
	long long remaining;

	if (prefetch_pending_count == 0) {
		/* Poll occasionally while pipelines run so they get reaped
		 * even if the user stays idle. */
		if (prefetch_active() && (delay < 0 || delay > 1000)) {
			return 1000;
		}
		return delay;
	}
	remaining = PREFETCH_DEBOUNCE_MS - (prefetch_now_ms() - prefetch_pending_since);
	if (remaining < 1)
		remaining = 1;
	if (delay < 0 || delay > remaining)
		return (int) remaining;
	return delay;
}

void
prefetch_idle(void)
{
	struct app_external *app;
	size_t i;
	int job;

	prefetch_reap();

	if (prefetch_pending_count == 0 ||
	    prefetch_now_ms() - prefetch_pending_since < PREFETCH_DEBOUNCE_MS)
		return;

	app = app_syntax_filter_load(opt_diff_syntax_filter);
	if (!*app->argv) {
		prefetch_pending_count = 0;
		return;
	}

	for (i = 0; i < prefetch_pending_count; i++) {
		struct prefetch_job *slot = NULL;

		/* Prefer empty slots: a completed job's memo keeps its commit
		 * from being prefetched again. */
		for (job = 0; job < PREFETCH_JOBS && !slot; job++) {
			if (!prefetch_job_active(&prefetch_jobs[job]) && !prefetch_jobs[job].id[0]) {
				slot = &prefetch_jobs[job];
			}
		}
		for (job = 0; job < PREFETCH_JOBS && !slot; job++) {
			if (!prefetch_job_active(&prefetch_jobs[job])) {
				slot = &prefetch_jobs[job];
			}
		}
		if (!slot) {
			/* All slots are busy, with commits that are still
			 * wanted or with killed processes that take long
			 * to end. */
			break;
		}
		if (prefetch_start(slot, prefetch_pending[i], app)) {
			static bool at_exit_registered;

			if (!at_exit_registered) {
				at_exit_registered = true;
				atexit(prefetch_shutdown);
			}
		}
	}
	prefetch_pending_count = 0;
}

/* vim: set ts=8 sw=8 noexpandtab: */
