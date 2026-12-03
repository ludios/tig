# Diagnosing a diff that stayed raw

1. Read `~/.local/state/tig-syntax/daemon.log` on the machine where it happened. The user also works on zclank (its configuration is synced by rsync), and its log isn't visible from xclank. A "listening" line stamped seconds after tig started means a slow cold start.
2. Check that the installed tig has the change at all: it comes from the nixpkgs copy (see "Nix packaging.md").
3. To simulate a slow cold start, set `TIG_SYNTAX_DAEMON` to a launcher script that sleeps and then execs `bin/tig-syntax-daemon`, and give it a private `TIG_SYNTAX_SOCKET`.

Limits as of 2026-12-03:

- The client waits up to 60 s for a daemon to start (`TIG_SYNTAX_SPAWN_WAIT_MS`) and up to 60 s for each frame (`TIG_SYNTAX_DEADLINE_MS`).
- The daemon spends up to 45 s on a section (`TIG_SYNTAX_BUDGET_MS`) and up to 500 ms on a line (`LINE_TIME_LIMIT_MS`). One slow regex search can overrun the line limit; see "Rust TextMate highlighters versus shiki.md".
- Tokenization resumes from cached line-start states, so a retry continues where the last attempt stopped.

The daemon's other knobs are documented in `tools/tig-syntax-filter/src/config.ts`.

On 2026-09-18, nixpkgs diffs stayed raw because the client gave a starting daemon only 3 s. Tokenization was never the cause: Nix tokenizes at about 100k lines/s on this machine.
