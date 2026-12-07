#include <xstd/utf_find.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

namespace {
	size_t failures = 0;
	void check( bool cond, const char* what ) {
		if ( !cond ) {
			if ( failures < 20 )
				std::fprintf( stderr, "FAIL %s\n", what );
			++failures;
		}
	}

	struct rng {
		uint64_t state;
		size_t below( size_t n ) {
			state ^= state << 13;
			state ^= state >> 7;
			state ^= state << 17;
			return state % n;
		}
	};

	constexpr uint32_t key( uint32_t v, bool fold ) { return fold && v >= 'A' && v <= 'Z' ? v + ( 'a' - 'A' ) : v; }

	using values = std::span<const uint32_t>;

	bool matches_at( values hay, values needle, size_t pos, bool fold ) {
		for ( size_t j = 0; j != needle.size(); ++j ) {
			if ( key( hay[ pos + j ], fold ) != key( needle[ j ], fold ) )
				return false;
		}
		return true;
	}

	size_t ref_find( values hay, values needle, bool fold, bool reverse = false ) {
		if ( needle.size() > hay.size() )
			return std::string::npos;
		const size_t last = hay.size() - needle.size();
		for ( size_t i = 0; i <= last; ++i ) {
			const auto pos = reverse ? last - i : i;
			if ( matches_at( hay, needle, pos, fold ) )
				return pos;
		}
		return std::string::npos;
	}

	std::vector<size_t> ref_iter( values hay, values needle, bool fold ) {
		std::vector<size_t> out;
		for ( size_t pos = 0; pos + needle.size() <= hay.size(); ) {
			if ( matches_at( hay, needle, pos, fold ) ) {
				out.push_back( pos );
				pos += std::max( size_t{ 1 }, needle.size() );
			} else {
				++pos;
			}
		}
		return out;
	}

	// Byte order is created independently of the fold used by the implementation.
	//
	template<typename C, bool Foreign>
	std::basic_string<C> units( values input ) {
		std::basic_string<C> out;
		out.reserve( input.size() );
		for ( auto v : input ) {
			if constexpr ( Foreign ) {
				uint32_t swapped = 0;
				for ( size_t i = 0; i != sizeof( C ); ++i ) {
					swapped = ( swapped << 8 ) | ( v & 0xff );
					v >>= 8;
				}
				v = swapped;
			}
			out.push_back( C( v ) );
		}
		return out;
	}

	template<typename C>
	std::vector<uint32_t> alphabet() {
		std::vector<uint32_t> out{ 'a', 'A', 'b', 'B', 'z', 'Z', '@', '[', '`', '{', 0, 0xc1, 0xe1 };
		if constexpr ( sizeof( C ) >= 2 )
			out.insert( out.end(), { 0x4100, 0x6100, 0x0141, 0x3042 } );
		if constexpr ( sizeof( C ) == 4 )
			out.insert( out.end(), { 0x41000000, 0x1f600 } );
		return out;
	}

	template<typename Iter>
	std::vector<size_t> collect( Iter& iter ) {
		std::vector<size_t> out;
		for ( auto pos : iter )
			out.push_back( pos );
		return out;
	}

	template<typename C, bool Foreign>
	void check_case( values hay_v, values needle_v ) {
		using namespace xstd;
		using enc         = std::conditional_t<Foreign, codepoint_cvt<C, true>, void>;
		const auto hay    = units<C, Foreign>( hay_v );
		const auto needle = units<C, Foreign>( needle_v );
		for ( bool fold : { false, true } ) {
			const auto f = fold ? utf_ifind<enc>( hay, needle ) : utf_find<enc>( hay, needle );
			const auto r = fold ? utf_irfind<enc>( hay, needle ) : utf_rfind<enc>( hay, needle );
			check( f == ref_find( hay_v, needle_v, fold ), fold ? "utf_ifind" : "utf_find" );
			check( r == ref_find( hay_v, needle_v, fold, true ), fold ? "utf_irfind" : "utf_rfind" );
			auto it               = fold ? utf_ifind_all<enc>( hay, needle ) : utf_find_all<enc>( hay, needle );
			const auto [ lo, hi ] = it.size_hint();
			std::vector<size_t> got;
			if ( auto first = it.next() ) {
				got.push_back( *first );
				auto clone      = it;
				const auto rest = collect( clone );
				got.insert( got.end(), rest.begin(), rest.end() );
				check( collect( it ) == rest, "copied scan resumes at the same candidate" );
			}
			check( !it.next() && !it.next(), "scan remains exhausted" );
			check( got == ref_iter( hay_v, needle_v, fold ), fold ? "utf_ifind_all" : "utf_find_all" );
			check( lo <= got.size() && ( !hi || got.size() <= *hi ), "scan size bounds" );
		}
	}

	template<typename C, bool Foreign>
	void random_differential( uint64_t seed ) {
		rng random{ seed };
		const auto full = alphabet<C>();
		for ( size_t len = 0; len <= 200; ++len ) {
			for ( size_t round = 0; round != 6; ++round ) {
				// Tiny alphabets make dense partial matches; the full one mixes in near misses.
				const size_t size = std::array<size_t, 4>{ 2, 3, 4, full.size() }[ round % 4 ];
				const auto pool   = values{ full }.subspan( random.below( full.size() - size + 1 ), size );
				std::vector<uint32_t> hay( len );
				for ( auto& v : hay )
					v = pool[ random.below( size ) ];
				for ( size_t i = 0; i != 4; ++i ) {
					std::vector<uint32_t> needle;
					if ( len != 0 && random.below( 3 ) != 0 ) {
						const auto at = random.below( len );
						const auto m  = 1 + random.below( std::min( len - at, size_t{ 70 } ) );
						for ( auto v : values{ hay }.subspan( at, m ) )
							needle.push_back( key( v, random.below( 2 ) == 0 ) );
					} else {
						needle.resize( random.below( 8 ) );
						for ( auto& v : needle )
							v = pool[ random.below( size ) ];
					}
					check_case<C, Foreign>( hay, needle );
				}
				check_case<C, Foreign>( hay, {} );
				check_case<C, Foreign>( hay, hay );
				auto longer = hay;
				longer.push_back( pool.front() );
				check_case<C, Foreign>( hay, longer );
			}
		}
	}

	template<typename C, bool Foreign>
	void planted() {
		const std::array<uint32_t, 1> q{ 'q' };
		const std::array<uint32_t, 2> qq{ 'q', 'Q' }, nul{ 0, 'Y' };
		const std::array<uint32_t, 3> axb{ 'a', 'x', 'B' };
		const std::array<uint32_t, 4> yyyz{ 'y', 'y', 'y', 'Z' };
		std::array<uint32_t, 65> k;
		k.fill( 'k' );
		for ( const auto needle : std::array<values, 7>{ q, qq, axb, nul, yyyz, values{ k }.first( 64 ), k } ) {
			for ( size_t len = needle.size(); len <= 200; ++len ) {
				std::vector<uint32_t> hay( len, 'x' );
				for ( size_t pos = 0; pos <= len - needle.size(); ++pos ) {
					for ( size_t i = 0; i != needle.size(); ++i ) {
						const auto v      = needle[ i ];
						const bool letter = ( v >= 'a' && v <= 'z' ) || ( v >= 'A' && v <= 'Z' );
						hay[ pos + i ]    = letter ? v ^ 0x20 : v;
					}
					check_case<C, Foreign>( hay, needle );
					std::copy( needle.begin(), needle.end(), hay.begin() + pos );
					check_case<C, Foreign>( hay, needle );
					hay[ pos ] = 'x';
				}
			}
		}
	}

	template<typename C, bool Foreign>
	void periodic() {
		const std::array<uint32_t, 5> a{ 'a', 'a', 'a', 'a', 'a' }, upper{ 'A', 'A', 'A', 'A', 'A' };
		const std::array<uint32_t, 3> aba{ 'a', 'b', 'a' };
		const std::array<uint32_t, 2> ba{ 'B', 'A' };
		for ( size_t len = 0; len <= 200; ++len ) {
			std::vector<uint32_t> hay( len, 'a' );
			for ( size_t m = 1; m <= 5; ++m ) {
				check_case<C, Foreign>( hay, values{ a }.first( m ) );
				check_case<C, Foreign>( hay, values{ upper }.first( m ) );
			}
			for ( size_t i = 1; i < len; i += 2 )
				hay[ i ] = 'b';
			check_case<C, Foreign>( hay, aba );
			check_case<C, Foreign>( hay, ba );
		}
	}

	// Probe hits must still verify the whole needle. After a match extends past
	// its candidate block, resume at the next non-overlapping start.
	//
	template<typename C, bool Foreign>
	void long_matches_resume() {
		std::array<uint32_t, 65> needle;
		needle.fill( 'A' );
		needle.back() = 'Z';
		std::array<uint32_t, 262> hay;
		hay.fill( 'x' );
		for ( size_t pos : { 2, 67, 132, 197 } )
			std::copy( needle.begin(), needle.end(), hay.begin() + pos );
		hay[ 2 + 63 ] = 'B';
		hay[ 197 ]    = 'a';
		check_case<C, Foreign>( hay, needle );
	}

	void empty_needle_and_haystack() {
		using namespace xstd;
		check( utf_find( "", "" ) == 0, "empty first match" );
		check( utf_rfind( "", "" ) == 0, "empty last match" );
		check( utf_find( "", "a" ) == std::string::npos, "empty haystack" );
		check( utf_rfind( "ab", "abc" ) == std::string::npos, "needle longer than haystack" );
		auto a = utf_find_all( "ab", "" );
		auto b = utf_find_all( "", "" );
		check( a.size_hint() == decltype( a.size_hint() ){ 3, 3 }, "empty needle exact size hint" );
		check( collect( a ) == std::vector<size_t>{ 0, 1, 2 }, "empty needle matches end offset too" );
		check( collect( b ) == std::vector<size_t>{ 0 }, "empty needle in empty haystack" );
	}

	void utf8_boundaries() {
		using namespace xstd;
		constexpr std::array<std::u8string_view, 10> pieces{ u8"a", u8"A", u8"é", u8"É", u8"日", u8"ß", u8"K", u8"k", u8"\u212a", u8" " };
		rng random{ 0x2545f4914f6cdd1d };
		for ( size_t len = 0; len <= 80; ++len ) {
			std::u8string hay;
			for ( size_t i = 0; i != len; ++i )
				hay += pieces[ random.below( pieces.size() ) ];
			const std::vector<uint32_t> hb( hay.begin(), hay.end() );
			for ( size_t i = 0; i != 8; ++i ) {
				std::u8string needle;
				for ( size_t n = random.below( 4 ); n != 0; --n )
					needle += pieces[ random.below( pieces.size() ) ];
				const std::vector<uint32_t> nb( needle.begin(), needle.end() );
				const auto f = utf_ifind( hay, needle ), r = utf_irfind( hay, needle );
				check( f == ref_find( hb, nb, true ), "UTF-8 first byte offset" );
				check( r == ref_find( hb, nb, true, true ), "UTF-8 last byte offset" );
				auto boundary = [ & ]( size_t pos ) { return pos == hay.size() || ( hay[ pos ] & 0xc0 ) != 0x80; };
				for ( auto at : { f, r } ) {
					if ( at != std::string::npos ) {
						check( at <= hay.size() && needle.size() <= hay.size() - at && boundary( at ) && boundary( at + needle.size() ) && matches_at( hb, nb, at, true ), "UTF-8 match has codepoint boundaries" );
					}
				}
			}
		}
	}

	void utf8_raw_units() {
		using namespace xstd;
		const std::u8string_view hay = u8"éAéa";
		const auto tail              = hay.substr( 1, 2 );
		const auto bytes             = []( std::u8string_view s ) { return std::string_view{ reinterpret_cast<const char*>( s.data() ), s.size() }; };
		check( utf_find( hay, tail ) == 1, "raw UTF-8 search can start at a continuation byte" );
		check( utf_irfind( bytes( hay ), bytes( tail ) ) == 4, "raw byte reverse search folds beside a continuation byte" );
		auto empty = utf_ifind_all( hay, u8"" );
		check( collect( empty ) == std::vector<size_t>{ 0, 1, 2, 3, 4, 5, 6 }, "empty UTF-8 needle yields every byte offset" );
	}

	void non_ascii_units_compare_exactly() {
		using namespace xstd;
		check( utf_ifind( u8"\u212a"
						  u8"elvin",
						  u8"kelvin" ) == std::string::npos,
			   "no Kelvin sign fold" );
		check( utf_ifind( u8"STRASSE", u8"straße" ) == std::string::npos, "no sharp s fold" );
		check( utf_ifind( u8"CAFÉ café", u8"CAFé" ) == 6, "accented capitals differ" );
		check( utf_ifind( u8"CAFÉ", u8"café" ) == std::string::npos, "no accented capital fold" );
		check( utf_ifind( u8"CAFÉ café", u8"CAFÉ" ) == 0, "accented capital exact match" );
		check( utf_ifind( u8"xx CAFé", u8"café" ) == 3, "ASCII fold beside non-ASCII" );
	}

	template<typename C, bool Foreign = false>
	void encoding_tests( uint64_t seed ) {
		random_differential<C, Foreign>( seed );
		planted<C, Foreign>();
		periodic<C, Foreign>();
		long_matches_resume<C, Foreign>();
	}
}

int main() {
	encoding_tests<char8_t>( 0x9e3779b97f4a7c15 );
	encoding_tests<char16_t>( 0xd1b54a32d192ed03 );
	encoding_tests<char16_t, true>( 0x8cb92ba72f3d8dd7 );
	encoding_tests<char32_t>( 0xa0761d6478bd642f );
	encoding_tests<char32_t, true>( 0xe7037ed1a0b428db );
	empty_needle_and_haystack();
	utf8_boundaries();
	utf8_raw_units();
	non_ascii_units_compare_exactly();
	return failures != 0;
}
