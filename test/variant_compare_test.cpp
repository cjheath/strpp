/*
 * Tests for the ordering of Variant values.
 *
 * (c) Copyright Clifford Heath 2026. See LICENSE file for usage rights.
 */
#include	<variant.h>
#include	<cowmap.h>

#include	<unistd.h>
#include	<climits>

static int	test_count = 0;
static int	failure_count = 0;

/*
 * The one way out, for everything this test says: the text is a StrVal, and is
 * written in as many calls as it takes. Nothing here uses printf.
 */
static void
say(StrVal text)
{
	const char*	cp = text.asUTF8();
	ssize_t		bytes = text.numBytes();
	while (bytes > 0)
	{
		ssize_t	written = write(1, cp, bytes);
		if (written <= 0)
			break;			// Nothing more can be done about it
		cp += written;
		bytes -= written;
	}
}

static void
expect(const StrVal& when, bool ok)
{
	test_count++;
	if (ok)
		return;

	failure_count++;
	say(StrVal::format("{1}:\t{2}: FAIL\n", Variant((int)test_count) << when));
}

// a sorts before b, by every operator and in both directions
static void
expect_before(const StrVal& when, const Variant& a, const Variant& b)
{
	expect(when, a.compare(b) == -1 && b.compare(a) == 1
		&& a < b && a <= b && b > a && b >= a && a != b
		&& !(b < a) && !(a == b) && a == a && b == b);
}

static void
expect_same(const StrVal& when, const Variant& a, const Variant& b)
{
	expect(when, a.compare(b) == 0 && b.compare(a) == 0
		&& a == b && a <= b && a >= b && !(a != b) && !(a < b) && !(a > b));
}

static Variant
list(const Variant& a, const Variant& b)
{
	return Variant(a << b);
}

static Variant
strings(const char* a, const char* b = 0, const char* c = 0)
{
	StringArray	s;
	for (const char* cp : {a, b, c})
		if (cp)
			s += StrVal(cp);
	return Variant(s);
}

static void
number_tests()
{
	expect_before("integers", Variant(2), Variant(10));
	expect_before("negative integers", Variant(-10), Variant(-2));
	expect_before("negative before positive", Variant(-1), Variant(0));
	expect_same("one number in two signed types", Variant(7), Variant(7LL));
	expect_same("one number, signed and unsigned", Variant(7L), Variant(7u));
	expect_before("negative before any unsigned", Variant(-1), Variant(0u));
	expect_before("unsigned beyond INT_MAX", Variant(INT_MAX), Variant(UINT_MAX));
	expect_before("unsigned beyond LLONG_MAX", Variant(LLONG_MAX), Variant(ULLONG_MAX));
	expect_before("the extremes", Variant(LLONG_MIN), Variant(ULLONG_MAX));
}

static void
scalar_tests()
{
	expect_same("two None values", Variant(), Variant());
	expect_before("strings", Variant("apple"), Variant("banana"));
	expect_before("a string before one which it begins", Variant("car"), Variant("cart"));
	expect_same("equal strings", Variant("car"), Variant(StrVal("car")));
	expect_before("intervals", Variant(Interval(-5)), Variant(Interval(5)));
	expect_before("instants", Variant(DateTime::fromTicks(1000)), Variant(DateTime::fromTicks(2000)));
}

static void
rank_tests()
{
	StrVal	keys[] = {StrVal("a")};
	Variant	values[] = {Variant(1)};
	Variant	ranked[] = {
		Variant(), Variant(1000), Variant(Interval(1)), Variant(DateTime::fromTicks(1)),
		Variant("0"), strings("a"), Variant(values, 1), Variant(keys, values, 1)
	};
	bool	ok = true;
	for (int i = 0; i < 8; i++)
		for (int j = 0; j < 8; j++)
			ok = ok && ranked[i].compare(ranked[j]) == (i < j ? -1 : (i > j ? 1 : 0));
	expect("values of different kinds order by kind", ok);
}

static void
array_tests()
{
	expect_same("equal arrays built apart", list("Smith", 7), list("Smith", 7));
	expect_before("the first element decides", list("Jones", 9), list("Smith", 1));
	expect_before("then the second", list("Smith", 1), list("Smith", 9));
	expect_before("an array before one which it begins", Variant(list("a", "b").as_variant_array().head(1)), list("a", "b"));
	expect_same("a shared array", Variant(list(1, 2)), Variant(list(1, 2)));

	// A composite identifier which holds its components' identifiers
	Variant		person = list("Smith", "Ann");
	Variant		company = list("Acme", 1);
	Variant		directorship = list(person, company);
	expect_same("nested arrays", directorship, list(list("Smith", "Ann"), list("Acme", 1)));
	expect_before("by the first component", directorship, list(list("Smith", "Bob"), company));
	expect_before("then by the second", directorship, list(person, list("Bolt", 1)));

	// Comparison of equal deeply nested arrays takes time linear in the depth
	Variant		deep1(1), deep2(1);
	for (int i = 0; i < 200; i++)
	{
		deep1 = list(deep1, 1);
		deep2 = list(deep2, 1);
	}
	expect_same("deeply nested arrays", deep1, deep2);

	expect_same("equal string arrays built apart", strings("a", "b", "c"), strings("a", "b", "c"));
	expect_before("string arrays", strings("a", "b", "c"), strings("a", "b", "d"));
	expect_before("a shorter string array", strings("a", "b"), strings("a", "b", "c"));
}

static void
map_tests()
{
	StrVal	ab[] = {StrVal("a"), StrVal("b")};
	StrVal	ac[] = {StrVal("a"), StrVal("c")};
	Variant	low[] = {Variant(1), Variant(2)};
	Variant	high[] = {Variant(1), Variant(3)};

	expect_same("equal maps", Variant(ab, low, 2), Variant(ab, low, 2));
	expect_before("maps by key", Variant(ab, low, 2), Variant(ac, low, 2));
	expect_before("maps by value", Variant(ab, low, 2), Variant(ab, high, 2));
	expect_before("a shorter map", Variant(ab, low, 1), Variant(ab, low, 2));
}

static void
key_tests()
{
	using	Map = CowMap<int, Variant>;
	Map	m;
	m.insert(list("Smith", 2), 1);
	m.insert(list("Jones", 10), 2);
	m.insert(list("Jones", 9), 3);
	m.insert(list("Smith", 2), 4);		// Replaces the first

	expect("a Variant is a CowMap key", m.size() == 3 && m[list("Smith", 2)] == 4);
	int	order = 0;
	for (auto it = m.begin(); it != m.end(); ++it)
		order = order * 10 + it->second;
	expect("and the map iterates in key order", order == 324);
}

// Each key that a prefix iterator visits adds its value as a decimal digit
static int
under(const CowMap<int, Variant>& m, const Variant& prefix)
{
	int	visited = 0;
	for (CowMap<int, Variant>::PrefixIter it(m, prefix); it; ++it)
		visited = visited * 10 + it.value();
	return visited;
}

static Variant
list(const Variant& a)
{
	VariantArray	v;
	v.append(a);
	return Variant(v);
}

static void
prefix_tests()
{
	expect("a string prefix", Variant("cart").starts_with("car") && !Variant("car").starts_with("cart"));
	expect("an array prefix takes whole elements", !list("Anna", 1).starts_with(list("Ann")));
	expect("a string array prefix", strings("a", "b").starts_with(strings("a")) && !strings("ab").starts_with(strings("a")));
	expect("a number starts with its equal only", Variant(12).starts_with(Variant(12u)) && !Variant(12).starts_with(1));
	expect("a key of another kind does not match", !Variant("a").starts_with(list("a")));

	CowMap<int, Variant>	m;
	// (owner identity, member identity)
	m.insert(list(list("Acme", 1), list("Smith", "Ann")), 1);
	m.insert(list(list("Acme", 1), list("Smith", "Bob")), 2);
	m.insert(list(list("Acme", 1), list("Smithson", "Al")), 3);
	m.insert(list(list("Acme", 12), list("Jones", "Cy")), 4);
	m.insert(list(list("Bolt", 1), list("Smith", "Ann")), 5);

	expect("by one owner", under(m, list(list("Acme", 1))) == 123);
	expect("by part of an owner identity", under(m, list(list("Acme"))) == 1234);
	expect("by owner and part of a member identity", under(m, list(list("Acme", 1), list("Smith"))) == 12);
	expect("by a whole key", under(m, list(list("Acme", 1), list("Smith", "Bob"))) == 2);
	expect("an empty array matches every array", under(m, Variant(VariantArray())) == 12345);
	expect("an absent owner", under(m, list(list("Core", 1))) == 0);
}

int
main(int argc, const char** argv)
{
	number_tests();
	scalar_tests();
	rank_tests();
	array_tests();
	map_tests();
	key_tests();
	prefix_tests();

	say(StrVal::format("Completed {1} tests with {2} failures\n", Variant((int)test_count) << (int)failure_count));
	return failure_count == 0 ? 0 : 1;
}
