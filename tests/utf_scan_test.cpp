#include <xstd/unit_set.hpp>
#include <xstd/utf_lines.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <tuple>
#include <vector>

namespace {
	using xstd::line_ends;
	using xstd::unit_set;
	constexpr line_ends modes[] = { line_ends::lf, line_ends::universal, line_ends::unicode };
	constexpr size_t npos       = std::string_view::npos;
	size_t failures             = 0;

	void check( bool ok, const char* what ) {
		if ( !ok ) {
			++failures;
			if ( failures <= 30 )
				std::fprintf( stderr, "FAIL %s\n", what );
		}
	}

	struct rng {
		uint64_t state;
		uint64_t step() {
			state ^= state << 13;
			state ^= state >> 7;
			state ^= state << 17;
			return state;
		}
	};

	template<typename C>
	uint32_t swap_unit( uint32_t v ) {
		uint32_t swapped = 0;
		for ( size_t i = 0; i < sizeof( C ); ++i ) {
			swapped = ( swapped << 8 ) | ( v & 0xff );
			v >>= 8;
		}
		return swapped;
	}

	template<typename C, bool Foreign = false>
	std::basic_string<C> encode( const std::vector<uint32_t>& values ) {
		std::basic_string<C> out;
		out.reserve( values.size() );
		for ( uint32_t v : values ) {
			if constexpr ( Foreign )
				v = swap_unit<C>( v );
			out.push_back( C( v ) );
		}
		return out;
	}

	template<typename C, bool Foreign = false, typename Is>
	void check_set_encoding( const unit_set& set, const std::vector<uint32_t>& values, Is is ) {
		using enc        = xstd::codepoint_cvt<C, Foreign>;
		const auto units = encode<C, Foreign>( values );
		const std::basic_string_view<C> v{ units };
		size_t first = npos, last = npos, first_not = npos, last_not = npos, count = 0;
		std::vector<std::pair<size_t, std::basic_string_view<C>>> fields;
		for ( size_t i = 0; i < values.size(); ++i ) {
			if ( is( values[ i ] ) ) {
				if ( first == npos )
					first = i;
				last = i;
				++count;
				if ( !fields.empty() && fields.back().second.empty() ) {
					auto& [ start, view ] = fields.back();
					view                  = v.substr( start, i - start );
				}
			} else {
				if ( first_not == npos )
					first_not = i;
				last_not = i;
				if ( fields.empty() || !fields.back().second.empty() )
					fields.emplace_back( i, std::basic_string_view<C>{} );
			}
		}
		if ( !fields.empty() && fields.back().second.empty() ) {
			auto& [ start, view ] = fields.back();
			view                  = v.substr( start );
		}
		check( set.find<enc>( v ) == first, "set find" );
		check( set.rfind<enc>( v ) == last, "set rfind" );
		check( set.find_not<enc>( v ) == first_not, "set find_not" );
		check( set.rfind_not<enc>( v ) == last_not, "set rfind_not" );
		check( set.count<enc>( v ) == count, "set count" );
		const size_t start    = first_not == npos ? v.size() : first_not;
		const size_t end      = last_not == npos ? 0 : last_not + 1;
		const auto trim_start = set.trim_start<enc>( v );
		const auto trim_end   = set.trim_end<enc>( v );
		const auto trim       = set.trim<enc>( v );
		check( trim_start.data() == v.data() + start && trim_start.size() == v.size() - start, "set trim_start slice" );
		check( trim_end.data() == v.data() && trim_end.size() == end, "set trim_end slice" );
		check( trim.data() == v.data() + start && trim.size() == ( end > start ? end - start : 0 ), "set trim slice" );
		size_t at = 0;
		for ( const auto& field : set.fields<enc>( v ) ) {
			check( at < fields.size() && field == fields[ at ] && field.second.data() == v.data() + field.first, "set field slice" );
			++at;
		}
		check( at == fields.size(), "set field count" );
	}

	template<typename Is>
	void check_set_all( const unit_set& set, const std::vector<uint32_t>& values, Is is ) {
		if ( std::all_of( values.begin(), values.end(), []( uint32_t v ) { return v < 256; } ) )
			check_set_encoding<char>( set, values, is );
		if ( std::all_of( values.begin(), values.end(), []( uint32_t v ) { return v < 0x10000; } ) ) {
			check_set_encoding<char16_t>( set, values, is );
			check_set_encoding<char16_t, true>( set, values, is );
		}
		check_set_encoding<char32_t>( set, values, is );
		check_set_encoding<char32_t, true>( set, values, is );
	}

	void test_sets() {
		constexpr auto ws = unit_set::ascii_whitespace;
		static_assert( unit_set::max_ranges == 8 );
		static_assert( unit_set{ "cab" } == unit_set{ { 'a', 'c' } } );
		static_assert( unit_set{ { 'a', 'f' }, { 'c', 'k' }, { 'l', 'm' } } == unit_set{ { 'a', 'm' } } );
		static_assert( unit_set{ { 'z', 'a' }, { 'q', 'q' } } == unit_set{ "q" } );
		static_assert( unit_set{ "" } == unit_set{} );
		static_assert( ws == unit_set{ "\t\n\v\f\r " } );
		for ( uint32_t v = 0; v < 0x300; ++v )
			check( ws.contains( v ) == ( ( v >= 9 && v <= 13 ) || v == 32 ), "ASCII whitespace membership" );
		static_assert( !ws.contains( UINT32_MAX ) && ws.is_ascii() && unit_set{}.is_ascii() );
		constexpr unit_set latin1{ { 0, 0xff } };
		static_assert( latin1.contains( 0xff ) && !latin1.contains( 0x100 ) );
		std::string adjacent;
		for ( int i = 0; i < 8; ++i )
			for ( int j = 0; j < 3; ++j )
				adjacent.push_back( char( i * 32 + j ) );
		const unit_set eight{ adjacent };
		for ( uint32_t v = 0; v < 0x400; ++v )
			check( eight.contains( v ) == ( v < 256 && v % 32 < 3 ), "eight merged ranges built from adjacent members" );
		static_assert( unit_set{ "\x7f" }.is_ascii() && !unit_set{ "\x80" }.is_ascii() );
		try {
			( void ) unit_set{ std::string_view{ "\0\2\4\6\10\12\14\16\20", 9 } };
			check( false, "nine disjoint ranges rejected" );
		} catch ( const std::length_error& e ) {
			check( std::string_view{ e.what() }.find( "max_ranges" ) != npos, "range limit error identifies max_ranges" );
		}

		constexpr unit_set lead{ "\xc3" };
		check( lead.find( "caf\xc3\xa9" ) == 3 && lead.find( u"caf\u00e9\u00c3" ) == 4, "UTF-8 raw member byte vs wide code unit" );

		std::string json, high, all;
		for ( int b = 0; b < 256; ++b ) {
			all.push_back( char( b ) );
			if ( b <= 0x1f || b == '"' || b == '\\' )
				json.push_back( char( b ) );
			if ( b >= 0x80 && b <= 0x9f )
				high.push_back( char( b ) );
		}
		high +=
			"\xc3\xff"
			"a";
		const std::pair<unit_set, std::string_view> cases[] = {
			{ ws, "\t\n\v\f\r " },
			{ unit_set{ "<>&" }, "<>&" },
			{ unit_set{ { 0, 0x1f }, { '"', '"' }, { '\\', '\\' } }, json },
			{ unit_set{ high }, high },
			{ unit_set{ { 0, 0xff } }, all },
			{ unit_set{}, "" },
			{ unit_set{ std::string_view{ "\0\2\4\6\10\12\14\xfe", 8 } }, { "\0\2\4\6\10\12\14\xfe", 8 } },
		};
		rng random{ 0x9e3779b97f4a7c15 };
		for ( const auto& [ set, members ] : cases ) {
			const auto is = [ & ]( uint32_t v ) { return v < 256 && members.find( char( v ) ) != npos; };
			std::vector<uint32_t> alphabet;
			for ( uint8_t m : members )
				alphabet.push_back( m );
			for ( uint8_t m : members ) {
				alphabet.push_back( uint8_t( m + 1 ) );
				alphabet.push_back( uint8_t( m - 1 ) );
			}
			alphabet.insert( alphabet.end(), { 0, 'x', 0x7f, 0x80, 0xfe, 0xff } );
			const size_t narrow = alphabet.size();
			alphabet.insert( alphabet.end(), { 0x100, 0x1ff, 0x0a00, 0x2000, 0x3000, 0xff00, 0xffff } );
			const size_t wide = alphabet.size();
			alphabet.insert( alphabet.end(), { 0x10ffff, 0x0a000000, 0xffffffff, 0x10020 } );
			for ( size_t len = 0; len <= 200; ++len ) {
				for ( size_t limit : { narrow, wide, alphabet.size() } ) {
					std::vector<uint32_t> values( len );
					for ( size_t trial = 0; trial < 3; ++trial ) {
						for ( auto& v : values )
							v = alphabet[ random.step() % limit ];
						check_set_all( set, values, is );
					}
				}
			}
			const uint32_t member = alphabet.front();
			for ( size_t len : { 63, 64, 65, 127, 128, 129, 191, 192, 193, 300 } ) {
				for ( uint64_t bias : { 2, 30 } ) {
					std::vector<uint32_t> values( len );
					for ( auto& v : values )
						v = random.step() % 32 < bias ? member : 0x3000;
					check_set_all( set, values, is );
				}
			}
			uint32_t other = 0;
			while ( other < 256 && is( other ) )
				++other;
			if ( members.empty() || other == 256 )
				continue;
			for ( size_t len : { 1, 2, 15, 16, 17, 31, 32, 33, 63, 64, 65, 100, 127, 128, 129, 200 } ) {
				for ( size_t at = 0; at < len; ++at ) {
					std::vector<uint32_t> values( len, other );
					values[ at ] = member;
					check_set_all( set, values, is );
					std::fill( values.begin(), values.end(), member );
					values[ at ] = other;
					check_set_all( set, values, is );
					std::fill( values.begin(), values.end(), 0x0a00 );
					values[ at ] = member;
					check_set_all( set, values, is );
				}
			}
		}

		check( ws.trim_str( " \vfoo bar\f" ) == "foo bar", "trim C whitespace" );
		auto split = ws.fields_str( " \vfoo bar\f" );
		check( split.next() == std::pair{ size_t( 2 ), std::string_view{ "foo" } } && split.next() == std::pair{ size_t( 6 ), std::string_view{ "bar" } } && !split.next(), "split C whitespace" );
		const std::string_view utf8 = "\xe7\x8a\xb6\xe6\x80\x81  caf\xc3\xa9\tok";
		auto words                  = ws.fields_str( utf8 );
		check( words.next() == std::pair{ size_t( 0 ), utf8.substr( 0, 6 ) }, "UTF-8 fields preserve multibyte text" );
		auto clone = words;
		check( words.next() == std::pair{ size_t( 8 ), utf8.substr( 8, 5 ) }, "UTF-8 field byte offset" );
		check( clone.next() == std::pair{ size_t( 8 ), utf8.substr( 8, 5 ) }, "copied fields retain state" );
		check( words.next() == std::pair{ size_t( 14 ), utf8.substr( 14 ) } && !words.next() && !words.next(), "fields stay exhausted" );

		std::string many;
		for ( size_t i = 0; i < 9; ++i )
			many += "  alpha beta  gamma ";
		auto fields = ws.fields( many );
		fields.next();
		auto copied      = fields;
		size_t remaining = 0;
		while ( const auto item = fields.next() ) {
			check( copied.next() == item, "fields copy resumes through block transitions" );
			++remaining;
		}
		check( remaining == 26 && !fields.next() && !copied.next(), "fields copy has same exhausted state" );
		auto checked_fields = ws.fields_str( "a b" );
		check( checked_fields.next() == std::pair{ size_t( 0 ), std::string_view{ "a" } } && checked_fields.next() == std::pair{ size_t( 2 ), std::string_view{ "b" } } && !checked_fields.next() && !checked_fields.next(),
			   "checked fields stay exhausted" );

		constexpr unit_set non_ascii{ "\xa0" };
		try {
			( void ) non_ascii.trim_str( "x" );
			check( false, "UTF-8 trim rejects non-ASCII sets" );
		} catch ( const std::invalid_argument& e ) {
			check( std::string_view{ e.what() }.find( "ASCII-only" ) != npos, "UTF-8 trim error explains ASCII restriction" );
		}
		try {
			( void ) non_ascii.fields_str( "x" );
			check( false, "UTF-8 fields reject non-ASCII sets" );
		} catch ( const std::invalid_argument& e ) {
			check( std::string_view{ e.what() }.find( "ASCII-only" ) != npos, "UTF-8 fields error explains ASCII restriction" );
		}

		rng text_random{ 0x2545f4914f6cdd1d };
		constexpr std::string_view chars[]{
			" ", "\t", "\n", "\v", "\r", "a", "Z", "-", "\xc3\xa9", "\xe7\x8a\xb6", "\xf0\x9f\xa6\x80", "\xe3\x80\x80", "\xc2\x85", "\xc2\xa0",
		};
		for ( const std::string_view members : { std::string_view{ "\t\n\v\f\r " }, std::string_view{ "-a" }, std::string_view{} } ) {
			const unit_set ascii{ members };
			std::string text;
			for ( size_t len = 0; len <= 120; ++len ) {
				for ( size_t trial = 0; trial < 4; ++trial ) {
					text.clear();
					for ( size_t i = 0; i < len; ++i )
						text += chars[ text_random.step() % std::size( chars ) ];
					const std::string_view view{ text };
					const size_t head = view.find_first_not_of( members );
					const size_t tail = view.find_last_not_of( members );
					check( ascii.trim_str( view ) == ( head == npos ? std::string_view{} : view.substr( head, tail + 1 - head ) ), "UTF-8 trim agrees with scalar ASCII split" );
					auto runs = ascii.fields_str( view );
					for ( size_t start = head; start != npos; ) {
						const size_t end = view.find_first_of( members, start );
						check( runs.next() == std::pair{ start, view.substr( start, end == npos ? npos : end - start ) }, "UTF-8 field agrees with scalar ASCII split" );
						start = end == npos ? npos : view.find_first_not_of( members, end );
					}
					check( !runs.next(), "UTF-8 scalar split exhausts all fields" );
				}
			}
		}
	}

	using line_span = std::tuple<size_t, size_t, size_t>;

	std::vector<line_span> reference( const std::vector<uint32_t>& values, bool utf8, line_ends mode ) {
		std::vector<line_span> out;
		const bool unicode = mode == line_ends::unicode;
		size_t i = 0, start = 0;
		while ( i < values.size() ) {
			const auto next  = [ & ]( size_t k ) { return i + k < values.size() ? values[ i + k ] : 0; };
			const uint32_t v = values[ i ];
			size_t len       = 0;
			if ( v == 0x0d && next( 1 ) == 0x0a )
				len = 2;
			else if ( v == 0x0a || ( v == 0x0d && mode != line_ends::lf ) )
				len = 1;
			else if ( unicode ) {
				if ( v == 0x0b || v == 0x0c || ( v >= 0x1c && v <= 0x1e ) )
					len = 1;
				else if ( !utf8 && ( v == 0x85 || v == 0x2028 || v == 0x2029 ) )
					len = 1;
				else if ( utf8 && v == 0xc2 && next( 1 ) == 0x85 )
					len = 2;
				else if ( utf8 && v == 0xe2 && next( 1 ) == 0x80 && ( next( 2 ) == 0xa8 || next( 2 ) == 0xa9 ) )
					len = 3;
			}
			if ( len == 0 )
				++i;
			else {
				out.emplace_back( start, i, i + len );
				i += len;
				start = i;
			}
		}
		if ( start < i )
			out.emplace_back( start, i, i );
		return out;
	}

	template<typename C, bool Foreign = false>
	void check_lines( std::basic_string_view<C> v, const std::vector<uint32_t>& values ) {
		using enc = xstd::codepoint_cvt<C, Foreign>;
		for ( const auto mode : modes ) {
			const auto expected = reference( values, sizeof( C ) == 1, mode );
			auto range          = xstd::utf_lines<enc>( v, mode );
			size_t i            = 0;
			for ( const auto& line : range ) {
				if ( i < expected.size() ) {
					const auto [ s, t, e ] = expected[ i ];
					check(
						line.at() == s && line.text() == v.substr( s, t - s ) && line.end() == v.substr( t, e - t ) && line.with_end() == v.substr( s, e - s ) && line.with_end().data() == v.data() + s && line.unterminated() == ( t == e ),
						"line slices, offset and terminator state" );
				}
				++i;
			}
			check( i == expected.size() && range.count() == expected.size(), "line iteration and count" );
			for ( size_t skip : { size_t( 1 ), expected.size() / 2, expected.empty() ? 0 : expected.size() - 1 } ) {
				auto rest = range;
				for ( size_t j = 0; j < skip; ++j )
					rest.next();
				const size_t s = skip < expected.size() ? std::get<0>( expected[ skip ] ) : v.size();
				check( rest.count() == expected.size() - ( std::min ) ( skip, expected.size() ), "line count resumes mid-block" );
				check( rest.size_hint() == std::pair<size_t, std::optional<size_t>>{ size_t( s != v.size() ), v.size() - s }, "line size hint resumes at next unit" );
			}
		}
	}

	template<typename C>
	void check_raw_wide_lines( const std::vector<uint32_t>& values ) {
		const auto raw = encode<C>( values );
		check_lines<C>( raw, values );
		std::vector<uint32_t> swapped( values.size() );
		std::transform( values.begin(), values.end(), swapped.begin(), swap_unit<C> );
		check_lines<C, true>( raw, swapped );
	}

	template<typename C>
	std::u32string decode( std::basic_string_view<C> v ) {
		std::u32string result;
		while ( !v.empty() )
			result.push_back( char32_t( xstd::codepoint_cvt<C>::decode( v ) ) );
		return result;
	}

	template<typename C>
	std::vector<std::pair<std::u32string, std::u32string>> collect_lines( const std::basic_string<C>& input, line_ends mode ) {
		std::vector<std::pair<std::u32string, std::u32string>> out;
		for ( const auto& line : xstd::utf_lines( input, mode ) )
			out.emplace_back( decode( line.text() ), decode( line.end() ) );
		return out;
	}

	void test_lines() {
		rng random{ 0x9e3779b97f4a7c15 };
		constexpr std::array<uint32_t, 18> bytes{ 0x0a, 0x0d, 0x0b, 0x0c, 0x1c, 0x1e, 0x1f, 0x09, 0xc2, 0x85, 0xe2, 0x80, 0xa8, 0xa9, 0xa6, 0xc5, 'a', 0 };
		constexpr std::array<uint32_t, 13> wide{ 0x0a, 0x0d, 0x0b, 0x1d, 0x85, 0x2028, 0x2029, 0x202a, 0x0a00, 0x0d00, 0xd800, 'a', 0 };
		for ( size_t k = 0; k < 4000; ++k ) {
			const size_t len = random.step() % 300;
			std::vector<uint32_t> values( len );
			for ( auto& v : values )
				v = bytes[ random.step() % bytes.size() ];
			check_lines<char>( encode<char>( values ), values );
			for ( auto& v : values )
				v = wide[ random.step() % wide.size() ];
			check_raw_wide_lines<char16_t>( values );
			for ( auto& v : values )
				v = wide[ random.step() % wide.size() ];
			check_raw_wide_lines<char32_t>( values );
		}

		// Straddle SIMD pieces, blocks and the reread origin of a partial tail.
		const std::initializer_list<std::initializer_list<uint32_t>> separators{
			{ 0x0d, 0x0a },
			{ 0xc2, 0x85 },
			{ 0xe2, 0x80, 0xa8 },
			{ 0xe2, 0x80, 0xa9 },
		};
		for ( size_t at : { 14, 15, 16, 62, 63, 64, 65, 126, 127 } ) {
			for ( const auto& sep : separators ) {
				std::vector<uint32_t> values( at, 'a' );
				values.insert( values.end(), sep.begin(), sep.end() );
				check_lines<char>( encode<char>( values ), values );
				values.resize( values.size() + 61, 'b' );
				check_lines<char>( encode<char>( values ), values );
			}
			std::vector<uint32_t> wide_separators( at, 'a' );
			wide_separators.insert( wide_separators.end(), { 0x0d, 0x0a, 0x85, 0x2028, 0x2029 } );
			wide_separators.resize( wide_separators.size() + 61, 'b' );
			check_lines<char16_t, true>( encode<char16_t, true>( wide_separators ), wide_separators );
			check_lines<char32_t, true>( encode<char32_t, true>( wide_separators ), wide_separators );
		}
		const size_t n = 64 * 256 + 1;
		check( xstd::utf_lines( std::string( n, '\n' ), line_ends::lf ).count() == n, "LF count widens after 255 blocks" );
		std::string crlf( n, '\r' );
		for ( size_t i = 64; i < n; i += 64 )
			crlf[ i ] = '\n';
		check( xstd::utf_lines( crlf, line_ends::universal ).count() == n - 256, "CRLF lookahead across summed-lane batches" );

		rng text_random{ 0x2545f4914f6cdd1d };
		constexpr std::u32string_view alphabet = U"aZ \n\r\v\f\x1c\x1e\u0085\u00a8\u0145\u2026\u2028\u2029\u20a8\u4e2d\U0001f980";
		for ( size_t k = 0; k < 3000; ++k ) {
			std::string s8;
			std::u16string s16;
			std::u32string s32;
			for ( size_t len = text_random.step() % 160; len != 0; --len ) {
				const auto cp = alphabet[ text_random.step() % alphabet.size() ];
				char b8[ 4 ], *p8       = b8;
				char16_t b16[ 2 ], *p16 = b16;
				xstd::codepoint_cvt<char>::encode( cp, p8 );
				xstd::codepoint_cvt<char16_t>::encode( cp, p16 );
				s8.append( b8, p8 );
				s16.append( b16, p16 );
				s32.push_back( cp );
			}
			for ( const auto mode : modes ) {
				const auto expected = collect_lines( s8, mode );
				check( collect_lines( s16, mode ) == expected && collect_lines( s32, mode ) == expected, "line splits agree across valid text encodings" );
			}

			auto lf = xstd::utf_lines( s8, line_ends::lf );
			const std::string_view text{ s8 };
			for ( size_t at = 0; at < text.size(); ) {
				const size_t nl  = text.find( '\n', at );
				const size_t end = nl != npos && nl > at && text[ nl - 1 ] == '\r' ? nl - 1 : nl;
				const auto line  = lf.next();
				check( line && line->text() == text.substr( at, end == npos ? npos : end - at ), "LF matches scalar CRLF-aware split" );
				if ( nl == npos )
					break;
				at = nl + 1;
			}
			check( !lf.next(), "LF scalar split exhausts all lines" );
		}

		for ( const auto mode : modes ) {
			check( xstd::utf_lines( "", mode ).count() == 0, "empty input has no line" );
			auto one         = xstd::utf_lines( "\n", mode );
			const auto empty = one.next();
			check( empty && empty->text().empty() && empty->end() == "\n" && !empty->unterminated() && !one.next(), "trailing terminator starts no line" );
			auto two = xstd::utf_lines( "a\nb", mode );
			two.next();
			const auto tail = two.next();
			check( tail && tail->text() == "b" && tail->end().empty() && tail->at() == 2 && tail->unterminated() && !two.next(), "final unterminated line" );
		}
	}
}

int main() {
	test_sets();
	test_lines();
	return failures != 0;
}
