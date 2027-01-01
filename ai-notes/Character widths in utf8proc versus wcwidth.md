# Character widths in utf8proc versus wcwidth

tig counts columns with utf8proc (`utf8_length()`, and `string_expand()` through `utf8_decode_drawn()` in `src/string.c`, which takes utf8proc's `charwidth`), while ncursesw draws by glibc's `wcwidth()`. Where the two disagree, a line overflows its window or loses characters.

Measured over all code points on 2027-01-01 (glibc 2.44, locale C.UTF-8, the vendored utf8proc 2.12.0):

- utf8proc gives a width of 0, and wcwidth a width of 1, to 467 of the 471 spacing combining marks that both know (Mc, such as Indic vowel signs), and to 32 Cf code points (in ranges such as U+0600–0605, U+06DD, U+070F, U+0890–0891, U+08E2, U+FFF9–FFFB, U+110BD, U+110CD and U+13430–1343F).
- utf8proc gives a width of 1, and wcwidth a width of 2, to 8 No code points (U+3248–324F).
- utf8proc gives a width of 1 (2 for U+3164), and wcwidth a width of 0, to 234 Lo code points: Hangul's conjoining vowels and final consonants (U+1160–11FF, U+D7B0–D7C6, U+D7CB–D7FB) and the fillers U+3164 and U+FFA0.
- utf8proc 2.12.0 knows Unicode 18, and glibc 2.44 doesn't: wcwidth returns -1 for its new characters. utf8proc now gives 12,319 of those a width of 2, and 37 a width of 0, where 2.11.0 gave them all 1. No character that 2.11.0 already knew changed its width.

This isn't fixed. Switching tig to wcwidth would be the general fix, but it must count what tig draws: wcwidth returns -1 for a character that the locale can't represent, which tig draws as a one-column replacement.

Already handled (see "Special Characters" in `doc/manual.adoc`): tig draws bidi controls as U+FFFD, and Cc, Zl and Zp as spaces. It decodes text that isn't valid UTF-8 in the locale's character set, and draws each byte that it can't decode either as U+FFFD. Fields, titles, the status bar and the finder go through `string_expand()`.

When a report shows garbled or shifted rows with unusual characters, compare utf8proc's and wcwidth's widths for those characters. Also look for strong RTL characters: a terminal with implicit bidi and direction detection (mintty, PuTTY) may flip whole rows; see "Terminal bidi and BDSM.md". That flipping was most of a report of a binary fixture's diff "leaking" into the main view.
