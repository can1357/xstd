#include <xstd/enum_name.hpp>
#include <xstd/type_helpers.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace names_test {
	enum class color : int8_t { red = 0, green = 1, blue = -1 };
	enum flag : uint8_t { none, one };
	enum class sparse : int32_t { neg = -3, zero = 0, far = 300, huge = 0x7fffffff };
	enum wide : uint32_t { low = 1, high = 0x80000000u };
	enum class aliased : int { first = 1, second = 1, third = 2 };
	enum class opaque : int;
	enum class handle : uint64_t {};
	enum class extreme : int64_t { lo = INT64_MIN, hi = INT64_MAX };
	enum class top : int64_t { below = INT64_MAX - 1, max = INT64_MAX };
	enum class toggle : bool { off, on };
	struct thing {};

	void require( bool ok, const char* message ) {
		if ( !ok ) {
			std::fprintf( stderr, "FAIL: %s\n", message );
			std::exit( 1 );
		}
	}

	static_assert( xstd::try_name_enum( color::green ) == "green" );

	void check_enum_names() {
		// Runtime values keep the lookup from folding away.
		//
		volatile int8_t raw[] = { 0, 1, -1, 7, -7 };
		require( xstd::name_enum( color( raw[ 0 ] ) ) == "red", "enumerator lost its name" );
		require( xstd::name_enum( color( raw[ 1 ] ) ) == "green", "enumerator lost its name" );
		require( xstd::name_enum( color( raw[ 2 ] ) ) == "blue", "negative enumerator lost its name" );
		require( xstd::name_enum( color( raw[ 3 ] ) ) == "7", "unnamed value did not fall back to its number" );
		require( xstd::name_enum( color( raw[ 4 ] ) ) == "-7", "unnamed negative value did not fall back to its number" );
		require( xstd::try_name_enum( color( raw[ 3 ] ) ).empty(), "unnamed value resolved to a name" );
		require( xstd::name_enum( one ) == "one", "unscoped enumerator kept its scope" );
		require( xstd::name_enum( opaque( 1 ) ) == "1", "opaque enum value did not fall back to its number" );
		require( xstd::name_enum( handle( 5 ) ) == "5", "enum without enumerators did not fall back to its number" );

#if HAS_REFLECTION
		// Values the signature-parsing backend cannot reach.
		//
		require( xstd::name_enum( sparse::neg ) == "neg", "enumerator below -1 without -2 lost its name" );
		require( xstd::name_enum( sparse::far ) == "far", "enumerator past 256 lost its name" );
		require( xstd::name_enum( sparse::huge ) == "huge", "INT32_MAX enumerator lost its name" );
		require( xstd::name_enum( high ) == "high", "high-bit enumerator lost its name" );
		require( xstd::name_enum( sparse( 301 ) ) == "301", "unnamed sparse value did not fall back to its number" );
		require( xstd::name_enum( aliased( 1 ) ) == "first", "alias won over the first declared enumerator" );
		require( xstd::name_enum( aliased::third ) == "third", "enumerator after an alias lost its name" );
		require( xstd::name_enum( extreme::lo ) == "lo" && xstd::name_enum( extreme::hi ) == "hi", "INT64 extremes lost their names" );
		require( xstd::name_enum( extreme( 0 ) ) == "0", "value between INT64 extremes resolved to a name" );
		require( xstd::name_enum( top::max ) == "max", "contiguous range ending at INT64_MAX lost its name" );
		require( xstd::name_enum( top( INT64_MIN ) ) == "-9223372036854775808", "value wrapping into a contiguous range resolved to a name" );
		require( xstd::name_enum( toggle::on ) == "on", "bool-backed enumerator lost its name" );
#endif
	}

	template<typename Tag>
	void check_c_str() {
		require( std::string_view{ Tag::c_str() } == Tag::to_string(), "c_str disagrees with to_string" );
	}

	void check_tag_names() {
		require( xstd::type_tag<int>::to_string() == "int", "type name of int" );
		require( xstd::const_tag<42>::to_string() == "42", "value name of 42" );
		check_c_str<xstd::type_tag<int>>();
		check_c_str<xstd::type_tag<const thing*>>();
		check_c_str<xstd::type_tag<std::string_view>>();
		check_c_str<xstd::const_tag<color::green>>();
		check_c_str<xstd::const_tag<-5>>();

#if HAS_REFLECTION
		require( xstd::type_tag<int[ 3 ]>::to_string().ends_with( "[3]" ), "array type name truncated" );
#endif
	}
};

int main() {
	names_test::check_enum_names();
	names_test::check_tag_names();
	std::puts( HAS_REFLECTION ? "names: ok (reflection)" : "names: ok (signature parsing)" );
	return 0;
}
