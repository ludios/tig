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
#include "tig/string.h"
#include "compat/utf8proc.h"

/*
 * Strings.
 */

bool
string_isnumber(const char *str)
{
	int pos;

	for (pos = 0; str[pos]; pos++) {
		if (!isdigit((unsigned char)str[pos]))
			return false;
	}

	return pos > 0;
}

bool
iscommit(const char *str)
{
	int pos;

	for (pos = 0; str[pos]; pos++) {
		if (!isxdigit((unsigned char)str[pos]))
			return false;
	}

	return 7 <= pos && pos < SIZEOF_REV;
}

int
suffixcmp(const char *str, int slen, const char *suffix)
{
	size_t len = slen >= 0 ? slen : strlen(str);
	size_t suffixlen = strlen(suffix);

	return suffixlen < len ? strcmp(str + len - suffixlen, suffix) : -1;
}

void
string_ncopy_do(char *dst, size_t dstlen, const char *src, size_t srclen)
{
	if (srclen > dstlen - 1)
		srclen = dstlen - 1;

	strncpy(dst, src, srclen);
	dst[srclen] = 0;
}

void
string_copy_rev(char *dst, const char *src)
{
	size_t srclen;

	if (!*src)
		return;

	for (srclen = 0; srclen < SIZEOF_REV; srclen++)
		if (!src[srclen] || isspace((unsigned char)src[srclen]))
			break;

	string_ncopy_do(dst, SIZEOF_REV, src, srclen);
}

void
string_copy_rev_from_commit_line(char *dst, const char *src)
{
	src += STRING_SIZE("commit ");
	while (*src && !isalnum((unsigned char)*src))
		src++;
	string_copy_rev(dst, src);
}

#define UNICODE_REPLACEMENT_CHARACTER 0xfffd

/* Whether `c` is a bidi formatting character, which a terminal doing
 * bidi layout would act on instead of showing. */
static bool
unicode_is_bidi_control(utf8proc_int32_t c)
{
	return c == 0x061c || c == 0x200e || c == 0x200f ||
	       (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
}

/* Decode the character at the start of `string`, which has `length` > 0
 * bytes left and is not valid UTF-8, in the locale's character set: in a
 * locale other than UTF-8 (e.g. ISO-8859-1), text that is not UTF-8 is most
 * likely in that character set.  Stores the character in `unicode` and
 * returns the number of bytes it takes up in `string`, or 0 if the locale's
 * character set cannot decode it either. */
static size_t
locale_decode(const char *string, size_t length, utf8proc_int32_t *unicode)
{
#ifdef __STDC_ISO_10646__
	/* wchar_t holds Unicode code points in every locale. */
	mbstate_t state;
	wchar_t wc;
	size_t bytes;

	memset(&state, 0, sizeof(state));
	bytes = mbrtowc(&wc, string, length, &state);
	/* Also covers (size_t) -1 for an invalid sequence and (size_t) -2
	 * for one cut short. */
	if (bytes == 0 || bytes > length || !utf8proc_codepoint_valid(wc)) {
		return 0;
	}
	*unicode = wc;
	return bytes;
#else
	return 0;
#endif
}

/* Decode the character at the start of `string`, which has `length` > 0
 * bytes left, into the character drawn for it: a control character other
 * than tab and NUL, or a line or paragraph separator, becomes a space, and
 * a bidi formatting character, or a byte that neither UTF-8 nor the
 * locale's character set decodes, becomes U+FFFD.  Left to
 * ncurses, these would take a width other than the one counted here, or
 * reach the terminal as something it acts on.  Stores the character in
 * `unicode` and the number of columns it takes in `width` (0 for a tab,
 * which takes up to the next tab stop), and returns the number of bytes it
 * takes up in `string`. */
static size_t
utf8_decode_drawn(const char *string, size_t length, utf8proc_int32_t *unicode, int *width)
{
	const unsigned char c = string[0];
	const utf8proc_property_t *property;
	utf8proc_ssize_t bytes;

	assert(length > 0);
	/* Printable ASCII takes one column, as do the space and U+FFFD drawn
	 * in place of other characters. */
	*width = 1;
	if (c >= 0x20 && c < 0x7f) {
		*unicode = c;
		return 1;
	}

	bytes = utf8proc_iterate((const utf8proc_uint8_t *) string, length, unicode);
	if (bytes < 1 || *unicode < 0) {
		bytes = locale_decode(string, length, unicode);
	}
	if (bytes < 1) {
		*unicode = UNICODE_REPLACEMENT_CHARACTER;
		return 1;
	}

	property = utf8proc_get_property(*unicode);
	if (unicode_is_bidi_control(*unicode)) {
		*unicode = UNICODE_REPLACEMENT_CHARACTER;
	} else if ((property->category == UTF8PROC_CATEGORY_CC && *unicode != '\t' && *unicode != '\0') ||
		   property->category == UTF8PROC_CATEGORY_ZL || property->category == UTF8PROC_CATEGORY_ZP) {
		*unicode = ' ';
	} else {
		*width = property->charwidth;
	}
	return bytes;
}

size_t
string_expand(char *dst, size_t dstlen, const char *src, int srclen, int tabsize, size_t col)
{
	size_t end = srclen == -1 ? strlen(src) : (size_t) srclen;
	size_t size = 0, pos = 0;

	while (pos < end && src[pos] && size < dstlen - 1) {
		utf8proc_int32_t c;
		int width;
		size_t bytes = utf8_decode_drawn(src + pos, end - pos, &c, &width);

		if (c == '\t') {
			size_t expanded = tabsize - (col % tabsize);

			/* A tab that does not fit is left whole for the next
			 * piece, unless even an empty buffer cannot hold it. */
			if (size + expanded > dstlen - 1) {
				if (size) {
					break;
				}
				expanded = dstlen - 1;
			}
			memset(dst + size, ' ', expanded);
			size += expanded;
			col += expanded;

		} else {
			/* Tab stops count display columns, not bytes. */
			utf8proc_uint8_t encoded[4];
			utf8proc_ssize_t encoded_bytes = utf8proc_encode_char(c, encoded);

			if (size + encoded_bytes > dstlen - 1) {
				break;
			}
			memcpy(dst + size, encoded, encoded_bytes);
			size += encoded_bytes;
			col += width;
		}
		pos += bytes;
	}

	dst[size] = 0;
	return pos;
}

char *
string_trim_end(char *name)
{
	int namelen = strlen(name) - 1;

	while (namelen > 0 && isspace((unsigned char)name[namelen]))
		name[namelen--] = 0;

	return name;
}

char *
string_trim(char *name)
{
	while (isspace((unsigned char)*name))
		name++;

	return string_trim_end(name);
}

bool PRINTF_LIKE(4, 5)
string_nformat(char *buf, size_t bufsize, size_t *bufpos, const char *fmt, ...)
{
	size_t pos = bufpos ? *bufpos : 0;
	int retval;

	FORMAT_BUFFER(buf + pos, bufsize - pos, fmt, retval, false);
	if (bufpos && retval > 0)
		*bufpos = pos + retval;

	return pos >= bufsize ? false : true;
}

int
strcmp_null(const char *s1, const char *s2)
{
	if (!s1 || !s2) {
		return (!!s1) - (!!s2);
	}

	return strcmp(s1, s2);
}

int
strcmp_numeric(const char *s1, const char *s2)
{
	int number = 0;
	int num1, num2;

	for (; *s1 && *s2 && *s1 == *s2; s1++, s2++) {
		int c = *s1;

		if (isdigit((unsigned char)c)) {
			number = 10 * number + (c - '0');
		} else {
			number = 0;
		}
	}

	num1 = number * 10 + atoi(s1);
	num2 = number * 10 + atoi(s2);

	if (num1 != num2)
		return num2 - num1;

	if (!!*s1 != !!*s2)
		return !!*s2 - !!*s1;
	return *s1 - *s2;
}

/*
 * Unicode / UTF-8 handling
 */

int
unicode_width(unsigned long c, int tab_size)
{
	if (c == '\0')
		/*
		 * xterm mk_wcwidth() returns 0 for NUL, which causes two tig
		 * tests to fail, which seems like a tig bug.  Return 1 here
		 * as a workaround.
		 */
		return 1;
	if (c == '\t')
		return tab_size;

	/* Guaranteed to return 0 for unmapped codepints. */
	return utf8proc_charwidth((utf8proc_int32_t) c);
}

/* Number of bytes used for encoding a UTF-8 character indexed by first byte.
 * Illegal bytes are set one. */
unsigned char
utf8_char_length(const char *string)
{
	utf8proc_int8_t length = utf8proc_utf8class[*(utf8proc_uint8_t *) string];

	return length ? length : 1;
}

/* Decode UTF-8 multi-byte representation into a Unicode character. */
unsigned long
utf8_to_unicode(const char *string, size_t length)
{
	utf8proc_int32_t unicode;

	utf8proc_iterate((const utf8proc_uint8_t *) string, length, &unicode);

	/* Invalid characters could return the special 0xfffd value but NUL
	 * should be just as good. */
	return unicode < 0 ? 0 : unicode;
}

/* Calculates how much of string can be shown within the given maximum width
 * and sets trimmed parameter to non-zero value if all of string could not be
 * shown, measuring the characters string_expand() draws. If the reserve
 * flag is true, it will reserve at least one trailing character, which can
 * be useful when drawing a delimiter.
 *
 * Returns the number of bytes to output from string to satisfy max_width. */
size_t
utf8_length(const char **start, int max_chars, size_t skip, int *width, size_t max_width, int *trimmed, bool reserve, int tab_size)
{
	const char *string = *start;
	const char *end = max_chars < 0 ? strchr(string, '\0') : string + max_chars;
	utf8proc_ssize_t last_bytes = 0;
	int last_ucwidth = 0;

	*width = 0;
	*trimmed = 0;

	while (string < end) {
		/* Measure the character string_expand() draws in its
		 * place, so that, e.g., each invalid byte (can be
		 * ISO-8859-1, Windows-1252, ...) takes one column. */
		utf8proc_int32_t unicode;
		int ucwidth;
		size_t bytes = utf8_decode_drawn(string, end - string, &unicode, &ucwidth);

		if (unicode == '\t') {
			ucwidth = tab_size - (*width % tab_size);
		}

		if (skip > 0) {
			skip -= ucwidth <= skip ? ucwidth : skip;
			*start += bytes;
		}
		*width  += ucwidth;
		if (max_width > 0 && *width > max_width) {
			*trimmed = 1;
			*width -= ucwidth;
			if (reserve && *width == max_width) {
				string -= last_bytes;
				*width -= last_ucwidth;
			}
			break;
		}

		string  += bytes;
		if (ucwidth) {
			last_bytes = bytes;
			last_ucwidth = ucwidth;
		} else {
			last_bytes += bytes;
		}
	}

	return string - *start;
}

/* How a character lets a line be broken next to it.  The classes and the
 * rule in wrap_can_break() are those of VS Code's word wrapping. */
enum wrap_class {
	WRAP_NONE,
	WRAP_BEFORE,		/* Opening punctuation: a row may begin with it. */
	WRAP_AFTER,		/* Whitespace, closing punctuation: a row may end with it. */
	WRAP_IDEOGRAPHIC,	/* Han and kana: a row may begin or end with it. */
};

static enum wrap_class
wrap_class(utf8proc_int32_t c)
{
	/* VS Code's defaults for wordWrapBreakAfterCharacters and
	 * wordWrapBreakBeforeCharacters, less the kana, which are ideographic.
	 * The ASCII ones are in the switch below. */
	static const char other_after[] = "¢°′″‰℃、。｡､￠，．：；？！％･ㇰㇱㇲㇳㇴㇵㇶㇷㇸㇹㇺㇻㇼㇽㇾㇿ々〻ｧｨｩｪｫｬｭｮｯｰ”〉》」』】〕）］｝｣";
	static const char other_before[] = "‘“〈《「『【〔（［｛｢£¥＄￡￥＋";
	char encoded[5] = "";

	switch (c) {
	case ' ': case '\t': case '}': case ')': case ']': case '?':
	case '|': case '/': case '&': case '.': case ',': case ';':
		return WRAP_AFTER;
	case '(': case '[': case '{': case '+':
		return WRAP_BEFORE;
	}
	if (c < 0x80) {
		return WRAP_NONE;
	}
	if ((c >= 0x3040 && c <= 0x30ff) || (c >= 0x3400 && c <= 0x4dbf) || (c >= 0x4e00 && c <= 0x9fff)) {
		return WRAP_IDEOGRAPHIC;
	}
	/* UTF-8 is self-synchronizing, so the bytes of one character are only
	 * found in a list where the list has that character. */
	if (utf8proc_encode_char(c, (utf8proc_uint8_t *) encoded) < 1) {
		return WRAP_NONE;
	}
	if (strstr(other_after, encoded)) {
		return WRAP_AFTER;
	}
	if (strstr(other_before, encoded)) {
		return WRAP_BEFORE;
	}
	return WRAP_NONE;
}

/* Whether a line may be broken between a character of class `prev` and the
 * character `c`, of class `class`, that follows it. */
static bool
wrap_can_break(enum wrap_class prev, utf8proc_int32_t c, enum wrap_class class)
{
	if (c == ' ') {
		return false;
	}
	return (prev == WRAP_AFTER && class != WRAP_AFTER)
	    || (prev != WRAP_BEFORE && class == WRAP_BEFORE)
	    || (prev == WRAP_IDEOGRAPHIC && class != WRAP_AFTER)
	    || (class == WRAP_IDEOGRAPHIC && prev != WRAP_BEFORE);
}

size_t
utf8_wrap_length(const char *text, size_t length, int max_width, int next_max_width, int tab_size)
{
	enum wrap_class prev_class = WRAP_NONE;
	size_t pos = 0;
	size_t break_pos = 0;	/* The last place where a break is allowed; 0 for none. */
	int break_width = 0;	/* The width of the text before break_pos. */
	size_t full_pos = 0;	/* Where the first character that doesn't fit on the row begins; 0 for none yet. */
	int width = 0;

	/* Most lines are short.  A byte takes up one column at most, unless
	 * it is a tab. */
	if (max_width > 0 && length <= (size_t) max_width) {
		size_t tabs = 0;

		for (pos = 0; pos < length; pos++) {
			tabs += text[pos] == '\t';
		}
		if (length + tabs * (tab_size - 1) <= (size_t) max_width) {
			return length;
		}
		pos = 0;
	}

	while (pos < length) {
		utf8proc_int32_t c;
		int char_width;
		size_t bytes = utf8_decode_drawn(text + pos, length - pos, &c, &char_width);
		enum wrap_class class = wrap_class(c);

		if (c == '\t') {
			char_width = tab_size - (width % tab_size);
		}
		/* A character that doesn't take a column, such as a combining
		 * accent, stays with the character before it. */
		if (pos > 0 && char_width > 0 && wrap_can_break(prev_class, c, class)) {
			if (full_pos) {
				/* The word that doesn't fit on the row ends
				 * here, and fits on the next row. */
				return break_pos;
			}
			break_pos = pos;
			break_width = width;
		}
		/* Whitespace that doesn't fit stays on the row, where it
		 * isn't drawn: a row doesn't begin with the space between two
		 * words, and such a space doesn't make a word too wide. */
		if (c != ' ' && c != '\t') {
			if (pos > 0 && !full_pos && width + char_width > max_width) {
				if (!break_pos) {
					return pos;
				}
				full_pos = pos;
			}
			/* A word that is too wide for a row of its own gets
			 * split anyway, so let it start on this row. */
			if (full_pos && width + char_width - break_width > next_max_width) {
				return full_pos;
			}
		}

		width += char_width;
		pos += bytes;
		if (char_width > 0) {
			prev_class = class;
		}
	}

	return full_pos ? break_pos : length;
}

int
utf8_width_of(const char *text, int max_bytes, int max_width)
{
	int text_width = 0;
	const char *tmp = text;
	int trimmed = false;

	utf8_length(&tmp, max_bytes, 0, &text_width, max_width, &trimmed, false, 1);
	return text_width;
}

static bool
utf8_string_contains(const char *text, int category)
{
	ssize_t textlen = strlen(text);

	while (textlen > 0) {
		utf8proc_int32_t unicode;
		utf8proc_ssize_t slen = utf8proc_iterate((const utf8proc_uint8_t *) text,
							 textlen, &unicode);
		const utf8proc_property_t *property;

		if (slen <= 0)
			break;

		property = utf8proc_get_property(unicode);
		if (property->category == category)
			return true;

		text += slen;
		textlen -= slen;
	}

	return false;
}

bool
utf8_string_contains_uppercase(const char *search)
{
	return utf8_string_contains(search, UTF8PROC_CATEGORY_LU);
}

/* vim: set ts=8 sw=8 noexpandtab: */
