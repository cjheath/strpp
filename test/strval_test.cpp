/*
 * Unicode Strings
 * Thorough test suite for the StrVal class
 *
 * Covers construction, indexing, substrings, search, concatenation,
 * mutation, case conversion, JSON escaping, integer parsing, and
 * copy-on-write sharing across the full character range: pure ASCII,
 * multi-byte BMP characters up to U+FFFF (excluding UTF-16 surrogates),
 * and characters above the BMP (emoji etc), plus malformed UTF-8 input.
 *
 * It also has a dedicated section, mixed_encoding_tests(), asserting the
 * *correct* semantics for operations that combine a UTF-8 StrVal with a
 * StrRawBinary (locale 8-bit) StrVal. These were written while the class
 * only partially implemented StrRawBinary interop, and were left in place
 * failing, to document and guard against the defects; they all pass now,
 * so they guard against the defects coming back.
 *
 * malformed_utf8_tests()/illegal_byte_propagation_tests() require that
 * every byte of invalid UTF-8 - wherever it came from, and after passing
 * through any operation - is exposed losslessly as its own UCS4 "illegal"
 * codepoint (see UCS4IsIllegal()/UTF8EncodeIllegal() in char_encoding.h):
 * one invalid byte in, one illegal-marked character out, never merged with
 * a neighbour and never silently dropped.
 *
 * NOTE: toJSON()/asJSON() on a string containing an illegal-encoded byte
 * currently hits `assert(ch <= 0x10FFFF)` in strval.h and aborts the process
 * (the illegal-marker range 0x80000000-0x800000FF isn't recognised there).
 * That case is deliberately left untested here rather than exercised - a
 * proper non-aborting panic/error handler is planned separately; add the
 * JSON-losslessness test once that lands instead of crashing this binary.
 *
 * (c) Copyright Clifford Heath 2026. See LICENSE file for usage rights.
 */
#include	<strval.h>
#include	<variant.h>
#include	<errbuf.h>		// What a failure reports

#include	<cstdio>
#include	<cstring>
#include	<climits>
#include	<type_traits>
#include	<utility>

bool		show_passes = false;
int		test_count;
int		failure_count;
const char*	new_group;

void		construction_tests();
void		length_copy_tests();
void		indexing_tests();
void		unicode_range_tests();
void		substring_tests();
void		find_char_tests();
void		find_substring_tests();
void		find_any_not_tests();
void		concatenation_tests();
void		repeat_tests();
void		insert_append_prepend_tests();
void		case_conversion_tests();
void		json_tests();
void		int_conversion_tests();
void		int_conversion_report_tests();
void		insert_tests();
void		substr_index_tests();
void		comparison_tests();
void		copy_on_write_tests();
void		raw_binary_tests();
void		malformed_utf8_tests();
void		illegal_byte_propagation_tests();
void		long_string_bookmark_tests();
void		mixed_encoding_tests();
void		bool_cast_tests();
void		index_limit_tests();
void		from_int_tests();
void		fixed_point_tests();

int
main(int argc, const char** argv)
{
	if (argc > 1 && 0 == strcmp("-p", argv[1]))
		show_passes = true;

	construction_tests();
	length_copy_tests();
	indexing_tests();
	unicode_range_tests();
	substring_tests();
	find_char_tests();
	find_substring_tests();
	find_any_not_tests();
	concatenation_tests();
	repeat_tests();
	insert_append_prepend_tests();
	case_conversion_tests();
	json_tests();
	int_conversion_tests();
	comparison_tests();
	copy_on_write_tests();
	raw_binary_tests();
	malformed_utf8_tests();
	illegal_byte_propagation_tests();
	long_string_bookmark_tests();
	mixed_encoding_tests();
	bool_cast_tests();
	index_limit_tests();
	from_int_tests();
	fixed_point_tests();

	printf("Completed %d tests with %d failures\n", test_count, failure_count);
	return failure_count == 0 ? 0 : 1;
}

void
test_group(const char* group)
{
	new_group = group;
}

static void
report(const char* when, bool passed, const char* detail)
{
	test_count++;
	if (!passed)
	{
		if (new_group)
		{
			printf("%s:\n", new_group);
			new_group = 0;
		}
		printf("%d:\t%s: FAIL%s%s\n", test_count, when, detail ? " " : "", detail ? detail : "");
		failure_count++;
	}
	else if (show_passes)
	{
		if (new_group)
		{
			printf("%s:\n", new_group);
			new_group = 0;
		}
		printf("%d:\t%s: PASS\n", test_count, when);
	}
}

void
expect(const char* when, bool cond)
{
	report(when, cond, 0);
}

void
expect_eq_int(const char* when, long got, long want)
{
	char	detail[64];
	bool	ok = got == want;
	if (!ok)
		snprintf(detail, sizeof(detail), "(wanted %ld got %ld)", want, got);
	report(when, ok, ok ? 0 : detail);
}

void
expect_eq_ch(const char* when, UCS4 got, UCS4 want)
{
	char	detail[64];
	bool	ok = got == want;
	if (!ok)
		snprintf(detail, sizeof(detail), "(wanted 0x%X got 0x%X)", want, got);
	report(when, ok, ok ? 0 : detail);
}

// Compare the *content* of a StrVal against a plain UTF-8 C string
void
expect_eq_str(const char* when, StrVal got, const char* want)
{
	StrVal	wantv(want);
	bool	ok = got.length() == wantv.length() && got == wantv;
	char	detail[512];
	if (!ok)
		snprintf(detail, sizeof(detail), "(wanted \"%s\" got \"%s\")", want, got.asUTF8());
	report(when, ok, ok ? 0 : detail);
}

void
expect_eq_err(const char* when, ErrNum got, ErrNum want)
{
	char	detail[64];
	bool	ok = got == want;
	if (!ok)
		snprintf(detail, sizeof(detail), "(wanted 0x%X got 0x%X)", (int32_t)want, (int32_t)got);
	report(when, ok, ok ? 0 : detail);
}

/*
 * Construction, basic properties
 */
/*
 * A body built from a run of bytes of known length must read no more than that
 * run: what the caller offers need not be NUL terminated, and their buffer may
 * end exactly where the length says. The body adds its own NUL. (Read one byte
 * over and a sanitiser calls it a stack-buffer-overflow, which is how this
 * came to be tested.)
 */
void
length_copy_tests()
{
	test_group("StrVal: a run of bytes of known length");

	char	buf[4] = { 'a', 'b', 'c', 'd' };	// Nothing follows it in the offer
	StrVal	s(buf, 4);
	expect_eq_int("the copy is as long as the offer", (long)s.length(), 4);
	expect_eq_int("...in bytes too", (long)s.numBytes(), 4);
	expect_eq_str("...holding exactly what was offered", s, "abcd");
	expect_eq_str("...terminated by the body, not by the offer", s.asUTF8(), "abcd");

	StrVal	longer("abcdefgh");
	StrVal	middle(longer.asUTF8()+2, 4);		// A run out of the middle
	expect_eq_str("a run from the middle of a longer string", middle, "cdef");
	expect_eq_int("...is four characters", (long)middle.length(), 4);

	StrVal	grow("abcd", 4, 64);			// Asked for room to grow
	grow += "efgh";
	expect_eq_str("a copy with room to grow keeps all of it", grow, "abcdefgh");

	// An empty string asked for room cannot be the shared empty body: there is
	// no room in it, and appending would have to make a body and grow it
	expect("an empty string with room to grow is a body of its own",
		!StrVal("", 0, 64).isStatic());
	expect("an empty string with no room is the shared empty body",
		StrVal("").isStatic());
	StrVal	built("", 0, 64);
	for (int i = 0; i < 64; i++)
		built += (UCS4)'x';
	expect_eq_int("...which holds what is appended to it", (long)built.length(), 64);
	expect("...without making another body", !built.isStatic());
}

void
construction_tests()
{
	test_group("Construction: empty string");
	StrVal	empty;
	expect("default-constructed is empty", empty.isEmpty());
	expect("default-constructed length is 0", empty.length() == 0);
	expect("default-constructed bool is false", !(bool)empty);
	expect_eq_int("default-constructed numBytes", (long)empty.numBytes(), 0);

	test_group("Construction: from C string (ASCII)");
	StrVal	foo("foo");
	expect("\"foo\" is not empty", !foo.isEmpty());
	expect("\"foo\" bool is true", (bool)foo);
	expect_eq_int("\"foo\" length", (long)foo.length(), 3);
	expect_eq_int("\"foo\" numBytes", (long)foo.numBytes(), 3);
	expect_eq_str("\"foo\" round-trips through asUTF8", foo, "foo");

	test_group("Construction: empty C string");
	StrVal	emptyC("");
	expect("\"\" is empty", emptyC.isEmpty());
	expect_eq_int("\"\" length", (long)emptyC.length(), 0);

	test_group("Construction: 2-byte UTF-8 character (e-acute)");
	StrVal	eacute("caf\xC3\xA9");	// "café"
	expect_eq_int("café character length", (long)eacute.length(), 4);
	expect_eq_int("café byte length", (long)eacute.numBytes(), 5);
	expect_eq_ch("café[3] is U+00E9", eacute[3], (UCS4)0x00E9);

	test_group("Construction: 3-byte UTF-8 characters (CJK)");
	StrVal	cjk("\xE4\xB8\xAD\xE6\x96\x87");	// "中文" (Chinese)
	expect_eq_int("中文 character length", (long)cjk.length(), 2);
	expect_eq_int("中文 byte length", (long)cjk.numBytes(), 6);
	expect_eq_ch("中文[0] is U+4E2D", cjk[0], (UCS4)0x4E2D);
	expect_eq_ch("中文[1] is U+6587", cjk[1], (UCS4)0x6587);

	test_group("Construction: 4-byte UTF-8 character (emoji)");
	StrVal	emoji("\xF0\x9F\x98\x80");	// U+1F600 GRINNING FACE
	expect_eq_int("emoji character length", (long)emoji.length(), 1);
	expect_eq_int("emoji byte length", (long)emoji.numBytes(), 4);
	expect_eq_ch("emoji[0] is U+1F600", emoji[0], (UCS4)0x1F600);

	test_group("Construction: single UCS4 character");
	StrVal	singleAscii((UCS4)'Q');
	expect_eq_int("single ASCII char length", (long)singleAscii.length(), 1);
	expect_eq_str("single ASCII char content", singleAscii, "Q");

	StrVal	singleWide((UCS4)0x4E2A);	// 个
	expect_eq_int("single wide char length", (long)singleWide.length(), 1);
	expect_eq_int("single wide char byte length", (long)singleWide.numBytes(), 3);
	expect_eq_str("single wide char content", singleWide, "\xE4\xB8\xAA");

	test_group("Construction: from length-delimited buffer (embedded NUL)");
	StrVal	embeddedNul("a\0b", (StrValIndex)3);
	expect_eq_int("embedded-NUL length", (long)embeddedNul.length(), 3);
	expect_eq_ch("embedded-NUL [0]", embeddedNul[0], (UCS4)'a');
	expect_eq_ch("embedded-NUL [1]", embeddedNul[1], (UCS4)0);
	expect_eq_ch("embedded-NUL [2]", embeddedNul[2], (UCS4)'b');

	test_group("Construction: with pre-allocation");
	StrVal	prealloc("hi", (StrValIndex)2, 40);
	expect_eq_int("prealloc length unaffected", (long)prealloc.length(), 2);
	expect_eq_str("prealloc content", prealloc, "hi");
	prealloc += " there";			// Should not need to reallocate, but must still work
	expect_eq_str("prealloc after append", prealloc, "hi there");

	test_group("Construction: copy constructor");
	StrVal	original("hello");
	StrVal	copy(original);
	expect_eq_str("copy has same content", copy, "hello");
	expect("copy == original", copy == original);
}

/*
 * Character indexing (operator[])
 */
void
indexing_tests()
{
	test_group("Indexing: ASCII string");
	StrVal	s("abc");
	expect_eq_ch("s[0]", s[0], (UCS4)'a');
	expect_eq_ch("s[1]", s[1], (UCS4)'b');
	expect_eq_ch("s[2]", s[2], (UCS4)'c');
	expect_eq_ch("s[length()] is NUL", s[s.length()], (UCS4)0);
	expect_eq_ch("s[length()+3] out of range", s[s.length()+3], (UCS4)UCS4_NONE);
	expect_eq_ch("s[-1] out of range", s[-1], (UCS4)UCS4_NONE);

	test_group("Indexing: multi-byte string, character not byte offsets");
	// "a" + Greek alpha (2 bytes) + "b" + CJK "中" (3 bytes) + "c"
	StrVal	mixed("a\xCE\xB1" "b\xE4\xB8\xAD" "c");
	expect_eq_int("mixed character length", (long)mixed.length(), 5);
	expect_eq_int("mixed byte length", (long)mixed.numBytes(), 1+2+1+3+1);
	expect_eq_ch("mixed[0]", mixed[0], (UCS4)'a');
	expect_eq_ch("mixed[1] is alpha", mixed[1], (UCS4)0x03B1);
	expect_eq_ch("mixed[2]", mixed[2], (UCS4)'b');
	expect_eq_ch("mixed[3] is 中", mixed[3], (UCS4)0x4E2D);
	expect_eq_ch("mixed[4]", mixed[4], (UCS4)'c');
	expect_eq_ch("mixed[5] is NUL", mixed[5], (UCS4)0);
}

/*
 * Coverage across the whole character range: ASCII, BMP up to U+FFFF
 * (excluding surrogates), and above the BMP (emoji etc)
 */
void
unicode_range_tests()
{
	test_group("Unicode range: pure ASCII");
	StrVal	ascii("Plain ASCII 123");
	expect_eq_int("ascii char length == byte length", (long)ascii.length(), (long)ascii.numBytes());

	test_group("Unicode range: high BMP character just below the surrogate range (U+D7FF)");
	char	buf1[8];
	char*	p1 = buf1;
	UTF8Put(p1, (UCS4)0xD7FF);
	*p1 = '\0';
	StrVal	justBelowSurrogates(buf1);
	expect_eq_int("U+D7FF length", (long)justBelowSurrogates.length(), 1);
	expect_eq_ch("U+D7FF round-trips", justBelowSurrogates[0], (UCS4)0xD7FF);

	test_group("Unicode range: BMP character just above the surrogate range (U+E000)");
	char	buf2[8];
	char*	p2 = buf2;
	UTF8Put(p2, (UCS4)0xE000);
	*p2 = '\0';
	StrVal	justAboveSurrogates(buf2);
	expect_eq_int("U+E000 length", (long)justAboveSurrogates.length(), 1);
	expect_eq_ch("U+E000 round-trips", justAboveSurrogates[0], (UCS4)0xE000);

	test_group("Unicode range: maximum BMP character U+FFFF");
	char	buf3[8];
	char*	p3 = buf3;
	UTF8Put(p3, (UCS4)0xFFFF);
	*p3 = '\0';
	StrVal	maxBMP(buf3);
	expect_eq_int("U+FFFF length", (long)maxBMP.length(), 1);
	expect_eq_int("U+FFFF byte length", (long)maxBMP.numBytes(), 3);
	expect_eq_ch("U+FFFF round-trips", maxBMP[0], (UCS4)0xFFFF);

	test_group("Unicode range: above the BMP (emoji, astral plane)");
	StrVal	emoji("\xF0\x9F\x8E\x89\xF0\x9F\x8D\xBE");	// Party popper U+1F389, bottle U+1F37E
	expect_eq_int("emoji pair length", (long)emoji.length(), 2);
	expect_eq_ch("emoji[0]", emoji[0], (UCS4)0x1F389);
	expect_eq_ch("emoji[1]", emoji[1], (UCS4)0x1F37E);

	test_group("Unicode range: mixture of all classes in one string");
	StrVal	all("A\xCE\xB1\xE4\xB8\xAD\xF0\x9F\x98\x80");	// 'A', alpha, 中, emoji
	expect_eq_int("mixture length", (long)all.length(), 4);
	expect_eq_ch("mixture[0] ASCII", all[0], (UCS4)'A');
	expect_eq_ch("mixture[1] 2-byte", all[1], (UCS4)0x03B1);
	expect_eq_ch("mixture[2] 3-byte", all[2], (UCS4)0x4E2D);
	expect_eq_ch("mixture[3] 4-byte", all[3], (UCS4)0x1F600);
}

/*
 * Substrings: substr/head/tail/shorter
 */
void
substring_tests()
{
	test_group("Substrings: ASCII");
	StrVal	hw("Hello, world");
	expect_eq_str("substr(0,5)", hw.substr(0, 5), "Hello");
	expect_eq_str("substr(7,5)", hw.substr(7, 5), "world");
	expect_eq_str("substr(7)", hw.substr(7), "world");
	expect_eq_str("head(5)", hw.head(5), "Hello");
	expect_eq_str("tail(5)", hw.tail(5), "world");
	expect_eq_str("shorter(7)", hw.shorter(7), "Hello");

	test_group("Substrings: edge cases");
	expect("substr(at >= length) is empty", hw.substr(20, 3).isEmpty());
	expect("substr(at, 0) is empty", hw.substr(2, 0).isEmpty());
	expect("substr(at, -2) is empty (illegal len)", hw.substr(2, -2).isEmpty());
	expect_eq_str("substr(0, 999) clamps to whole string", hw.substr(0, 999), "Hello, world");
	expect_eq_str("substr(0, -1) is whole string", hw.substr(0, -1), "Hello, world");
	// The same clamp an Array's tail() makes: what exists, not nothing
	expect("tail(chars > length) is the whole string", hw.tail(hw.length()+5) == hw);
	expect("shorter(chars > length) is empty", hw.shorter(hw.length()+5).isEmpty());
	expect_eq_str("head(0) is empty", hw.head(0), "");

	test_group("Substrings: multi-byte character boundaries");
	// "中文测试" = 4 CJK characters, 3 bytes each
	StrVal	cjk("\xE4\xB8\xAD\xE6\x96\x87\xE6\xB5\x8B\xE8\xAF\x95");
	expect_eq_str("cjk substr(1,2)", cjk.substr(1, 2), "\xE6\x96\x87\xE6\xB5\x8B");
	expect_eq_str("cjk head(1)", cjk.head(1), "\xE4\xB8\xAD");
	expect_eq_str("cjk tail(1)", cjk.tail(1), "\xE8\xAF\x95");
	expect_eq_int("cjk substr keeps byte-correct length", (long)cjk.substr(1, 2).numBytes(), 6);
}

/*
 * Character search: find/rfind
 */
void
find_char_tests()
{
	test_group("find(char)");
	StrVal	s("abcabc");
	expect_eq_int("find 'b'", (long)s.find('b'), 1);
	expect_eq_int("find 'b' after 1", (long)s.find('b', 1), 4);
	expect_eq_int("find 'z' (absent)", (long)s.find('z'), -1);
	expect_eq_int("find in empty string", (long)StrVal("").find('a'), -1);

	test_group("rfind(char)");
	expect_eq_int("rfind 'b'", (long)s.rfind('b'), 4);
	expect_eq_int("rfind 'b' before 4", (long)s.rfind('b', 4), 1);
	expect_eq_int("rfind 'z' (absent)", (long)s.rfind('z'), -1);
	expect_eq_int("rfind in empty string", (long)StrVal("").rfind('a'), -1);

	test_group("find/rfind(char) with Unicode content");
	StrVal	greek("\xCE\xB1\xCE\xB2\xCE\xB1");	// alpha beta alpha
	expect_eq_int("find alpha", (long)greek.find(0x03B1), 0);
	expect_eq_int("find alpha after 0", (long)greek.find(0x03B1, 0), 2);
	expect_eq_int("rfind alpha", (long)greek.rfind(0x03B1), 2);
	expect_eq_int("find beta", (long)greek.find(0x03B2), 1);
}

/*
 * Substring search: find/rfind
 */
void
find_substring_tests()
{
	test_group("find(StrVal)");
	StrVal	s("the quick brown fox jumps over the lazy dog");
	expect_eq_int("find \"quick\"", (long)s.find(StrVal("quick")), 4);
	expect_eq_int("find \"the\" (first)", (long)s.find(StrVal("the")), 0);
	expect_eq_int("find \"the\" after 0", (long)s.find(StrVal("the"), 0), 31);
	expect_eq_int("find \"zzz\" (absent)", (long)s.find(StrVal("zzz")), -1);
	expect_eq_int("find empty needle", (long)s.find(StrVal("")), 0);

	test_group("rfind(StrVal)");
	expect_eq_int("rfind \"the\"", (long)s.rfind(StrVal("the")), 31);
	expect_eq_int("rfind \"the\" before 31", (long)s.rfind(StrVal("the"), 31), 0);
	expect_eq_int("rfind \"zzz\" (absent)", (long)s.rfind(StrVal("zzz")), -1);

	test_group("find(StrVal) with Unicode content");
	StrVal	multi("\xE4\xB8\xAD\xE6\x96\x87 says \xCE\xB1\xCE\xB2");	// "中文 says αβ"
	expect_eq_int("find \xE6\x96\x87", (long)multi.find(StrVal("\xE6\x96\x87")), 1);
	expect_eq_int("find \"says\"", (long)multi.find(StrVal("says")), 3);
	expect_eq_int("find alpha-beta", (long)multi.find(StrVal("\xCE\xB1\xCE\xB2")), 8);
}

/*
 * findAny/rfindAny/findNot/rfindNot
 */
void
find_any_not_tests()
{
	test_group("findAny/rfindAny");
	StrVal	s("hello world");
	StrVal	vowels("aeiou");
	expect_eq_int("findAny vowel", (long)s.findAny(vowels), 1);		// 'e'
	expect_eq_int("findAny vowel after 1", (long)s.findAny(vowels, 1), 4);	// 'o'
	expect_eq_int("rfindAny vowel", (long)s.rfindAny(vowels), 7);		// 'o' in "world"
	StrVal	digits("0123456789");
	expect_eq_int("findAny digit (absent)", (long)s.findAny(digits), -1);

	test_group("findNot/rfindNot");
	StrVal	padded("   xyz   ");
	StrVal	space(" ");
	expect_eq_int("findNot space", (long)padded.findNot(space), 3);
	expect_eq_int("rfindNot space", (long)padded.rfindNot(space), 5);
	StrVal	allSpace("   ");
	// nthChar(length()) is a valid position (the implicit NUL terminator), and the NUL
	// itself is "not in the set", so an all-matching string returns length(), not -1.
	expect_eq_int("findNot on all-matching string returns length() (the NUL terminator)",
			(long)allSpace.findNot(space), (long)allSpace.length());

	test_group("findAny/findNot with Unicode set");
	StrVal	mixedChars("a\xCE\xB1茶z");	// a, alpha, tea(茶), z
	StrVal	greekSet("\xCE\xB1\xCE\xB2\xCE\xB3");	// alpha beta gamma
	expect_eq_int("findAny greek letter", (long)mixedChars.findAny(greekSet), 1);
}

/*
 * Concatenation: operator+, operator+=
 */
void
concatenation_tests()
{
	test_group("operator+ (StrVal + StrVal)");
	StrVal	a("foo");
	StrVal	b("bar");
	expect_eq_str("a + b", a + b, "foobar");
	expect_eq_str("a unchanged after a+b", a, "foo");
	expect_eq_str("b unchanged after a+b", b, "bar");

	test_group("operator+ (StrVal + const char*)");
	expect_eq_str("a + \"baz\"", a + "baz", "foobaz");

	test_group("operator+ (const char* + StrVal)");
	expect_eq_str("\"baz\" + a", "baz" + a, "bazfoo");

	test_group("operator+ (StrVal + UCS4)");
	expect_eq_str("a + '!'", a + (UCS4)'!', "foo!");
	StrVal	greekBase("x");
	expect_eq_str("x + alpha", greekBase + (UCS4)0x03B1, "x\xCE\xB1");

	test_group("operator+= (StrVal)");
	StrVal	acc("foo");
	acc += b;
	expect_eq_str("acc after += StrVal", acc, "foobar");

	test_group("operator+= (UCS4)");
	StrVal	acc2("foo");
	acc2 += (UCS4)'!';
	expect_eq_str("acc2 after += UCS4", acc2, "foo!");

	test_group("operator+= on empty string");
	StrVal	empty;
	empty += StrVal("grown");
	expect_eq_str("empty += grows correctly", empty, "grown");

	test_group("Concatenation of contiguous slices (fast path)");
	StrVal	hw("Hello, world");
	StrVal	hello = hw.substr(0, 5);
	StrVal	comma = hw.substr(5, 2);
	StrVal	world = hw.substr(7, 5);
	StrVal	reassembled = hello + comma;
	reassembled += world;
	expect_eq_str("reassembled contiguous slices", reassembled, "Hello, world");

}

/*
 * Repetition: operator*
 */
void
repeat_tests()
{
	test_group("operator* (repeat)");
	StrVal	ab("ab");
	expect_eq_str("ab * 3", ab*3, "ababab");
	expect_eq_str("ab * 1", ab*1, "ab");
	expect_eq_str("ab * 0", ab*0, "");
	expect_eq_str("ab unchanged after *", ab, "ab");

	StrVal	greek("\xCE\xB1");	// alpha
	expect_eq_str("alpha * 3", greek*3, "\xCE\xB1\xCE\xB1\xCE\xB1");
	expect_eq_int("alpha * 3 char length", (long)(greek*3).length(), 3);
}

/*
 * insert/append/prepend
 */
void
insert_append_prepend_tests()
{
	test_group("append/prepend");
	StrVal	s("world");
	s.prepend(StrVal("hello "));
	expect_eq_str("after prepend", s, "hello world");
	s.append(StrVal("!"));
	expect_eq_str("after append", s, "hello world!");

	test_group("insert at arbitrary position");
	StrVal	s2("helloworld");
	s2.insert(5, StrVal(", "));
	expect_eq_str("insert in the middle", s2, "hello, world");

	test_group("insert at start / end");
	StrVal	s3("bc");
	s3.insert(0, StrVal("a"));
	expect_eq_str("insert at start", s3, "abc");
	s3.insert(s3.length(), StrVal("d"));
	expect_eq_str("insert at end", s3, "abcd");

	test_group("insert into Unicode content preserves character boundaries");
	StrVal	cjk("\xE4\xB8\xAD\xE6\x96\x87");	// 中文
	cjk.insert(1, StrVal("-"));
	expect_eq_str("insert between CJK chars", cjk, "\xE4\xB8\xAD-\xE6\x96\x87");
	expect_eq_int("insert between CJK chars, char length", (long)cjk.length(), 3);

	test_group("insert does not corrupt an unrelated shared copy");
	StrVal	base("shared");
	StrVal	aliased(base);
	aliased.append(StrVal(" mutated"));
	expect_eq_str("base is untouched by append on the alias", base, "shared");
	expect_eq_str("aliased reflects the append", aliased, "shared mutated");
}

/*
 * Case conversion
 */
void
case_conversion_tests()
{
	test_group("asLower/asUpper (ASCII), non-mutating");
	StrVal	mixed("Hello World");
	expect_eq_str("asLower", mixed.asLower(), "hello world");
	expect_eq_str("asUpper", mixed.asUpper(), "HELLO WORLD");
	expect_eq_str("original unchanged after asLower/asUpper", mixed, "Hello World");

	test_group("toLower/toUpper (ASCII), mutating");
	StrVal	m1("MixedCase");
	m1.toLower();
	expect_eq_str("toLower mutates in place", m1, "mixedcase");
	StrVal	m2("MixedCase");
	m2.toUpper();
	expect_eq_str("toUpper mutates in place", m2, "MIXEDCASE");

	test_group("Case conversion: Latin-1 accented characters");
	StrVal	cafe("caf\xC3\xA9");			// café
	expect_eq_str("café upper", cafe.asUpper(), "CAF\xC3\x89");	// CAFÉ
	StrVal	CAFE("CAF\xC3\x89");			// CAFÉ
	expect_eq_str("CAFÉ lower", CAFE.asLower(), "caf\xC3\xA9");	// café

	test_group("Case conversion: Greek");
	StrVal	greekLower("\xCE\xB1\xCE\xB2\xCE\xB3");	// alpha beta gamma
	expect_eq_str("greek upper", greekLower.asUpper(), "\xCE\x91\xCE\x92\xCE\x93");	// ALPHA BETA GAMMA
	StrVal	greekUpper("\xCE\x91\xCE\x92\xCE\x93");
	expect_eq_str("greek lower", greekUpper.asLower(), "\xCE\xB1\xCE\xB2\xCE\xB3");

	test_group("Case conversion: already-lower/upper is idempotent");
	StrVal	lower("already lower");
	expect_eq_str("lower.asLower() unchanged", lower.asLower(), "already lower");
	StrVal	upper("ALREADY UPPER");
	expect_eq_str("upper.asUpper() unchanged", upper.asUpper(), "ALREADY UPPER");

	test_group("Case conversion: mixed ASCII/non-ASCII content");
	StrVal	mix("Caf\xC3\xA9 123!");
	expect_eq_str("mixed content upper", mix.asUpper(), "CAF\xC3\x89 123!");
}

/*
 * JSON escaping (toJSON/asJSON)
 */
void
json_tests()
{
	test_group("JSON: control character escapes");
	expect_eq_str("newline", StrVal("a\nb").asJSON(), "a\\nb");
	expect_eq_str("tab", StrVal("a\tb").asJSON(), "a\\tb");
	expect_eq_str("carriage return", StrVal("a\rb").asJSON(), "a\\rb");
	expect_eq_str("backspace", StrVal("a\bb").asJSON(), "a\\bb");
	expect_eq_str("form feed", StrVal("a\fb").asJSON(), "a\\fb");
	expect_eq_str("backslash", StrVal("a\\b").asJSON(), "a\\\\b");
	expect_eq_str("double quote", StrVal("a\"b").asJSON(), "a\\\"b");
	expect_eq_str("forward slash", StrVal("a/b").asJSON(), "a\\/b");
	expect_eq_str("NUL byte", StrVal("a\0b", (StrValIndex)3).asJSON(), "a\\0b");

	test_group("JSON: other control chars use \\u escape");
	expect_eq_str("SOH (0x01)", StrVal("a\x01" "b").asJSON(), "a\\u0001b");

	test_group("JSON: printable ASCII is untouched");
	expect_eq_str("plain ASCII", StrVal("Hello, World! 123").asJSON(), "Hello, World! 123");

	test_group("JSON: BMP Unicode characters are left as literal UTF-8");
	expect_eq_str("café literal in JSON", StrVal("caf\xC3\xA9").asJSON(), "caf\xC3\xA9");
	expect_eq_str("CJK literal in JSON", StrVal("\xE4\xB8\xAD\xE6\x96\x87").asJSON(), "\xE4\xB8\xAD\xE6\x96\x87");

	test_group("JSON: astral characters (emoji) become surrogate pair escapes");
	// U+1F600 -> high D83D, low DE00
	expect_eq_str("emoji surrogate pair", StrVal("\xF0\x9F\x98\x80").asJSON(), "\\uD83D\\uDE00");

	test_group("JSON: non-mutating asJSON leaves original intact");
	StrVal	orig("a\nb");
	StrVal	json = orig.asJSON();
	expect_eq_str("original unaffected by asJSON", orig, "a\nb");
	expect_eq_str("asJSON result correct", json, "a\\nb");

	test_group("JSON: toJSON mutates in place");
	StrVal	mut("tab\there");
	mut.toJSON();
	expect_eq_str("toJSON mutated", mut, "tab\\there");
}

/*
 * Integer parsing (asInt32)
 */
void
int_conversion_tests()
{
	ErrNum		err;
	StrValIndex	scanned;

	test_group("asInt32: basic decimal");
	expect_eq_int("\"123\"", (long)StrVal("123").asInt32(&err), 123);
	expect_eq_err("\"123\" err", err, ErrNum(0));
	expect_eq_int("\"-42\"", (long)StrVal("-42").asInt32(&err), -42);
	expect_eq_err("\"-42\" err", err, ErrNum(0));
	expect_eq_int("\"+42\"", (long)StrVal("+42").asInt32(&err), 42);
	expect_eq_int("\"0\"", (long)StrVal("0").asInt32(&err), 0);

	test_group("asInt32: leading/trailing whitespace ignored");
	expect_eq_int("\"  42  \"", (long)StrVal("  42  ").asInt32(&err), 42);
	expect_eq_err("\"  42  \" err", err, ErrNum(0));

	test_group("asInt32: radix auto-detection (radix 0)");
	expect_eq_int("\"0x1A\" hex", (long)StrVal("0x1A").asInt32(&err, 0), 26);
	expect_eq_int("\"0X1a\" hex lowercase digits", (long)StrVal("0X1a").asInt32(&err, 0), 26);
	expect_eq_int("\"0b101\" binary", (long)StrVal("0b101").asInt32(&err, 0), 5);
	expect_eq_int("\"010\" octal", (long)StrVal("010").asInt32(&err, 0), 8);
	expect_eq_int("\"10\" decimal (no leading zero)", (long)StrVal("10").asInt32(&err, 0), 10);

	test_group("asInt32: explicit radix overrides auto-detection of octal");
	expect_eq_int("\"010\" radix 10", (long)StrVal("010").asInt32(&err, 10), 10);

	test_group("asInt32: explicit radix 16/2/36");
	expect_eq_int("\"FF\" radix 16", (long)StrVal("FF").asInt32(&err, 16), 255);
	expect_eq_int("\"ff\" radix 16", (long)StrVal("ff").asInt32(&err, 16), 255);
	expect_eq_int("\"101\" radix 2", (long)StrVal("101").asInt32(&err, 2), 5);
	expect_eq_int("\"Z\" radix 36", (long)StrVal("Z").asInt32(&err, 36), 35);

	test_group("asInt32: error - no digits (blank string)");
	StrVal("   ").asInt32(&err, 10, &scanned);
	expect_eq_err("all-blank err", err, ErrNum(STRERR_SET, STRERR_NO_DIGITS));

	test_group("asInt32: error - not a number");
	StrVal("abc").asInt32(&err, 0, &scanned);
	expect_eq_err("\"abc\" err", err, ErrNum(STRERR_SET, STRERR_NOT_NUMBER));
	expect_eq_int("\"abc\" scanned", (long)scanned, 0);

	test_group("asInt32: error - trailing text");
	long	tv = StrVal("12x").asInt32(&err, 0, &scanned);
	expect_eq_int("\"12x\" value still parsed", tv, 12);
	expect_eq_err("\"12x\" err", err, ErrNum(STRERR_SET, STRERR_TRAILING_TEXT));
	expect_eq_int("\"12x\" scanned", (long)scanned, 2);

	test_group("asInt32: error - illegal radix");
	StrVal("123").asInt32(&err, 37, &scanned);
	expect_eq_err("radix 37 err", err, ErrNum(STRERR_SET, STRERR_ILLEGAL_RADIX));
	StrVal("123").asInt32(&err, -1, &scanned);
	expect_eq_err("radix -1 err", err, ErrNum(STRERR_SET, STRERR_ILLEGAL_RADIX));

	/*
	 * Digits the value cannot hold stop the number: nothing wraps, nothing is
	 * rounded, and the digits after the last that fitted are reported as
	 * trailing text. That is what lets a caller whose resolution is coarser
	 * than the text roll the report back and keep what fitted - and what lets
	 * a caller for whom one decimal place too many is a mistake leave it
	 * standing. The value is answered either way.
	 */
	test_group("asInt32: error - too many digits for the type is an overflow");
	expect_eq_int("a number too large for an int32_t returns the digits that fit",
			(long)StrVal("99999999999999999999999999").asInt32(&err, 10, &scanned), 999999999);
	expect_eq_err("...reporting an overflow, which is not a rounding", err,
			ErrNum(STRERR_SET, STRERR_NUMBER_OVERFLOW));
	expect_eq_int("...and ending where it stopped", (long)scanned, 9);

	// The same number read at its own width fits, and reports nothing: this is
	// the whole reason the readers are templates on the width
	{
		ErrNum	wide = 0;
		long long	big = StrVal("4000000000").asInteger<long long>(&wide, 10);

		expect_eq_int("...while four billion read as a long long fits", (long)big, 4000000000LL);
		expect_eq_err("...and reports nothing", wide, ErrNum(0));
	}

	test_group("asInt32: the bounds are an int32_t's, not a long's");
	expect_eq_int("INT32_MAX fits", (long)StrVal("2147483647").asInt32(&err, 10), 2147483647);
	expect_eq_err("...with no error", err, ErrNum(0));
	expect_eq_int("INT32_MIN fits", (long)StrVal("-2147483648").asInt32(&err, 10), (long)INT32_MIN);
	expect_eq_err("...with no error", err, ErrNum(0));

	expect_eq_int("INT32_MAX+1 returns the digits that fit",
			(long)StrVal("2147483648").asInt32(&err, 10, &scanned), 214748364);
	expect_eq_err("...as an overflow", err, ErrNum(STRERR_SET, STRERR_NUMBER_OVERFLOW));
	expect_eq_int("INT32_MIN-1 returns the digits that fit",
			(long)StrVal("-2147483649").asInt32(&err, 10, &scanned), -214748364);
	expect_eq_err("...as an overflow", err, ErrNum(STRERR_SET, STRERR_NUMBER_OVERFLOW));
	// Four billion fits a long on a 64-bit target, and an int32_t on no target:
	// the bound was a long's where the result was an int32_t's
	expect_eq_int("4000000000 returns the digits that fit",
			(long)StrVal("4000000000").asInt32(&err, 10, &scanned), 400000000);
	expect_eq_err("...as an overflow", err, ErrNum(STRERR_SET, STRERR_NUMBER_OVERFLOW));

	int_conversion_report_tests();
	insert_tests();
	substr_index_tests();
}

/*
 * Each failure is not only returned but reported, with all the context a reader
 * needs: the text, the radix, and how far the parse got. What is reported is
 * read back here, formatted, which is the only way to see it - the buffer holds
 * the number, the default text and the parameters, and formats nothing.
 */
static StrVal
reported(ErrNum& number)	// What the buffer holds, its number; and empty it
{
	ErrBuf*	buf = ErrBuffer();
	if (!buf || buf->count() == 0)
	{
		number = 0;
		return "<nothing was reported>";
	}

	StrVal	said;
	{
		// Scoped: a Message holds a slice of the buffer's parameters, and
		// clear() refuses while any slice is outstanding
		ErrBuf::Message	msg = buf->message(0);
		number = msg.error;
		said = StrVal::format(msg.default_text, msg.parameters);
	}
	buf->clear();			// Leaves nothing for the next case
	return said;
}

/*
 * A character index the string does not have must be refused, not used as a
 * byte offset: nthChar() answers null for an index past the end, and
 * subtracting that from the start of the text made a wild write.
 */
void
insert_tests()
{
	test_group("Insert: an index past the end is refused, and changes nothing");
	StrVal	three("abc");
	three.insert(10, StrVal("X"));		// Past the end: nthChar() cannot find it
	ErrNum	err = 0;
	StrVal	said = reported(err);
	expect_eq_err("...reports the out-of-range index", err, STRERR_INDEX_OUT_OF_RANGE);
	expect_eq_str("...and the string is unchanged", three, "abc");

	three.insert(3, StrVal("X"));		// At the end is an append, and is allowed
	expect_eq_str("...while inserting at the end still works", three, "abcX");
}

/*
 * A character index the string does not have is the caller's error, and is
 * reported; the empty substring at the end is not an error.
 */
void
substr_index_tests()
{
	test_group("Substrings: an index past the end is refused, and reports");
	StrVal	four("abcd");
	four.substr(9);				// Past the end
	ErrNum	err = 0;
	StrVal	said = reported(err);
	expect_eq_err("...reports the out-of-range index", err, STRERR_INDEX_OUT_OF_RANGE);

	four.substr(4);				// The empty substring at the end: not an error
	err = 0;
	said = reported(err);
	expect_eq_int("...while the empty substring at the end reports nothing", (long)err, 0);
	expect_eq_str("...and is empty", four.substr(4), "");
	expect_eq_str("...and so is an empty length", four.substr(1, 0), "");
}

void
int_conversion_report_tests()
{
	ErrNum		err;
	ErrNum		number;
	StrValIndex	scanned;
	StrVal		said;

	test_group("asInt32: a failure is reported, with the text and the radix in it");

	// The tests above have been failing on purpose, and every failure now
	// reports: start from an empty buffer, and leave one
	ErrBuf*	first = ErrBuffer();
	if (first)
		first->clear();

	StrVal("123").asInt32(&err, 37, &scanned);
	said = reported(number);
	expect_eq_err("radix 37 reported as ILLEGAL_RADIX", number, STRERR_ILLEGAL_RADIX);
	expect("...naming the radix and the text",
		said.find(StrVal("123")) >= 0 && said.find(StrVal("37")) >= 0);

	StrVal("   ").asInt32(&err, 10, &scanned);
	said = reported(number);
	expect_eq_err("a blank text is reported as NO_DIGITS", number, STRERR_NO_DIGITS);
	expect("...naming the radix", said.find(StrVal("10")) >= 0);

	StrVal("abc").asInt32(&err, 0, &scanned);
	said = reported(number);
	expect_eq_err("a non-number is reported as NOT_NUMBER", number, STRERR_NOT_NUMBER);
	expect("...naming the character and where it is",
		said.find(StrVal("abc")) >= 0 && said.find(StrVal("0")) >= 0);

	StrVal("12x").asInt32(&err, 0, &scanned);
	said = reported(number);
	expect_eq_err("trailing text is reported as TRAIL_TEXT", number, STRERR_TRAILING_TEXT);
	expect("...naming where the number ended",
		said.find(StrVal("12x")) >= 0 && said.find(StrVal("2")) >= 0);

	StrVal("4000000000").asInt32(&err, 10, &scanned);
	said = reported(number);
	expect_eq_err("too many digits for the type are reported as NUMBER_OVERFLOW", number,
		STRERR_NUMBER_OVERFLOW);
	expect("...naming the width it was asked for, and where it stopped",
		said.find(StrVal("4000000000")) >= 0 && said.find(StrVal("int32_t")) >= 0);

	// A parse that succeeds reports nothing: the buffer must be untouched
	StrVal("42").asInt32(&err, 10, &scanned);
	ErrBuf*	buf = ErrBuffer();
	expect("a successful parse reports nothing", err == 0 && (!buf || buf->count() == 0));
}

/*
 * Comparison operators
 */
void
comparison_tests()
{
	test_group("Comparisons: equality/inequality");
	expect("\"abc\" == \"abc\"", StrVal("abc") == StrVal("abc"));
	expect("\"abc\" != \"abd\"", StrVal("abc") != StrVal("abd"));
	expect("\"\" == \"\"", StrVal("") == StrVal(""));
	expect("\"abc\" != \"\"", StrVal("abc") != StrVal(""));

	test_group("Comparisons: ordering");
	expect("\"abc\" < \"abd\"", StrVal("abc") < StrVal("abd"));
	expect("\"abc\" <= \"abc\"", StrVal("abc") <= StrVal("abc"));
	expect("\"abd\" > \"abc\"", StrVal("abd") > StrVal("abc"));
	expect("\"abc\" >= \"abc\"", StrVal("abc") >= StrVal("abc"));
	expect("\"ab\" < \"abc\" (prefix is smaller)", StrVal("ab") < StrVal("abc"));
	expect("\"abc\" > \"ab\"", StrVal("abc") > StrVal("ab"));

	test_group("Comparisons: Unicode content");
	StrVal	alpha("\xCE\xB1");	// U+03B1
	StrVal	beta("\xCE\xB2");	// U+03B2
	expect("alpha < beta (byte-order matches codepoint order)", alpha < beta);
	expect("alpha == alpha", alpha == StrVal("\xCE\xB1"));

	/*
	 * Natural order: a run of decimal digits is compared as the number it
	 * spells, so "a10" sorts after "a9". A run with a leading zero is not a
	 * number but text; equal numbers carry on along the string.
	 */
	test_group("Comparisons: natural ordering, digits by value");
	expect("\"a10\" > \"a9\"", StrVal("a10").compareNatural(StrVal("a9")) > 0);
	expect("\"a9\" < \"a10\"", StrVal("a9").compareNatural(StrVal("a10")) < 0);
	expect("\"x9y\" < \"x10y\"", StrVal("x9y").compareNatural(StrVal("x10y")) < 0);
	expect("\"10\" > \"9\" (a whole string of digits is a number too)",
		StrVal("10").compareNatural(StrVal("9")) > 0);
	expect("\"100\" > \"99\" (more digits: the bigger number)",
		StrVal("100").compareNatural(StrVal("99")) > 0);
	expect("\"19\" < \"23\" (same length: decide by the digits)",
		StrVal("19").compareNatural(StrVal("23")) < 0);
	expect("\"a1b\" < \"a1c\" (the same number: carry on along the string)",
		StrVal("a1b").compareNatural(StrVal("a1c")) < 0);
	expect("\"a10b2\" < \"a10b10\"", StrVal("a10b2").compareNatural(StrVal("a10b10")) < 0);
	expect("\"a1b\" > \"a1\" (a longer string is still the greater)",
		StrVal("a1b").compareNatural(StrVal("a1")) > 0);
	expect("\"a10\" < \"a10b\"", StrVal("a10").compareNatural(StrVal("a10b")) < 0);
	expect("\"abc\" == \"abc\"", StrVal("abc").compareNatural(StrVal("abc")) == 0);
	expect("\"a10\" == \"a10\"", StrVal("a10").compareNatural(StrVal("a10")) == 0);
	expect("digits past a multibyte character too",
		StrVal("\xCE\xB1" "2").compareNatural(StrVal("\xCE\xB1" "10")) < 0);

	test_group("Comparisons: natural ordering, a leading zero is text");
	expect("\"a007\" < \"a5\" (007 is text, so '0' < '5')",
		StrVal("a007").compareNatural(StrVal("a5")) < 0);
	expect("\"1\" > \"01\" (01 is text, so '1' > '0')",
		StrVal("1").compareNatural(StrVal("01")) > 0);

	/*
	 * The two digit sets that did not suit UCS4Digit's table - the Ideographic
	 * zero and the Hangzhou numerals - are digits, so the readers take them.
	 */
	test_group("Reads: the digit sets the table did not hold");
	expect_eq_int("Hangzhou \xE3\x80\xA1\xE3\x80\xA5 (one five) reads as 15",
		(long)StrVal("\xE3\x80\xA1\xE3\x80\xA5").asInt32(), 15);
	expect_eq_int("the Ideographic zero reads as 0",
		(long)StrVal("\xE3\x80\x87").asInt32(), 0);
	expect_eq_int("Ideographic zero then Hangzhou seven reads as 7",
		(long)StrVal("\xE3\x80\x87\xE3\x80\xA7").asInt32(), 7);
	expect_eq_int("a width's digits may be mixed with that set's: fullwidth 1 + Hangzhou 5",
		(long)StrVal("\xEF\xBC\x91\xE3\x80\xA5").asInt32(), 15);
	expect("the same 5 written as a Hangzhou numeral sorts after \"5\"",
		StrVal("5").compareNatural(StrVal("\xE3\x80\xA5")) < 0);

	test_group("Comparisons: natural ordering across encodings");
	StrVal	rawTen("10", ArrayCopy, StrRawBinary);
	expect("a raw-binary \"10\" is still greater than a UTF-8 \"9\"",
		rawTen.compareNatural(StrVal("9")) > 0);
	expect("...and a UTF-8 \"9\" is less than it",
		StrVal("9").compareNatural(rawTen) < 0);
	/* The same character in two encodings is the same character: U+00E9 is one
	 * raw byte, two as UTF-8. A multi-byte string's raw-binary *copy* is a
	 * different character sequence (each byte is its own code point), and is
	 * compared as one - which is why this is asserted on the character, not on
	 * the byte string. */
	StrVal	rawEAcute("\xE9", ArrayCopy, StrRawBinary), utf8EAcute("\xC3\xA9");
	expect("raw U+00E9 == UTF-8 U+00E9, naturally",
		rawEAcute.compareNatural(utf8EAcute) == 0);
	expect("...in either direction",
		utf8EAcute.compareNatural(rawEAcute) == 0);

	/*
	 * A digit's value is its value in any script (UCS4Digit), so a number is
	 * compared as a number however it is written - and when two runs spell the
	 * same number, only then do the characters they are written with decide.
	 */
	test_group("Comparisons: natural ordering, digits of any script");
	StrVal	arabicTen("\xD9\xA1\xD9\xA0");	// U+0661 U+0660, Arabic-Indic 10
	StrVal	arabicNine("\xD9\xA9");	// U+0669, Arabic-Indic 9
	StrVal	arabicFive("\xD9\xA5");	// U+0665, Arabic-Indic 5
	StrVal	arabicZeroSeven("\xD9\xA0\xD9\xA7");	// U+0660 U+0667: starts with a zero, so it is text
	StrVal	devanagariFive("\xE0\xA5\xAB");	// U+096B, Devanagari 5
	StrVal	thaiTen("\xE0\xB9\x91\xE0\xB9\x90");	// U+0E51 U+0E50, Thai 10
	StrVal	thaiNine("\xE0\xB9\x99");	// U+0E59, Thai 9
	StrVal	fullwidthFive("\xEF\xBC\x95");	// U+FF15, fullwidth 5
	expect("Arabic-Indic 10 > 9, though its bytes are fewer",
		arabicTen.compareNatural(arabicNine) > 0);
	expect("Thai 10 > Thai 9, whose bytes would say the opposite",
		thaiTen.compareNatural(thaiNine) > 0);
	expect("fullwidth 5 < \"9\" by value, though its bytes are greater",
		fullwidthFive.compareNatural(StrVal("9")) < 0);
	expect("Arabic-Indic 9 < \"10\" (a number is a number across scripts)",
		arabicNine.compareNatural(StrVal("10")) < 0);
	expect("a run may mix scripts: \"1\" + Arabic-Indic 5 is fifteen",
		StrVal("1\xD9\xA5").compareNatural(StrVal("9")) > 0);
	expect("...which is still less than sixteen",
		StrVal("1\xD9\xA5").compareNatural(StrVal("16")) < 0);

	test_group("Comparisons: natural ordering, the same number written differently");
	expect("the same number, written differently: the bytes decide",
		StrVal("5").compareNatural(arabicFive) < 0);
	expect("...and the same the other way round",
		arabicFive.compareNatural(StrVal("5")) > 0);
	expect("Devanagari 5 > \"5\" (0xE0 > 0x35)",
		devanagariFive.compareNatural(StrVal("5")) > 0);
	expect("...and \"1\" + Arabic-Indic 5 is 15 written another way, so the bytes decide again",
		StrVal("1\xD9\xA5").compareNatural(StrVal("15")) > 0);
	expect("a zero in another script still means text, not a number",
		arabicZeroSeven.compareNatural(arabicFive) < 0);
	/* The tie-break compares the *sets of digits* the two numbers are written
	 * with - one script's numerals against another's - not their encoded
	 * bytes. It is noted as the runs are walked, so it costs no second pass. */
	StrVal	fullwidthFiveForOrder("\xEF\xBC\x95");	// U+FF15, fullwidth 5
	expect("the same 5 written in two scripts: the scripts decide, in table order",
		arabicFive.compareNatural(fullwidthFiveForOrder) < 0);
	expect("...and the ASCII 5 comes before both",
		StrVal("5").compareNatural(arabicFive) < 0);
	expect("the same 15 written differently: decided where the writings first differ",
		StrVal("1\xD9\xA5").compareNatural(StrVal("\xD9\xA1\xD9\xA5")) < 0);
}

namespace {
	// Expression-SFINAE trait: true iff `T() + U()` is a well-formed expression.
	// A *negative* result can't be a runtime assertion, so it's checked with
	// static_assert below instead - if it ever starts compiling again, the
	// build breaks loudly rather than the test silently passing.
	template<typename T, typename U, typename = void>
	struct can_add : std::false_type {};
	template<typename T, typename U>
	struct can_add<T, U, decltype((void)(std::declval<const T&>() + std::declval<const U&>()), void())>
	: std::true_type {};
}

/*
 * Regression test for a real, previously-shipped bug: StrRefI::operator
 * bool() was not `explicit`, so an expression like `pulled + sep` (both
 * operands StrRefI, which has no operator+ of its own - only StrValI
 * does, and a derived class's members are never found via the base
 * class's own type) silently fell back to built-in `bool + bool`
 * arithmetic instead of failing to compile: bool+bool promotes to int,
 * and that int was then reconstructed as a single-character StrValI,
 * producing "empty-looking" data corruption instead of a compile error.
 *
 * Fixed by making StrRefI::operator bool() explicit. That exposed a
 * second, related latent bug of the same shape: Array<StrRef>::operator==
 * relies on StrRefI::operator==, which didn't exist, so it was ALSO
 * silently falling back to comparing bool conversions - any two non-empty
 * StrRefs compared as "equal" regardless of content. Fixed by giving
 * StrRefI its own content-based compare()/operator==/etc.
 */
/*
 * The from family: a number as text, mirroring asInt32 and its siblings. Each
 * renders the bits of its own width, so a negative value is its bit pattern in
 * a base and its sign in decimal, exactly as the formatting language has it.
 */
void
from_int_tests()
{
	test_group("StrVal: a number as text");

	expect_eq_str("a positive int32 in decimal", StrVal::fromInt32(42), "42");
	expect_eq_str("...and in hexadecimal", StrVal::fromInt32(255, 'x'), "ff");
	expect_eq_str("...and upper case", StrVal::fromInt32(255, 'X'), "FF");
	expect_eq_str("a negative int32 keeps its sign in decimal", StrVal::fromInt32(-255), "-255");
	expect_eq_str("...but is a bit pattern in a base", StrVal::fromInt32(-255, 'X'), "FFFFFF01");

	expect_eq_str("an unsigned int32 keeps its value", StrVal::fromUInt32(4000000000u), "4000000000");
	expect_eq_str("...which a signed one could not", StrVal::fromInt32((int32_t)4000000000u), "-294967296");

	expect_eq_str("an int64 is as wide as it says", StrVal::fromInt64(-1, 'x'), "ffffffffffffffff");
	expect_eq_str("...and an unsigned one is its own value",
		StrVal::fromUInt64(18446744073709551615ull), "18446744073709551615");
}

/*
 * The string limit follows from the width of the index. What is checked here
 * is the arithmetic around it; the panic itself is checked in assert_test.cpp,
 * which can only reach a limit when the index is narrow enough for a string
 * past it to be built and held at all.
 */
void
index_limit_tests()
{
	test_group("StrVal: the limit on a string's length");

	expect_eq_int("the marker is the top of the index's range",
		(long)StrValIndexMaxChars + 1, (long)StrValIndexRawBinaryMarker);
	expect_eq_int("the index holds the number of bits the build asked for",
		(int)sizeof(StrValIndex)*8, StrValIndexBits);

	StrVal	s("a string well within the limit");
	expect_eq_int("...which is counted as itself", (long)s.length(), 30);
}

void
bool_cast_tests()
{
	test_group("Accidental bool-cast regression: StrRef has no operator+, must not silently compile as bool arithmetic");
	static_assert(!can_add<StrRef, StrRef>::value,
		"StrRef + StrRef must NOT compile - StrRefI has no operator+, so this must not fall back to bool+bool arithmetic");
	static_assert(can_add<StrVal, StrVal>::value, "StrVal + StrVal must compile");
	static_assert(can_add<StrVal, StrRef>::value, "StrVal + StrRef must compile (StrRefI converts to StrVal)");
	expect("compile-time operator+ checks passed (see static_asserts above)", true);

	test_group("Accidental bool-cast regression: StrRef must compare by content, not by non-empty-truthiness");
	StringArray	words;
	words.push(StrVal("hello"));
	words.push(StrVal("world"));
	StrRef		first = words[0];		// StrRefI, non-empty
	StrRef		second = words[1];		// StrRefI, non-empty, different content
	StrRef		first_again = words[0];		// StrRefI, same content as `first`

	// Before the fix, this fell back to comparing (non-explicit) bool
	// conversions: both non-empty, so it incorrectly evaluated true
	// regardless of actual content - exactly what test/array_test.cpp's
	// Array<StrRef>::operator== was silently relying on.
	expect("StrRef == StrRef with different content is false", !(first == second));
	expect("StrRef == StrRef with same content is true", first == first_again);
	expect("StrRef != StrRef with different content is true", first != second);
	expect("StrRef < / > order by content, not truthiness", (first < second) != (second < first));

	test_group("Accidental bool-cast regression: explicit operator bool() still permits contextual conversion");
	bool	saw_true = false;
	if (first)	// contextual conversion to bool must still compile and work
		saw_true = true;
	expect("if(StrRef) contextual bool conversion is true for non-empty string", saw_true);
	expect("if(StrRef) contextual bool conversion is false for empty string", !StrRef(""));

	test_group("StringArray from an array of StrVal, whose elements are larger than StrRef");
	StrVal		source[] = {StrVal("one"), StrVal("two"), StrVal("three"), StrVal("four")};
	StringArray	built(source, 4);
	expect("all four are present", built.length() == 4);
	expect_eq_str("first", built[0], "one");
	expect_eq_str("second", built[1], "two");
	expect_eq_str("third", built[2], "three");
	expect_eq_str("fourth", built[3], "four");

	StringArray	roomy(source, 2, 8);
	roomy.push(source[3]);
	expect_eq_str("with room asked for, then appended to", roomy.join(","), "one,two,four");
	expect("from no strings", StringArray(source, 0).length() == 0);
	expect_eq_str("from a Variant of them", Variant(source, 4).as_json(-2), "[\"one\",\"two\",\"three\",\"four\"]");
}

/*
 * Copy-on-write / sharing semantics
 */
void
copy_on_write_tests()
{
	test_group("COW: mutating a copy doesn't affect the original");
	StrVal	original("original");
	StrVal	aCopy(original);
	aCopy.toUpper();
	expect_eq_str("original unaffected by copy's toUpper", original, "original");
	expect_eq_str("copy reflects toUpper", aCopy, "ORIGINAL");

	test_group("COW: mutating the original doesn't affect a copy");
	StrVal	orig2("base");
	StrVal	copy2(orig2);
	orig2 += "-mutated";
	expect_eq_str("orig2 mutated", orig2, "base-mutated");
	expect_eq_str("copy2 unaffected", copy2, "base");

	test_group("COW: substrings are independent once mutated");
	StrVal	whole("abcdef");
	StrVal	left = whole.substr(0, 3);
	StrVal	right = whole.substr(3, 3);
	left.toUpper();
	expect_eq_str("left mutated", left, "ABC");
	expect_eq_str("right unaffected", right, "def");
	expect_eq_str("whole unaffected", whole, "abcdef");

	test_group("COW: assignment shares then diverges on mutation");
	StrVal	src("shared value");
	StrVal	dst;
	dst = src;
	expect_eq_str("dst equals src after assignment", dst, "shared value");
	dst.append(StrVal(" more"));
	expect_eq_str("dst diverged after mutation", dst, "shared value more");
	expect_eq_str("src unaffected by dst mutation", src, "shared value");
}

/*
 * StrRawBinary data, used alone (no mixing with UTF8 strings)
 */
void
raw_binary_tests()
{
	test_group("RawBinary: one byte == one char (ASCII-range content)");
	StrVal	raw("hi\x7F" "bye", ArrayCopy, StrRawBinary);
	expect_eq_int("raw length == byte count", (long)raw.length(), 6);
	expect_eq_int("raw numBytes == byte count", (long)raw.numBytes(), 6);
	expect_eq_ch("raw[2] is 0x7F", raw[2], (UCS4)0x7F);

	test_group("RawBinary: find works per-byte");
	expect_eq_int("find 0x7F", (long)raw.find((UCS4)0x7F), 2);

	test_group("RawBinary: substr works per-byte");
	expect_eq_str("raw substr", raw.substr(0, 2), "hi");

	test_group("RawBinary: a transform leaves the body raw-binary");
	// Two bytes that UTF-8 would read as one character: toLower() rewrites the
	// body, and it must stay one byte to a character afterwards
	StrVal	transformed("\xC3\x89", ArrayCopy, StrRawBinary);
	transformed.toLower();
	expect_eq_int("...two bytes are still two bytes", (long)transformed.numBytes(), 2);
	expect_eq_int("...still two characters, one per byte", (long)transformed.length(), 2);
	expect_eq_ch("...the first byte was lowercased on its own", transformed[0], (UCS4)0xE3);
	expect_eq_ch("...and the second was left alone", transformed[1], (UCS4)0x89);

	test_group("RawBinary: joining two raw-binary strings leaves them raw");
	StrVal	twoBytes("\xC3\x89", ArrayCopy, StrRawBinary);	// Two bytes: one character as UTF-8
	StrVal	joined = twoBytes + twoBytes;
	expect_eq_int("...four bytes are four characters", (long)joined.length(), 4);
	expect_eq_int("...and four bytes", (long)joined.numBytes(), 4);
}

/*
 * Malformed/illegal UTF-8 input must be handled losslessly: every invalid
 * byte becomes its own UCS4 "illegal" codepoint (UTF8EncodeIllegal(byte),
 * satisfying UCS4IsIllegal()), never merged with a neighbour, never
 * silently dropped, and well-formed characters around it must decode
 * normally. Every expectation below was confirmed against the actual
 * library behaviour with a standalone diagnostic before being written
 * here as a permanent regression test - this whole group currently passes.
 */
void
malformed_utf8_tests()
{
	test_group("Malformed UTF-8: lone continuation byte");
	// 0x80 is a continuation byte with no valid leader.
	StrVal	bad("a\x80" "b");
	expect_eq_int("length still counts 3 chars", (long)bad.length(), 3);
	expect_eq_ch("bad[0] is 'a'", bad[0], (UCS4)'a');
	expect_eq_ch("bad[1] is illegal-marker for 0x80", bad[1], UTF8EncodeIllegal((UTF8)0x80));
	expect("bad[1] satisfies UCS4IsIllegal", UCS4IsIllegal(bad[1]));
	expect_eq_ch("bad[2] is 'b'", bad[2], (UCS4)'b');

	test_group("Malformed UTF-8: three consecutive lone continuation bytes stay separate");
	StrVal	threeBad("\x80\x81\x82");
	expect_eq_int("three lone continuations -> three chars, not merged", (long)threeBad.length(), 3);
	expect_eq_ch("threeBad[0]", threeBad[0], UTF8EncodeIllegal((UTF8)0x80));
	expect_eq_ch("threeBad[1]", threeBad[1], UTF8EncodeIllegal((UTF8)0x81));
	expect_eq_ch("threeBad[2]", threeBad[2], UTF8EncodeIllegal((UTF8)0x82));

	test_group("Malformed UTF-8: truncated multi-byte sequence at end of string");
	// 0xE4 introduces a 3-byte sequence but the string ends after 1 byte.
	StrVal	truncated("x\xE4");
	expect_eq_int("truncated string still counts both bytes", (long)truncated.length(), 2);
	expect_eq_ch("truncated[0] is 'x'", truncated[0], (UCS4)'x');
	expect_eq_ch("truncated[1] is illegal-marker for 0xE4", truncated[1], UTF8EncodeIllegal((UTF8)0xE4));

	test_group("Malformed UTF-8: 3-byte leader + 1 valid continuation, then end of string");
	// The leader promises 2 continuation bytes but only 1 follows before the string ends;
	// both the leader byte and the stranded continuation byte surface as their own
	// illegal character - none of the input bytes are lost.
	StrVal	leaderPlusOne("\xE4\x80");
	expect_eq_int("leader+1-continuation -> 2 illegal chars", (long)leaderPlusOne.length(), 2);
	expect_eq_ch("leaderPlusOne[0]", leaderPlusOne[0], UTF8EncodeIllegal((UTF8)0xE4));
	expect_eq_ch("leaderPlusOne[1]", leaderPlusOne[1], UTF8EncodeIllegal((UTF8)0x80));

	test_group("Malformed UTF-8: same, followed by a valid ASCII character");
	StrVal	leaderPlusOneThenAscii("\xE4\x80" "z");
	expect_eq_int("length is 3 (2 illegal + 1 ASCII)", (long)leaderPlusOneThenAscii.length(), 3);
	expect_eq_ch("[0] illegal 0xE4", leaderPlusOneThenAscii[0], UTF8EncodeIllegal((UTF8)0xE4));
	expect_eq_ch("[1] illegal 0x80", leaderPlusOneThenAscii[1], UTF8EncodeIllegal((UTF8)0x80));
	expect_eq_ch("[2] 'z' decodes normally", leaderPlusOneThenAscii[2], (UCS4)'z');

	test_group("Malformed UTF-8: positive control - a complete valid 3-byte sequence is NOT illegal");
	StrVal	validCJK("\xE4\xB8\xAD");	// 中, U+4E2D
	expect_eq_int("valid 3-byte sequence is 1 char", (long)validCJK.length(), 1);
	expect_eq_ch("decodes to U+4E2D", validCJK[0], (UCS4)0x4E2D);
	expect("a well-formed character does not satisfy UCS4IsIllegal", !UCS4IsIllegal(validCJK[0]));

	test_group("Malformed UTF-8: truncated 4-byte sequence at end of string");
	StrVal	truncated4("\xF0\x9F");
	expect_eq_int("leader+1-continuation (4-byte lead) -> 2 illegal chars", (long)truncated4.length(), 2);
	expect_eq_ch("truncated4[0]", truncated4[0], UTF8EncodeIllegal((UTF8)0xF0));
	expect_eq_ch("truncated4[1]", truncated4[1], UTF8EncodeIllegal((UTF8)0x9F));

	test_group("Malformed UTF-8: truncated 4-byte sequence (2 of 3 continuations) then ASCII");
	StrVal	truncated4b("\xF0\x9F\x98" "z");
	expect_eq_int("length is 4 (3 illegal + 1 ASCII)", (long)truncated4b.length(), 4);
	expect_eq_ch("[0] illegal 0xF0", truncated4b[0], UTF8EncodeIllegal((UTF8)0xF0));
	expect_eq_ch("[1] illegal 0x9F", truncated4b[1], UTF8EncodeIllegal((UTF8)0x9F));
	expect_eq_ch("[2] illegal 0x98", truncated4b[2], UTF8EncodeIllegal((UTF8)0x98));
	expect_eq_ch("[3] 'z' decodes normally", truncated4b[3], (UCS4)'z');

	test_group("Malformed UTF-8: two invalid leader bytes back-to-back stay separate");
	StrVal	twoLeaders("\xE4\xE4");
	expect_eq_int("two bad leaders -> 2 chars, not merged", (long)twoLeaders.length(), 2);
	expect_eq_ch("twoLeaders[0]", twoLeaders[0], UTF8EncodeIllegal((UTF8)0xE4));
	expect_eq_ch("twoLeaders[1]", twoLeaders[1], UTF8EncodeIllegal((UTF8)0xE4));

	test_group("Malformed UTF-8: bytes that can never start a valid UTF-8 sequence");
	StrVal	byteFF("\xFF");
	expect_eq_int("0xFF is 1 illegal char", (long)byteFF.length(), 1);
	expect_eq_ch("byteFF[0]", byteFF[0], UTF8EncodeIllegal((UTF8)0xFF));
	StrVal	byteFE("\xFE");
	expect_eq_int("0xFE is 1 illegal char", (long)byteFE.length(), 1);
	expect_eq_ch("byteFE[0]", byteFE[0], UTF8EncodeIllegal((UTF8)0xFE));

	test_group("Malformed UTF-8: realistic mix of valid and invalid bytes, nothing lost");
	StrVal	mix("a\x80" "b\x80\x81" "c");
	expect_eq_int("mix length is 6 (a, illegal, b, illegal, illegal, c)", (long)mix.length(), 6);
	expect_eq_ch("mix[0] 'a'", mix[0], (UCS4)'a');
	expect_eq_ch("mix[1] illegal 0x80", mix[1], UTF8EncodeIllegal((UTF8)0x80));
	expect_eq_ch("mix[2] 'b'", mix[2], (UCS4)'b');
	expect_eq_ch("mix[3] illegal 0x80", mix[3], UTF8EncodeIllegal((UTF8)0x80));
	expect_eq_ch("mix[4] illegal 0x81", mix[4], UTF8EncodeIllegal((UTF8)0x81));
	expect_eq_ch("mix[5] 'c'", mix[5], (UCS4)'c');
	test_group("Malformed UTF-8: a 0xFF lead is one invalid byte, never UCS4_NONE");
	// 0xFF followed by five continuations is the one sequence that decoded to
	// UCS4_NONE - the value that means "no character" - which stopped the
	// character count there and left the rest of the string unindexable
	StrVal	nones("\xFF\xBF\xBF\xBF\xBF\xBF" "abc");
	expect_eq_int("...every byte is its own character", (long)nones.length(), 9);
	expect_eq_int("...so bytes and characters agree", (long)nones.numBytes(), 9);
	expect_eq_ch("...and the 0xFF is the invalid-byte character", nones[0], (UCS4)0x800000FF);
}

/*
 * --------------------------------------------------------------------
 * Operations that copy or derive content from a StrVal already containing
 * illegal-encoded bytes must propagate them losslessly too, not just plain
 * construction. Confirmed against the actual library behaviour before
 * being written here; this whole group currently passes.
 * --------------------------------------------------------------------
 */
void
illegal_byte_propagation_tests()
{
	// a, illegal(0x80), b, illegal(0xE4) [truncated leader], c
	StrVal	bad("a\x80" "b\xE4" "c");

	test_group("Propagation: substr()/tail() preserve illegal markers at the right positions");
	expect_eq_int("bad has 5 chars", (long)bad.length(), 5);
	StrVal	first3 = bad.substr(0, 3);
	expect_eq_int("first3 length", (long)first3.length(), 3);
	expect_eq_ch("first3[1] illegal 0x80", first3[1], UTF8EncodeIllegal((UTF8)0x80));
	StrVal	last3 = bad.substr(2, 3);
	expect_eq_int("last3 length", (long)last3.length(), 3);
	expect_eq_ch("last3[1] illegal 0xE4", last3[1], UTF8EncodeIllegal((UTF8)0xE4));
	StrVal	tailed = bad.tail(2);
	expect_eq_ch("tail(2)[0] illegal 0xE4", tailed[0], UTF8EncodeIllegal((UTF8)0xE4));
	expect_eq_ch("tail(2)[1] 'c'", tailed[1], (UCS4)'c');

	test_group("Propagation: operator+ concatenation");
	StrVal	concatenated = bad + StrVal("XYZ");
	expect_eq_int("concatenated length is 8", (long)concatenated.length(), 8);
	expect_eq_ch("concatenated[1] illegal 0x80", concatenated[1], UTF8EncodeIllegal((UTF8)0x80));
	expect_eq_ch("concatenated[3] illegal 0xE4", concatenated[3], UTF8EncodeIllegal((UTF8)0xE4));
	expect_eq_ch("concatenated[5] 'X'", concatenated[5], (UCS4)'X');

	test_group("Propagation: prepend()");
	StrVal	prep("XYZ");
	prep.prepend(bad);
	expect_eq_int("prepend result length is 8", (long)prep.length(), 8);
	expect_eq_ch("prep[1] illegal 0x80", prep[1], UTF8EncodeIllegal((UTF8)0x80));
	expect_eq_ch("prep[3] illegal 0xE4", prep[3], UTF8EncodeIllegal((UTF8)0xE4));

	test_group("Propagation: insert() into the middle of another string");
	StrVal	ins("12345");
	ins.insert(2, bad);
	expect_eq_int("insert result length is 10", (long)ins.length(), 10);
	expect_eq_ch("ins[3] illegal 0x80", ins[3], UTF8EncodeIllegal((UTF8)0x80));
	expect_eq_ch("ins[5] illegal 0xE4", ins[5], UTF8EncodeIllegal((UTF8)0xE4));

	test_group("Propagation: operator* (repeat)");
	StrVal	repeated = bad * 2;
	expect_eq_int("repeated length is 10", (long)repeated.length(), 10);
	expect_eq_ch("repeated[1] illegal 0x80 (1st copy)", repeated[1], UTF8EncodeIllegal((UTF8)0x80));
	expect_eq_ch("repeated[6] illegal 0x80 (2nd copy)", repeated[6], UTF8EncodeIllegal((UTF8)0x80));
	expect_eq_ch("repeated[8] illegal 0xE4 (2nd copy)", repeated[8], UTF8EncodeIllegal((UTF8)0xE4));

	test_group("Propagation: toLower()/toUpper() pass illegal bytes through unchanged");
	StrVal	lowerSrc("A\x80" "B\xE4" "C");
	StrVal	lowered = lowerSrc;
	lowered.toLower();
	expect_eq_int("lowered length unchanged", (long)lowered.length(), 5);
	expect_eq_ch("lowered[0] 'a'", lowered[0], (UCS4)'a');
	expect_eq_ch("lowered[1] illegal 0x80 untouched", lowered[1], UTF8EncodeIllegal((UTF8)0x80));
	expect_eq_ch("lowered[2] 'b'", lowered[2], (UCS4)'b');
	expect_eq_ch("lowered[3] illegal 0xE4 untouched", lowered[3], UTF8EncodeIllegal((UTF8)0xE4));
	expect_eq_ch("lowered[4] 'c'", lowered[4], (UCS4)'c');

	StrVal	upperSrc("a\x80" "b\xE4" "c");
	StrVal	uppered = upperSrc;
	uppered.toUpper();
	expect_eq_int("uppered length unchanged", (long)uppered.length(), 5);
	expect_eq_ch("uppered[0] 'A'", uppered[0], (UCS4)'A');
	expect_eq_ch("uppered[1] illegal 0x80 untouched", uppered[1], UTF8EncodeIllegal((UTF8)0x80));
	expect_eq_ch("uppered[2] 'B'", uppered[2], (UCS4)'B');
	expect_eq_ch("uppered[3] illegal 0xE4 untouched", uppered[3], UTF8EncodeIllegal((UTF8)0xE4));
	expect_eq_ch("uppered[4] 'C'", uppered[4], (UCS4)'C');
}

/*
 * Longer strings: exercise forward/backward scan and bookmark caching
 */
void
long_string_bookmark_tests()
{
	test_group("Long string: repeated multi-byte characters, indexed forward and back");
	// 30 repetitions of a 3-byte CJK character, so byte offset != char offset
	StrVal	longStr = StrVal("\xE4\xB8\xAD") * 30;
	expect_eq_int("long string char length", (long)longStr.length(), 30);
	expect_eq_int("long string byte length", (long)longStr.numBytes(), 90);

	// Access forward repeatedly (builds up a forward-search bookmark)
	for (int i = 0; i < 30; i++)
	{
		char	msg[32];
		snprintf(msg, sizeof(msg), "longStr[%d]", i);
		expect_eq_ch(msg, longStr[i], (UCS4)0x4E2D);
	}

	// Access near the end, forcing a backward search from the end
	expect_eq_ch("longStr near end [29]", longStr[29], (UCS4)0x4E2D);
	expect_eq_ch("longStr near end [25]", longStr[25], (UCS4)0x4E2D);

	// Interleave a substring extraction well into the string
	StrVal	wantMid = StrVal("\xE4\xB8\xAD") * 5;
	expect_eq_str("mid substring", longStr.substr(10, 5), wantMid.asUTF8());

	test_group("Long string: mixed content, find deep into the string");
	StrVal	haystack = StrVal("\xE4\xB8\xAD") * 20 + StrVal("needle") + StrVal("\xE4\xB8\xAD") * 20;
	expect_eq_int("find needle deep in Unicode haystack", (long)haystack.find(StrVal("needle")), 20);
}

/*
 * Mixed encoding: operations combining a UTF-8 StrVal with a StrRawBinary
 * (locale 8-bit) StrVal.
 *
 * The RawBinary encoding stores one byte per character, and the code that
 * reads it (StrBodyI::getChar) treats the byte value directly as a UCS4
 * codepoint - i.e. it assumes the locale's 8-bit encoding is ISO-8859-1
 * (Latin-1), whose codepoints 0-255 are identical to Unicode's. All the
 * "correct" expectations below are computed on that basis.
 *
 * Every group here was written to document a defect that was real when it
 * was written (each confirmed by direct inspection of the actual output
 * before the assertion was), and each was traceable to a specific gap in
 * strval.h. All five have since been closed, so the groups now pass:
 *
 *   - operator[] on RawBinary data sign-extended the raw byte through a
 *     signed `char`, corrupting any byte >= 0x80.
 *   - operator+, insert/append/prepend did not preserve the source
 *     StrDataType (see "REVISIT: Handle StrRawBinary data" at each site);
 *     bytes were copied verbatim and then (re)interpreted under the
 *     destination's own encoding tag, corrupting non-ASCII content.
 *   - find/rfind(StrVal) compared raw bytes only (see "REVISIT: Only works
 *     if the StrDataType matches"), so a character did not match itself
 *     when the two sides used different encodings.
 *   - operator==/compare() was likewise a raw byte compare, so logically
 *     identical text compared unequal across encodings.
 *   - toLower/toUpper's internal transform() stepped its input pointer using
 *     UTF8Len() regardless of source encoding, so it could misinterpret
 *     RawBinary byte sequences as UTF-8 lead/continuation bytes and skip
 *     or destroy characters.
 */
void
mixed_encoding_tests()
{
	test_group("RawBinary fundamentals: operator[] must return the raw byte value (0-255)");
	StrVal	highByte("\xE9", ArrayCopy, StrRawBinary);		// Latin-1 'e' with acute accent = U+00E9
	expect_eq_ch("high raw byte value must be U+00E9, not sign-extended", highByte[0], (UCS4)0x00E9);

	test_group("Mixed: RawBinary + UTF8 concatenation must convert the RawBinary side to proper UTF-8");
	StrVal	combined = highByte + StrVal(" more");
	expect_eq_int("combined length is 6 characters", (long)combined.length(), 6);
	expect_eq_ch("combined[0] is the correct Latin-1 codepoint U+00E9",
			combined[0], (UCS4)0x00E9);
	expect_eq_str("combined content is correctly formed UTF-8 \"\xC3\xA9 more\"",
			combined, "\xC3\xA9 more");

	test_group("Mixed: prepending a RawBinary fragment onto a UTF8 string");
	StrVal	cafeBase("caf\xC3\xA9");			// café, proper UTF8
	StrVal	prepended = cafeBase;
	prepended.prepend(StrVal("\xE9", ArrayCopy, StrRawBinary));	// prepend raw e-acute
	expect_eq_int("prepended length is 5 characters", (long)prepended.length(), 5);
	expect_eq_ch("prepended[0] is the correct Latin-1 codepoint U+00E9",
			prepended[0], (UCS4)0x00E9);
	expect_eq_str("prepended content is correctly formed UTF-8",
			prepended, "\xC3\xA9" "caf\xC3\xA9");

	test_group("Mixed: appending proper UTF8 (multi-byte) content onto a RawBinary receiver");
	StrVal	rawAscii("num=", ArrayCopy, StrRawBinary);		// 4 ASCII bytes, RawBinary-tagged
	StrVal	cafe("caf\xC3\xA9");			// café: 4 chars, 5 bytes, proper UTF8
	StrVal	appended = rawAscii;
	appended.append(cafe);
	StrVal	want = StrVal("num=") + cafe;		// both plain UTF8, so this concatenation is not itself buggy
	expect_eq_int("appended char length is 8 (4 ASCII + 4 from café)", (long)appended.length(), 8);
	expect_eq_int("appended byte length is 9 (4 ASCII + 5 UTF8 bytes)", (long)appended.numBytes(), 9);
	expect_eq_ch("appended[7] is the correct codepoint U+00E9 (e-acute)",
			appended[7], (UCS4)0x00E9);
	expect_eq_str("appended content equals \"num=caf\xC3\xA9\"", appended, want.asUTF8());

	test_group("Mixed: find(StrVal) must find a character across differing encodings of the same text");
	StrVal	haystackUtf8("caf\xC3\xA9 shop");		// UTF8 "café shop"
	StrVal	needleRaw("\xE9", ArrayCopy, StrRawBinary);		// same character, RawBinary
	expect_eq_int("UTF8 haystack finds a RawBinary needle representing the same character",
			(long)haystackUtf8.find(needleRaw), 3);

	StrVal	haystackRaw("caf\xE9 shop", ArrayCopy, StrRawBinary);	// same text, entirely RawBinary
	StrVal	needleUtf8("\xC3\xA9");			// same character, proper UTF8
	expect_eq_int("RawBinary haystack finds a UTF8 needle representing the same character",
			(long)haystackRaw.find(needleUtf8), 3);
	expect_eq_int("...and rfind finds it from the other end",
			(long)haystackRaw.rfind(needleUtf8), 3);

	test_group("Mixed: operator==/compare() must treat logically identical text as equal across encodings");
	StrVal	rawE("\xE9", ArrayCopy, StrRawBinary);			// U+00E9, one raw byte
	StrVal	utf8E("\xC3\xA9");				// U+00E9, proper UTF8
	expect("RawBinary 'e-acute' == UTF8 'e-acute' (same logical character)", rawE == utf8E);

	test_group("Mixed: toLower/toUpper on RawBinary data must not lose or corrupt characters");
	// Two independent Latin-1 characters: U+00C3 (A-tilde) and U+0089 (a C1 control code).
	// Byte 0xC3 looks like a UTF-8 2-byte lead, and 0x89 looks like a valid UTF-8
	// continuation byte, which is exactly the pattern that trips up transform()'s
	// UTF8Len()-based pointer stepping when the source is really RawBinary.
	StrVal	rawTwoChars("\xC3\x89", ArrayCopy, StrRawBinary);
	expect_eq_int("rawTwoChars starts with 2 characters", (long)rawTwoChars.length(), 2);
	StrVal	lowered = rawTwoChars;
	lowered.toLower();
	expect_eq_int("toLower() must preserve the character count (2)", (long)lowered.length(), 2);
	expect_eq_ch("lowered[0] is U+00E3 (a-tilde, lowercased)", lowered[0], (UCS4)0x00E3);
	expect_eq_ch("lowered[1] is U+0089 (unchanged, no lowercase mapping)", lowered[1], (UCS4)0x0089);
}

/*
 * Reading a number at a resolution the caller names: an exact integer instead of
 * a rounding, which is what a value counted in hundredths - or in 10^-8 seconds
 * - wants. The same text read at two resolutions is the same value counted in
 * different units, and nothing is ever rounded.
 */
void
fixed_point_tests()
{
	ErrNum	err = 0;
	StrValIndex	scanned = 0;

	test_group("asFixedPoint: a resolution the caller names");

	expect_eq_int("1.5 at eight places",
			(long)StrVal("1.5").asFixedPoint<int64_t>(8, &err, 10), 150000000);
	expect_eq_err("...with no error", err, ErrNum(0));
	expect_eq_int("1.5 at two places, the same value in hundredths",
			(long)StrVal("1.5").asFixedPoint<int64_t>(2, &err, 10), 150);
	expect_eq_err("...also with no error", err, ErrNum(0));
	expect_eq_int("a whole number is scaled up",
			(long)StrVal("12").asFixedPoint<int64_t>(2, &err, 10), 1200);
	expect_eq_int("a negative fraction at eight places",
			(long)StrVal("-0.00000001").asFixedPoint<int64_t>(8, &err, 10), -1);
	expect_eq_int("a fraction with no whole part",
			(long)StrVal(".5").asFixedPoint<int64_t>(2, &err, 10), 50);
	expect_eq_err("...which reads cleanly", err, ErrNum(0));
	expect_eq_int("...and so does its negative",
			(long)StrVal("-.5").asFixedPoint<int64_t>(2, &err, 10), -50);
	expect_eq_int("a comma is a radix point too",
			(long)StrVal("1,5").asFixedPoint<int64_t>(1, &err, 10), 15);

	// The radix is the caller's, and a point is a point in any radix: this one
	// is a binary fixed-point read, hex 1.8 being one and a half, in sixteenths
	expect_eq_int("1.8 in hex, one place, is 24 sixteenths",
			(long)StrVal("0x1.8").asFixedPoint<int64_t>(1, &err, 0), 24);
	expect_eq_err("...with the radix detected", err, ErrNum(0));

	/*
	 * More places than were asked for: the number stops and says so, and the
	 * caller decides whether that is a rounding or a mistake. This is the
	 * whole reason the reader reports instead of deciding.
	 */
	expect_eq_int("12.345 at two places returns 1234",
			(long)StrVal("12.345").asFixedPoint<int64_t>(2, &err, 10, &scanned), 1234);
	expect_eq_err("...reporting the third place as trailing text", err, ErrNum(STRERR_TRAILING_TEXT));
	expect_eq_int("...ending where it stopped", (long)scanned, 5);

	test_group("asFixedPoint and asInteger divide the work");

	// The same text read as a whole number stops at the point: the two readers
	// do not overlap, and neither of them rounds
	expect_eq_int("1.5 as a whole number is 1",
			(long)StrVal("1.5").asInteger<int64_t>(&err, 10), 1);
	expect_eq_err("...with the fraction as trailing text", err, ErrNum(STRERR_TRAILING_TEXT));

	err = 0;
	StrVal(".5").asInteger<int64_t>(&err, 10);
	expect_eq_err("a fraction alone is not a whole number", err, STRERR_NOT_NUMBER);
	err = 0;
	StrVal(".").asFixedPoint<int64_t>(2, &err, 10);
	expect_eq_err("...nor is a point with no digits either side of it", err, STRERR_NOT_NUMBER);

	test_group("asInteger: the width is the caller's");

	expect_eq_int("a long long reads what an int32_t cannot",
			(long long)StrVal("4000000000").asInteger<long long>(&err, 10), 4000000000LL);
	expect_eq_err("...with no error", err, ErrNum(0));
	expect_eq_int("an int16_t reads what fits it",
			(long)StrVal("32767").asInteger<int16_t>(&err, 10), 32767);
	expect_eq_err("...with no error", err, ErrNum(0));
	expect_eq_int("...and stops at the last digit that fits",
			(long)StrVal("32768").asInteger<int16_t>(&err, 10), 3276);
	expect_eq_err("...reporting an overflow, not a rounding", err, ErrNum(STRERR_SET, STRERR_NUMBER_OVERFLOW));

	/*
	 * The two failures are different complaints, and the difference is what the
	 * time layer needs of them: a resolution coarser than the text has lost
	 * precision and may be lived with, while digits the type cannot hold mean
	 * the number is not this number at all, and a caller should not carry on
	 * with it. Both return the digits that fitted; only the report differs.
	 */
	expect_eq_int("too many places is a rounding, and the value is answered",
			(long)StrVal("1.234567890").asFixedPoint<int64_t>(8, &err, 10), 123456789);
	expect_eq_err("...reported as trailing text", err, ErrNum(STRERR_SET, STRERR_TRAILING_TEXT));
	expect_eq_int("too many digits is an overflow, and the value is answered too",
			(long)StrVal("4000000000").asInt32(&err, 10), 400000000);
	expect_eq_err("...reported as an overflow", err, ErrNum(STRERR_SET, STRERR_NUMBER_OVERFLOW));

	expect_eq_int("a uint32_t reads a value no signed 32-bit type holds",
			(long)StrVal("4000000000").asInteger<uint32_t>(&err, 10), 4000000000L);
	expect_eq_err("...with no error", err, ErrNum(0));


	test_group("asInteger: unsigned types");

	/*
	 * A prefix is stripped when the radix is 16 or 2, as C does, so that a bit
	 * pattern can be read as what it is: 0xff in radix 16 is 255, and not 0
	 * with "xff" trailing. For any other radix a prefix is not one, and x is
	 * simply not a digit.
	 */
	expect_eq_int("0xff read in radix 16 is 255",
			(long)StrVal("0xff").asInteger<uint8_t>(&err, 16), 255);
	expect_eq_err("...with no error", err, ErrNum(0));
	expect_eq_int("0b101 read in radix 2 is 5",
			(long)StrVal("0b101").asInteger<uint8_t>(&err, 2), 5);
	expect_eq_err("...with no error", err, ErrNum(0));
	expect_eq_int("...and a prefix is not one in radix 10", 
			(long)StrVal("0xff").asInteger<uint8_t>(&err, 10), 0);
	expect_eq_err("...where it is 0 and trailing text", err, ErrNum(STRERR_SET, STRERR_TRAILING_TEXT));

	{
		ErrNum	drained = 0;

		reported(drained);	// Clear what that assertion reported, for the next one
	}

	/*
	 * A minus sign into a type with no sign has no meaning, so the number
	 * cannot be read at all: refused rather than wrapped as C's strtoul wraps
	 * it, a bit pattern being asked for by reading it in a base, as above.
	 */
	{
		ErrNum	said_err = 0;

		expect_eq_int("a negative read as unsigned returns nothing",
				(long)StrVal("-5").asInteger<uint32_t>(&err, 10), 0);
		expect_eq_err("...and says why", err, ErrNum(STRERR_SET, STRERR_NEGATIVE_UNSIGNED));
		StrVal	why = reported(said_err);
		expect("...naming the text and the radix",
			why.find(StrVal("-5")) >= 0 && why.find(StrVal("10")) >= 0);
		expect_eq_err("...reported as that number", said_err, ErrNum(STRERR_SET, STRERR_NEGATIVE_UNSIGNED));
	}
	expect_eq_int("...while a plus sign is just a sign",
			(long)StrVal("+5").asInteger<uint32_t>(&err, 10), 5);
	expect_eq_err("...with no error", err, ErrNum(0));

}
