# Building and testing tig

## Building

- `nix develop` gives a shell in which tig builds and `make test` passes; after `pnpm install` in `tools/tig-syntax-filter`, the filter's vitest suite passes too. `nix build` builds the packaged tig with the syntax filter (see "Nix packaging.md").
- Without the flake: `nix-shell -p ncurses --run 'make src/tig -j8'`. Plain `make` doesn't find the curses headers. The Makefile works without `configure`, through `contrib/config.make-Linux`.
- `test/main/search-preload-test` is skipped unless tig has readline. To build with it: `nix-shell -p ncurses readline` and `make ... CPPFLAGS='-DHAVE_READLINE -DHAVE_NCURSESW_CURSES_H' LDLIBS='-lncursesw -lreadline'`. Overriding CPPFLAGS drops the default `-DHAVE_NCURSESW_CURSES_H`, so pass it again. make doesn't notice a change of flags, so first remove `src/*.o compat/*.o src/tig`.
- If running `src/tig` says "no such file or directory" although the file exists, its interpreter (`patchelf --print-interpreter src/tig`) may be a nix glibc that has since been garbage-collected, while make still thinks that `src/tig` is up to date. Remove `src/*.o compat/*.o src/tig` and rebuild.
- A `-dirty` in `tig --version` means that tracked files differed from HEAD when make last computed the version; it doesn't say which edits the binary contains. For a binary to benchmark, build from `git archive HEAD` in a temporary directory, with `DIST_VERSION` set (as `doc/slop/benchmarks/BM11/run-bm11.sh` does); that also leaves `src/tig` alone.

## Running the tests

- Tests need a pty. Each test sources `libtest.sh` through `$PATH`, which make sets to include `test/tools` and `src`. Run all of them with `nix-shell -p ncurses --run "script -qec 'make test' /dev/null"`, or one with e.g. `make test/diff/diff-stat-test` (also under `script`). The tests don't depend on each other: ten `make -k TEST...` processes with a tenth of the tests each, each under its own `script`, run the whole suite in about 7 s. In a fresh clone, first run one test alone: each test creates `test/tmp/.git` if it is missing, and two that do so at once can fail.
- By default, `assert_equals` ignores differences in whitespace, so alignment and tab bugs pass. Use `assert_equals 'x.screen' strict <<EOF` for those.
- Test scripts run under `set -eu`. A command that is expected to fail, even inside `( ... )`, aborts the whole test, and make reports "No test results found" if an assertion didn't run yet. Capture its status with `code=0; cmd || code="$?"`.
- `test_tig` gives tig the test's own stdin, so a call from a helper that is fed by a heredoc puts tig in pager mode. `test_tig` also clobbers a shell variable named `name`. `libtest.sh` sets `IFS` to tab and newline, so an unquoted `$args` doesn't split at spaces; pass arguments explicitly. Several `test_tig` runs in one test are fine if each has its own `steps` and screen name.
- git refuses ISO dates after 2099-12-31; for a later date, use the form `@SECONDS +0000` (e.g. `@4102444800 +0000` for 2100-01-01).
- For a quick repro, copy a small test that uses `test_case` and `run_test_cases`, such as `test/diff/diff-syntax-test`, to a throwaway `test/diff/zz-*-test`. `test_case NAME --tigrc=... --args=... --script=':save-view x.view' <<EOF` takes the expected screen on stdin; `save-view` shows the stored cell text. A `test_case` without `--tigrc` reuses the previous case's `.tigrc`.

## Checking colours and output by hand

- The user's `~/.gitconfig` sets `color.diff.*` and `color.diff-highlight.*`. tig's `git-colors` option (on by default) maps those onto `diff-add`, `diff-del` and the rest after the tigrc loads, so a `color diff-add ...` in a tigrc seems to be ignored. Put `set git-colors = no` in any tigrc for a colour experiment.
- To drive tig, use Python's `pty.fork` with `TERM=xterm-direct`, send keys, and grep the output for SGR sequences such as `38:2::R:G:Bm`. The child's stderr goes to the pty, not to the shell's `2>`; to capture it, `dup2` a file onto it in the child.
- To check contrast in every view, feed that output to a pyte screen (`uv run --with pyte`) and compute the WCAG ratio of each (foreground, background) pair that has text. First rewrite `38:2::R:G:B` and `48:2::R:G:B` to `38;2;R;G;B` and `48;2;R;G;B`, which pyte understands, and hold back an escape sequence that a read cut in two. The user's terminal (2026-12-28, from a screenshot) shows green as #1ca800, blue #7896ff, magenta #dc18dc, yellow #c0a000, cyan #00a89a, white #bfbfbf, and bold as the bright colors, so white text on its green or blue is unreadable.
- `TIGRC_SYSTEM=/dev/null` drops all default bindings. A `:` in a `TIG_SCRIPT` is then an unknown key, and tig hangs waiting on the tty. Point `TIGRC_SYSTEM` at the repository's `tigrc` instead.
- A child made by `pty.fork` is in an orphaned process group, so the kernel discards the job-control stops (SIGTSTP, SIGTTIN, SIGTTOU) sent to it. To test a real Ctrl-Z and `fg`, run tig from `bash --norc -i` inside the pty.

## Finding crashes

- Build with `make src/tig CFLAGS="-g -O1 -DDEBUG -fsanitize=address,undefined -fno-sanitize-recover=undefined" LDFLAGS="-fsanitize=address,undefined"` (`-DDEBUG` turns on the asserts), then press random keys through `pty.fork`, with changes of the window size and `:set` commands between them. On 2026-12-25, this found a poll of a closed pipe, addresses computed from NULL, and `:back` leaving the view's lines, all of which the tests had missed; afterwards, 14 seeds of 150 s each (600 runs) found nothing. To shorten a sequence that fails, drop runs of keys, then single keys, for as long as it still fails.
- Windows of 3 to 6 rows run into an old assertion in `redraw_view_from()`, or end tig with "Failed to create diff view" when it splits them, so keep to 9 rows or more.
- A `TIG_SCRIPT` waits until the views have loaded before each command, so the tests can't notice what tig does with a key while a view loads. Use a pty and a filter such as `sh -c 'cat; sleep 3'` for that: the next output should come within milliseconds of the key.

## Syntax daemons started by tests

- `libtest.sh` gives the tests a private `TIG_SYNTAX_SOCKET` and `TIG_SYNTAX_DAEMON=false`. Before 2026-12-25 it didn't, and `make test` could start a daemon on the user's own socket.
- Never run `pkill -f 'start[.]mjs'`: the pattern also matches the user's installed daemon (`node .../src/start.mjs`), which serves their running tig sessions (this happened on 2026-09-28). Kill only your own daemon, found by its socket: `doc/slop/benchmarks/kill-sock-daemon.sh SOCK`.
- A daemon keeps running the TypeScript that it started with, so restart it after editing `src/*.ts`. Without `TIG_SYNTAX_SOCKET`, the client picks the socket `$XDG_RUNTIME_DIR/tig-syntax-<build id>.sock` (or one in `/tmp`; see `socket_path()` in the client), where the id is a hash of the daemon's sources that `client/Makefile` bakes into the client. A client rebuilt after TypeScript edits therefore starts a fresh daemon, unless `TIG_SYNTAX_SOCKET` names a socket on which an old daemon still listens.
