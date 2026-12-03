# Building and testing tig

## Building

- `nix develop` gives a shell in which tig builds and both `make test` and the filter's vitest suite pass. `nix build` builds the packaged tig with the syntax filter (see "Nix packaging.md").
- Without the flake: `nix-shell -p ncurses --run 'make src/tig -j8'`. Plain `make` doesn't find the curses headers. Autotools aren't installed; the Makefile works without `configure` through `contrib/config.make-Linux`.
- Tests such as `test/main/refresh-test` are skipped unless tig has readline. To build with it: `nix-shell -p ncurses readline` and `make ... CPPFLAGS='-DHAVE_READLINE -DHAVE_NCURSESW_CURSES_H' LDLIBS='-lncursesw -lreadline'`. Overriding CPPFLAGS drops the default `-DHAVE_NCURSESW_CURSES_H`, so pass it again.
- If running `src/tig` says "no such file or directory" although the file exists, it was linked against a nix glibc that has since been garbage-collected, and make still thinks it is up to date. Run `rm -f src/*.o compat/*.o src/tig` and rebuild.
- A `-dirty` in `tig --version` means that the build included uncommitted edits, possibly another session's. For a binary to benchmark, build from `git archive HEAD` in a temporary directory (as `doc/slop/benchmarks/BM11/run-bm11.sh` does); that also leaves `src/tig` alone.

## Running the tests

- Tests need a pty, and they must run through make, because each test sources `libtest.sh` relative to its own directory: `nix-shell -p ncurses --run "script -qec 'make test' /dev/null"`.
- By default, `assert_equals` ignores differences in whitespace, so alignment and tab bugs pass. Use `assert_equals 'x.screen' strict <<EOF` for those.
- Test scripts run under `set -eu`. A command that is expected to fail, even inside `( ... )`, aborts the whole test ("No test results found", make Error 137). Capture its status with `cmd || code="$?"`.
- `test_tig` gives tig the test's own stdin, so a call from a helper that is fed by a heredoc puts tig in pager mode. `test_tig` also clobbers a shell variable named `name`, and an unquoted `$args` isn't word-split there; pass arguments explicitly. Several `test_tig` runs in one test are fine if each has its own `steps` and screen name.
- git refuses `YYYY-MM-DD` dates after 2099.
- For a quick repro, write a throwaway `test/diff/zz-*-test` with `test_case --tigrc=... --args=... --script=':save-view x.view'`; `save-view` shows the stored cell text. A `test_case` without `--tigrc` reuses the previous case's `.tigrc`.

## Checking colours and output by hand

- The user's `~/.gitconfig` sets `color.diff.*` and `color.diff-highlight.*`. tig's `git-colors` option (on by default) maps those onto `diff-add`, `diff-del` and the rest after the tigrc loads, so a `color diff-add ...` in a tigrc seems to have no effect. Put `set git-colors = no` in any tigrc for a colour experiment.
- To drive tig, use Python's `pty.fork` with `TERM=xterm-direct`, send keys, and grep the output for SGR sequences such as `38:2::R:G:Bm`. The child's stderr goes to the pty, not to the shell's `2>`; to capture it, `dup2` a file onto it in the child.
- `TIGRC_SYSTEM=/dev/null` drops all default bindings. A `:` in a `TIG_SCRIPT` is then an unknown key, and tig hangs waiting on the tty. Point `TIGRC_SYSTEM` at the repository's `tigrc` instead.
- A child made by `pty.fork` is in an orphaned process group, and the kernel discards its stops. To test a real Ctrl-Z and `fg`, run tig from `bash --norc -i` inside the pty.

## Syntax daemons started by tests

- Never run `pkill -f 'start[.]mjs'` or `pkill -f 'daemon[.]ts'`. The pattern also matches the user's installed daemon, which serves their running tig sessions (this happened on 2026-09-28). Kill only your own daemon, found by its socket: `doc/slop/benchmarks/kill-sock-daemon.sh SOCK`.
- A daemon keeps running the TypeScript that it started with, so restart it after editing `src/*.ts`. The default socket is `$XDG_RUNTIME_DIR/tig-syntax-<build id>.sock`, where the id is a hash of the daemon's sources that `client/Makefile` bakes into the client. A client rebuilt after TypeScript edits therefore starts a fresh daemon. The client passes the socket path to the daemon in `TIG_SYNTAX_SOCKET`.
