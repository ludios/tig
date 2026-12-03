# Terminal bidi and BDSM

tig uses BDSM to switch the terminal between explicit and implicit bidi ("Special Characters" in `doc/manual.adoc`). It writes explicit mode after ncurses takes over the screen, and implicit mode after ncurses gives the screen back; in signal handlers, it writes implicit mode before ncurses gives the screen back.

**The user's decisions (2026-10-31):** tig doesn't query the mode with DECRQM, so it always sends `CSI 8 h` when it gives the terminal back, even to a terminal that was in explicit mode before tig started. tig doesn't offer an option to let the terminal do bidi; RTL text shows in stored order. Don't propose either again unless the requirements change.

What the sources say (read on 2026-10-31: mintty's termout.c; VTE's vteseq.cc, vte.cc and modes.hh; ncurses' lib_tstp.c and tty_update.c):

- **mintty** keeps BDSM in `term.curs.bidimode`, so DECSC and `?1049h` save it, and `?1049l` restores it. It answers DECRQM `CSI 8 $ p` with `CSI 8;1$y` for implicit and `8;2` for explicit.
- **VTE** sets BDSM (implicit) by default, and it doesn't save the mode with the cursor or the alternate screen. It answers DECRQM for ECMA modes. A change of mode applies to the cursor's paragraph only at column 0; otherwise, it applies to new or cleared rows.
- **ncurses 6.6**: the `term.h` macros (e.g. `enter_ca_mode`) name a legacy copy (`cur_term->type`), while ncurses itself reads `type2`. Changing smcup or rmcup through those macros therefore doesn't change what ncurses sends.
- ncurses installs its SIGTSTP handler only if SIGTSTP was SIG_DFL. The handler calls endwin, stops, and then calls doupdate unconditionally (smcup, clear, full repaint). Its SIGINT and SIGTERM handlers call endwin and then `_exit`, which skips atexit handlers. doupdate ignores SIGTSTP while it runs.

To check the order of escape sequences, capture tig's raw output with `tmux pipe-pane -o 'cat >> FILE'` in a pane that isn't piped yet (`-o` only opens a pipe; it doesn't replace one); tmux swallows unknown sequences such as `CSI 8 l` before they reach the terminal. To test Ctrl-Z, see "Building and testing tig.md".
