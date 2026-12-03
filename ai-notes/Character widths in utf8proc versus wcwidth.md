# Character widths in utf8proc versus wcwidth

tig counts columns with utf8proc (`utf8_length()`, and `string_expand()` through `utf8_decode_drawn()` in `src/string.c`), while ncursesw draws by glibc's `wcwidth()`. Where the two disagree, a line overflows its window or loses characters.

Measured over all code points on 2026-10-30: utf8proc gives a width of 0, and wcwidth a width of 1, to 191 spacing combining marks (Mc, such as Indic vowel signs) and to about 9 ranges of Cf (U+0600–0605, U+06DD, U+070F, U+0890–0891, U+08E2, U+FFF9–FFFB, U+110BD, U+110CD, U+13430–1343F). A few Lo and No characters differ the other way. This isn't fixed; switching tig to wcwidth would be the general fix.

Already handled: tig draws invalid bytes and bidi controls as U+FFFD (but keeps invalid bytes raw in locales other than UTF-8), and Cc, Zl and Zp as spaces. Fields, titles, the status bar and the finder go through `string_expand()`.

When a report shows garbled or shifted rows with unusual characters, compare utf8proc's and wcwidth's widths for those characters. Also look for strong RTL characters: a terminal with implicit bidi and direction detection (mintty, PuTTY) may flip whole rows; see "Terminal bidi and BDSM.md". That flipping was most of a report of a binary fixture's diff "leaking" into the main view.
