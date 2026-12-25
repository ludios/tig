# Diagnosing a diff that stayed raw

1. Read the daemon's log, `$XDG_STATE_HOME/tig-syntax/daemon.log` (by default `~/.local/state/tig-syntax/daemon.log`), on the machine where it happened. The user also works on zclank, whose log isn't visible from xclank. The log names each daemon's socket and PID; a "listening" line for the right socket, stamped seconds after tig started, means a slow cold start.
2. Check that the installed tig has the change at all: it comes from the nixpkgs copy (see "Nix packaging.md").
3. To simulate a slow cold start, set `TIG_SYNTAX_DAEMON` to a launcher script that sleeps and then execs the absolute path of `bin/tig-syntax-daemon`, and give it a private `TIG_SYNTAX_SOCKET`.

Defaults as of 2026-12-03 (`tools/tig-syntax-filter/src/config.ts` and the client document the knobs):

- The client waits up to 60 s for a daemon to start (`TIG_SYNTAX_SPAWN_WAIT_MS`) and up to 60 s for each frame (`TIG_SYNTAX_DEADLINE_MS`), counted from when the daemon has all the input for that frame. Time that git takes between two files doesn't count.
- The daemon's tokenization of a section stops when the section is 45 s old (`TIG_SYNTAX_BUDGET_MS`); the clock starts before the blobs are fetched. A line may take up to 500 ms (`LINE_TIME_LIMIT_MS`), but one slow regex search can overrun that limit; see "Rust TextMate highlighters versus shiki.md".
- A retry resumes from the cached line-start states, so it usually gets further. It starts over if the cache evicted the document, the daemon restarted, or the grammar was rebuilt; and if the cache keeps only a prefix of the states (see "Giant files in the syntax daemon.md"), each retry starts from the end of that prefix.

On 2026-09-18, nixpkgs diffs stayed raw because the client gave a starting daemon only 3 s; the daemon's log showed that it never served the request. Nix tokenizes at about 100k lines/s on xclank.
