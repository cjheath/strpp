/*
 * Variant data type: the two reports it makes, which cannot be made from the
 * header because reporting needs the message set. See src/strval.cpp.
 */
#include	<variant.h>
#include	<strpp_msg.h>			// The functions that report

const char*	Variant::type_names[] = {
	"None",
	// , "Boolean"
	"Integer",
	"Long",
	"LongLong",
	"UInteger",
	"ULong",
	"ULongLong",
	"Interval",
	"DateTime",
	// , "BigNum", "Float", "Double"
	"String",
	"StrArray",
	"VarArray",
	"StrVarMap"
};

/*
 * Ordering. Types which hold the same kind of thing share a rank, and ranks
 * order in the sequence of VariantType.
 */
static int
ordering_rank(Variant::VariantType t)
{
	return t >= Variant::Integer && t <= Variant::ULongLong ? Variant::Integer : t;
}

template<typename T> static int
order(const T& a, const T& b)
{
	return a < b ? -1 : (b < a ? 1 : 0);
}

static int
compare_element(const StrVal& a, const StrVal& b)
{
	return order(a.compare(b), 0);
}

static int
compare_element(const Variant& a, const Variant& b)
{
	return a.compare(b);
}

// Element by element, a shorter array before any longer one which it begins
template<typename A> static int
compare_elements(const A& a, const A& b)
{
	auto	ae = a.asElements();
	auto	be = b.asElements();
	if (ae == be && a.length() == b.length())
		return 0;		// The same elements

	for (typename A::Index i = 0; i < a.length() && i < b.length(); i++)
		if (int c = compare_element(ae[i], be[i]))
			return c;
	return order(a.length(), b.length());
}

void
Variant::number_parts(bool& negative, unsigned long long& bits) const
{
	long long	value = 0;

	negative = false;
	switch (_type)
	{
	case UInteger:	bits = v_unsigned();		return;
	case ULong:	bits = v_unsigned_long();	return;
	case ULongLong:	bits = v_unsigned_longlong();	return;
	case Integer:	value = u.i;			break;
	case Long:	value = u.l;			break;
	case LongLong:	value = u.ll;			break;
	default:	must_be(LongLong);		break;	// Not a number
	}
	negative = value < 0;
	bits = (unsigned long long)value;	// Keeps the order of negative values
}

int
Variant::compare(const Variant& other) const
{
	if (int c = order(ordering_rank(_type), ordering_rank(other._type)))
		return c;

	if (is_number(_type))
	{
		bool			negative, other_negative;
		unsigned long long	bits, other_bits;

		number_parts(negative, bits);
		other.number_parts(other_negative, other_bits);
		if (negative != other_negative)
			return negative ? -1 : 1;
		return order(bits, other_bits);
	}

	switch (_type)
	{
	default:	must_be(None);		// Report a type which has no order
			return 0;

	case None:	return 0;

	case Interval:	// FALL THROUGH
	case DateTime:	return order(u.tt, other.u.tt);

	case String:	return compare_element(StrVal(u.str), StrVal(other.u.str));

	case StrArray:	return compare_elements(u.str_arr, other.u.str_arr);

	case VarArray:	return compare_elements(u.var_arr, other.u.var_arr);

	case StrVarMap:
		{
			auto	a = u.var_map.begin();
			auto	b = other.u.var_map.begin();
			for (; a != u.var_map.end() && b != other.u.var_map.end(); ++a, ++b)
			{
				if (int c = compare_element(a->first, b->first))
					return c;
				if (int c = a->second.compare(b->second))
					return c;
			}
			return order(u.var_map.size(), other.u.var_map.size());
		}
	}
}

/*
 * Inside an array, each element of the prefix matches a whole element, except
 * that a last element which is itself an array matches by the same rule. The
 * keys which match are then together in the ordering of compare().
 */
bool
Variant::starts_with(const Variant& prefix) const
{
	if (_type != prefix._type)
		return compare(prefix) == 0;	// Numbers of different types

	switch (_type)
	{
	default:	return compare(prefix) == 0;

	case String:
		{
			StrVal	start(prefix.u.str);
			return StrVal(u.str).head(start.length()) == start;
		}

	case StrArray:
		{
			StringArray::Index	n = prefix.u.str_arr.length();
			if (n > u.str_arr.length())
				return false;

			auto	a = u.str_arr.asElements();
			auto	p = prefix.u.str_arr.asElements();
			for (StringArray::Index i = 0; i < n; i++)
				if (compare_element(a[i], p[i]) != 0)
					return false;
			return true;
		}

	case VarArray:
		{
			VariantArray::Index	n = prefix.u.var_arr.length();
			if (n == 0 || n > u.var_arr.length())
				return n == 0;

			const Variant*	a = u.var_arr.asElements();
			const Variant*	p = prefix.u.var_arr.asElements();
			for (VariantArray::Index i = 0; i < n-1; i++)
				if (a[i].compare(p[i]) != 0)
					return false;
			return a[n-1]._type == VarArray
				? a[n-1].starts_with(p[n-1])
				: a[n-1].compare(p[n-1]) == 0;
		}
	}
}

/*
 * The type assertion. It both reports and asserts: a program built with
 * assertions left out would otherwise carry on with the wrong type, so the
 * report is made whether or not the assertion is.
 */
void
Variant::must_be(VariantType t) const
{
	if (_type == t)
		return;

	ErrorVAR_WrongType(type_names[t], type_names[_type]);
	assert(!"Mismatched type");
}

/*
 * A coercion to a type that coerce() has no case for. Every type Variant knows
 * has one, so this is a type that was added to the enum and not implemented:
 * the value is kept, and the gap is reported rather than passed over. Where
 * assertions are on this does not return, and the coercion that was asked for
 * is plainly the thing to fix.
 */
void
Variant::no_coercion(VariantType t) const
{
	ErrorVAR_NoCoercion(type_name_at(_type), type_name_at(t));
	assert(!"Coercion not implemented");
}

/*
 * A number that the type it was asked for cannot hold: the report names the
 * type and the value, where must_be above can name only two types.
 *
 * Where assertions are on, this does not return, and the caller never sees the
 * wrong number it would otherwise have been given. Where they are off, no data
 * loss is tolerable, so the value is kept instead of being thrown away: the
 * Variant is left of the closest type that holds it, which any later read -
 * as_signed, as_longlong, type, as_json - then returns correctly. The caller
 * asked for a type that cannot hold the value and gets what it asked for; the
 * data is still there, and the buffer says what happened.
 */
void
Variant::cannot_convert(VariantType t)
{
	ErrorVAR_DoesNotFit(value_text(), type_names[t]);
	assert(!"Value does not fit the type it was asked for");

	VariantType	to = fitting_signed();
	if (to != _type && to != None)
		coerce(to);		// It fits, so this cannot fail
}
