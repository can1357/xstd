#include <xstd/text.hpp>
#include <xstd/utf.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {
	using namespace xstd;
	using namespace std::literals;

	size_t failures = 0;

	void check( bool cond, const char* what ) {
		if ( !cond ) {
			fprintf( stderr, "FAIL %s\n", what );
			++failures;
		}
	}

	template<typename Enc>
	using cvt = utf_encoding<Enc>;
	template<typename Enc>
	using unit = typename cvt<Enc>::unit_type;
	template<typename Enc>
	using view = std::basic_string_view<unit<Enc>>;
	template<typename Enc>
	using string = std::basic_string<unit<Enc>>;

	uint32_t fold( uint32_t cp, int mode ) {
		uint32_t base = mode == 1 ? 'A' : 'a';
		return mode && cp >= base && cp <= base + 25 ? cp ^ 0x20 : cp;
	}

	template<typename E>
	void scalar_append( string<E>& out, uint32_t cp ) {
		unit<E> buf[ cvt<E>::max_out ];
		auto end = buf;
		cvt<E>::encode( cp, end );
		out.append( buf, end );
	}

	// Walk the codec once, recording the input and output lengths at each codepoint boundary.
	// Same-encoding conversion preserves raw runs (not a decode/encode round trip).
	//
	template<typename T>
	struct scalar_result {
		string<T> output;
		std::vector<std::pair<size_t, size_t>> stops{ { 0, 0 } };
	};

	template<typename F, typename T>
	constexpr bool same_encoding = std::is_same_v<typename cvt<F>::encoding, typename cvt<T>::encoding>;

	template<typename F, typename T>
	scalar_result<T> scalar_transcode( view<F> input, int mode ) {
		scalar_result<T> result;
		result.stops.reserve( input.size() + 1 );
		result.output.reserve( input.size() );
		for ( auto rest = input; !rest.empty(); ) {
			auto run        = rest;
			uint32_t cp     = cvt<F>::decode( rest );
			run             = run.substr( 0, run.size() - rest.size() );
			uint32_t folded = fold( cp, mode );
			if constexpr ( same_encoding<F, T> ) {
				if ( folded != cp && run.size() == 1 ) {
					scalar_append<T>( result.output, folded );
				} else {
					for ( auto c : run )
						result.output.push_back( unit<T>( c ) );
				}
			} else {
				scalar_append<T>( result.output, folded );
			}
			result.stops.emplace_back( input.size() - rest.size(), result.output.size() );
		}
		return result;
	}

	template<typename F, typename T>
	int scalar_compare( view<F> a, view<T> b, bool caseless ) {
		while ( !a.empty() && !b.empty() ) {
			uint32_t x = fold( cvt<F>::decode( a ), caseless );
			uint32_t y = fold( cvt<T>::decode( b ), caseless );
			if ( x != y )
				return x < y ? -1 : 1;
		}
		return int( !a.empty() ) - int( !b.empty() );
	}

	template<typename F, typename T>
	void expect_compare( view<F> a, view<T> b ) {
		int order  = scalar_compare<F, T>( a, b, false );
		int iorder = scalar_compare<F, T>( a, b, true );
		auto sign  = []( int x ) { return int( x > 0 ) - int( x < 0 ); };
		check( sign( utf_compare<F, T>( a, b ) ) == order, "compare vs scalar" );
		check( sign( utf_icompare<F, T>( a, b ) ) == iorder, "icompare vs scalar" );
		check( utf_cmpeq<F, T>( a, b ) == ( order == 0 ), "cmpeq vs scalar" );
		check( utf_icmpeq<F, T>( a, b ) == ( iorder == 0 ), "icmpeq vs scalar" );
	}

	std::pair<size_t, size_t> boundary( const std::vector<std::pair<size_t, size_t>>& stops, size_t n ) {
		return *std::prev( std::upper_bound( stops.begin(), stops.end(), n, []( size_t n, auto stop ) { return n < stop.second; } ) );
	}

	template<typename F, typename T>
	void expect_every_offset( view<F> src ) {
		auto want = scalar_transcode<F, T>( src, 0 );
		check( utf_length<T, F>( src ) == want.output.size(), "length vs scalar at offset boundaries" );
		for ( size_t n = 0; n <= want.output.size() + 1; ++n )
			check( utf_offset<T, F>( src, n ) == boundary( want.stops, n ).first, "every offset vs scalar" );
	}

	template<typename F, typename T, int Mode>
	void expect_into( view<F> src, const scalar_result<T>& want, size_t capacity ) {
		constexpr auto sentinel = unit<T>( '!' );
		string<T> buf( capacity + 2, sentinel );
		auto [ read, written ]           = utf_convert<T, F, false, Mode == 2, Mode == 1>( src, std::span{ buf }.subspan( 1, capacity ) );
		auto [ want_read, want_written ] = boundary( want.stops, capacity );
		if constexpr ( same_encoding<F, T> && Mode == 0 )
			want_read = want_written = std::min( src.size(), capacity );
		bool correct = read == want_read && written == want_written && view<T>{ buf }.substr( 1, written ) == view<T>{ want.output }.substr( 0, want_written );
		if ( !correct )
			fprintf( stderr, "  %zu -> %zu bytes/unit, swapped %d -> %d, input %zu, cap %zu, case %d, read/written %zu/%zu != %zu/%zu\n", sizeof( unit<F> ), sizeof( unit<T> ), int( cvt<F>::encoding::FOREIGN ),
					 int( cvt<T>::encoding::FOREIGN ), src.size(), capacity, Mode, read, written, want_read, want_written );
		check( correct, "bounded transcode vs scalar" );
		check( buf.front() == sentinel && buf.back() == sentinel, "bounded transcode did not cross the span" );
	}

	template<typename F, typename T, int Mode>
	void differential_case( view<F> src, size_t sample ) {
		auto want = scalar_transcode<F, T>( src, Mode );
		size_t n  = want.output.size();
		expect_into<F, T, Mode>( src, want, n );
		expect_into<F, T, Mode>( src, want, sample % ( n + 1 ) );
		if constexpr ( Mode == 0 ) {
			check( utf_convert<T, F>( src ) == want.output, "owning transcode vs scalar" );
			check( utf_length<T, F>( src ) == n, "length vs scalar" );
			for ( size_t at : { size_t( 0 ), size_t( 1 ), size_t( 15 ), size_t( 16 ), size_t( 63 ), size_t( 64 ), size_t( 127 ), size_t( 128 ), n / 2, n - ( n != 0 ), n, n + 1, sample % ( n + 1 ) } )
				check( utf_offset<T, F>( src, at ) == boundary( want.stops, at ).first, "offset vs scalar" );
		}
		expect_compare<F, T>( src, want.output );
		// An extra NUL changes the ordering if all previous decoded codepoints match.
		//
		want.output.push_back( unit<T>( 0 ) );
		expect_compare<F, T>( src, want.output );
	}

	template<typename E>
	unit<E> wire( unit<E> c ) {
		if constexpr ( cvt<E>::encoding::FOREIGN )
			return ::bswap( c );
		else
			return c;
	}

	template<typename E>
	string<E> random_text( size_t length, bool malformed, std::mt19937_64& random ) {
		string<E> src;
		src.reserve( length );
		constexpr uint32_t edges[] = { 'A', 'a', 0, 0x7f, 0x80, 0x7ff, 0x800, 0x416, 0x65e5, 0xffff, 0x10000, 0x12000, 0x1f600, 0x10ffff };
		size_t style               = length % 6;
		while ( src.size() < length ) {
			uint64_t sample = random();
			if ( malformed && sample % 13 == 0 ) {
				src.push_back( wire<E>( unit<E>( sample >> 16 ) ) );
				continue;
			}
			uint32_t cp;
			switch ( style ) {
				case 0: cp = ' ' + sample % 95; break;
				case 1: cp = sample % 24 ? 'A' + sample % 58 : edges[ ( sample >> 9 ) % std::size( edges ) ]; break;
				case 2: cp = 0x80 + sample % ( 0x800 - 0x80 ); break;
				case 3: cp = 0x3000 + sample % 0x9000; break;
				case 4: cp = sample % 3 ? 0x10000 + sample % 0x100000 : edges[ ( sample >> 9 ) % std::size( edges ) ]; break;
				default: cp = edges[ sample % std::size( edges ) ]; break;
			}
			if ( cvt<E>::length( cp ) > length - src.size() )
				cp = 'a' + sample % 26;
			scalar_append<E>( src, cp );
		}
		if ( malformed && !src.empty() ) {
			if constexpr ( sizeof( unit<E> ) == 1 )
				src.back() = unit<E>( 0xff );
			else if constexpr ( sizeof( unit<E> ) == 2 )
				src.back() = wire<E>( unit<E>( 0xd800 ) );
			else
				src.back() = wire<E>( unit<E>( 0x110000 ) );
		}
		return src;
	}

	template<typename F, typename... To>
	void differential_from( size_t length, bool malformed, std::mt19937_64& random, std::tuple<To...> ) {
		auto src      = random_text<F>( length, malformed, random );
		size_t sample = random();
		( differential_case<F, To, 0>( src, sample ), ... );
		( differential_case<F, To, 1>( src, sample ), ... );
		( differential_case<F, To, 2>( src, sample ), ... );
	}

	void differential() {
		using encodings = std::tuple<char, char16_t, char32_t, codepoint_cvt<char16_t, true>, codepoint_cvt<char32_t, true>>;
		std::mt19937_64 random{ 0x2545f4914f6cdd1d };
		auto run = [ & ]<typename... Enc>( size_t length, bool malformed, std::tuple<Enc...> e ) { ( differential_from<Enc>( length, malformed, random, e ), ... ); };
		for ( size_t len = 0; len <= 300; ++len ) {
			run( len, false, encodings{} );
			run( len, true, encodings{} );
		}
		for ( size_t len : { 1023, 1024, 1025, 4095, 4096, 4097, 8191 } ) {
			run( len, false, encodings{} );
			run( len, true, encodings{} );
		}
	}

	template<typename C>
	std::basic_string<C> swapped( std::basic_string_view<C> data ) {
		std::basic_string<C> out{ data };
		for ( auto& c : out )
			c = ::bswap( c );
		return out;
	}

	struct corpus_row {
		std::string_view u8;
		std::u16string_view u16;
		std::u32string_view u32;
	};

	// Machine-independent expectations from the compiler's Unicode literals.
	//
#define UTF_ROW( s ) { s##sv, u##s##sv, U##s##sv }
	constexpr corpus_row corpus[] = {
		UTF_ROW( "" ),
		UTF_ROW( "a" ),
		UTF_ROW( "Z9" ),
		UTF_ROW( "hello" ),
		UTF_ROW( "exactly8char" ),
		UTF_ROW( "The quick brown fox jumps over the lazy dog 0123456789" ),
		UTF_ROW( "pure ascii that is quite a bit longer than one simd register width" ),
		UTF_ROW( "naïve café résumé" ),
		UTF_ROW( "Ünïcödé mixed with ASCII runs that are long enough to vectorize nicely" ),
		UTF_ROW( "ελληνικά και ASCII" ),
		UTF_ROW( "日本語のテキスト" ),
		UTF_ROW( "mixed 日本語 with ascii and 𝕸𝖆𝖙𝖍 and more ascii tail to vectorize" ),
		UTF_ROW( "𐤀𐤁𐤂 phoenician" ),
		UTF_ROW( "𒀀𒀁 cuneiform" ),
		UTF_ROW( "edge\U0010FFFF\0\x7f\u0080\u07ff\u0800\uffff\U00010000" ),
		UTF_ROW( "ASCII HEAD then tail: 😀😁😂" ),
		UTF_ROW( "ЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖЖ" ),
		UTF_ROW( "日日日日日日日日日日日日日日日日日日" ),
		UTF_ROW( "😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀" ),
	};
#undef UTF_ROW

	void corpus_cases() {
		std::string long_text;
		for ( auto row : corpus ) {
			auto [ s, u16, u32 ] = row;
			long_text += s;
			check( utf_convert<char16_t>( s ) == u16, "corpus 8->16" );
			check( utf_convert<char32_t>( s ) == u32, "corpus 8->32" );
			check( utf_convert<char>( u16 ) == s, "corpus 16->8" );
			check( utf_convert<char32_t>( u16 ) == u32, "corpus 16->32" );
			check( utf_convert<char>( u32 ) == s, "corpus 32->8" );
			check( utf_convert<char16_t>( u32 ) == u16, "corpus 32->16" );
			check( utf_convert<char>( s ) == s, "corpus 8->8" );
			check( utf_convert<wchar_t>( utf_convert<wchar_t>( u16 ) ) == utf_convert<wchar_t>( u32 ), "native wchar_t code-unit width" );

			auto be16 = swapped( u16 );
			auto be32 = swapped( u32 );
			check( utf_convert<char, utf16be_t>( be16 ) == s, "corpus BE16->8" );
			check( utf_convert<char>( be16, foreign_endianness_t{} ) == s, "legacy foreign tag" );
			check( utf_convert<utf16be_t>( s ) == be16, "corpus 8->BE16" );
			check( utf_convert<char, utf32be_t>( be32 ) == s, "corpus BE32->8" );
			check( utf_convert<utf32be_t, utf16be_t>( be16 ) == be32, "corpus BE16->BE32" );
			check( utf_length<char16_t>( s ) == u16.size(), "corpus length 8->16" );
			check( utf_length<char32_t>( s ) == u32.size(), "corpus length 8->32" );
			check( utf_length<char>( u32 ) == s.size(), "corpus length 32->8" );
			check( utf_length<char16_t>( u16 ) == u16.size(), "corpus length 16->16" );

			auto want_lower = scalar_transcode<char, char>( s, 1 ).output;
			auto want_upper = scalar_transcode<char, char16_t>( s, 2 ).output;
			check( to_lower( s ) == want_lower, "to_lower folds ASCII only" );
			check( to_upper<char16_t>( s ) == want_upper, "to_upper across widths folds ASCII only" );
			expect_every_offset<char, char32_t>( s );
			expect_every_offset<char, char16_t>( s );

			for ( auto other : corpus ) {
				auto other_be16 = swapped( other.u16 );
				auto other_be32 = swapped( other.u32 );
				expect_compare<char, char>( s, other.u8 );
				expect_compare<char, char16_t>( s, other.u16 );
				expect_compare<char16_t, char32_t>( u16, other.u32 );
				expect_compare<char32_t, char>( u32, other.u8 );
				expect_compare<utf16be_t, char>( be16, other.u8 );
				expect_compare<utf16be_t, utf32be_t>( be16, other_be32 );
				expect_compare<utf16be_t, utf16be_t>( be16, other_be16 );
			}
		}
		const size_t corpus_len = long_text.size();
		long_text.reserve( 3 * corpus_len );
		long_text.append( long_text.data(), corpus_len );
		long_text.append( long_text.data(), corpus_len );
		expect_every_offset<char, char32_t>( long_text );
		expect_every_offset<char, char16_t>( long_text );
	}

	template<typename C>
	bool scalar_roundtrip( char32_t cp ) {
		C expected[ cvt<C>::max_out ], actual[ cvt<C>::max_out ];
		auto* end = expected;
		cvt<C>::encode( cp, end );
		const size_t n         = size_t( end - expected );
		auto [ read, written ] = utf_convert<C>( std::u32string_view{ &cp, 1 }, std::span{ actual } );
		if ( read != 1 || written != n || !std::equal( expected, end, actual ) )
			return false;

		char32_t decoded;
		auto result = utf_convert<char32_t>( std::basic_string_view<C>{ expected, n }, std::span{ &decoded, 1 } );
		return result.read == n && result.written == 1 && decoded == cp;
	}

	void transcode_all_scalars() {
		for ( char32_t cp = 0; cp <= 0x10ffff; ++cp ) {
			if ( cp >= 0xd800 && cp <= 0xdfff )
				continue;
			if ( !scalar_roundtrip<char>( cp ) || !scalar_roundtrip<char16_t>( cp ) ) {
				fprintf( stderr, "FAIL scalar transcoding at U+%04X\n", unsigned( cp ) );
				++failures;
				return;
			}
		}
	}

	void conversion_edges() {
		check( utf_convert<char16_t>( U"\U00012000" ) == u"\xd808\xdc00"sv, "UTF-16 low surrogate masks off bit 13" );
		auto tail8  = "\x9e"sv;
		auto tail16 = std::u16string( 1, char16_t( 0xd800 ) );
		expect_into<char, char, 1>( tail8, { std::string{ tail8 }, { { 0, 0 }, { 1, 1 } } }, 1 );
		check( to_lower( tail8 ) == tail8 && to_upper( tail16 ) == tail16, "identical case conversion preserves truncated tails" );
		check( utf_compare( tail8, "\n"sv ) < 0 && !utf_cmpeq( tail8, "\n"sv ), "truncated UTF-8 tail decodes to zero" );

		auto src  = "ab😀cd𒀀"sv;
		auto want = scalar_transcode<char, char16_t>( src, 0 );
		for ( size_t cap = 0; cap <= want.output.size(); ++cap )
			expect_into<char, char16_t, 0>( src, want, cap );
		expect_into<char, char, 0>( src, scalar_transcode<char, char>( src, 0 ), 4 );
		expect_into<char, char, 1>( src, scalar_transcode<char, char>( src, 1 ), 4 );

		auto bad = std::u16string{ char16_t( 0xd801 ), char16_t( 0x0101 ) };
		check( utf_convert<utf16be_t>( bad ).size() == 1, "malformed UTF-16 shrinks across byte orders" );
		check( utf_length<utf16be_t>( bad ) == 1 && utf_length<char16_t>( bad ) == 2, "malformed UTF-16 length differs across byte orders" );
		check( utf_length<utf32be_t>( std::u32string{ char32_t( 0xd801 ), char32_t( 0x0101 ) } ) == 2, "UTF-32 always preserves unit count across byte orders" );

		std::string repeated;
		std::u16string repeated16;
		for ( int i = 0; i != 16; ++i ) {
			repeated += "aЖ日";
			repeated16 += u"aЖ日";
		}
		check( utf_convert<char>( repeated16 ) == repeated, "UTF-16 mixed block spans both mask halves" );
		check( utf_convert<char>( U"aaaaaaaa😀bcdefghzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz" ) == "aaaaaaaa😀bcdefghzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz", "UTF-32 ASCII to astral transition" );

		std::u32string wide( 64, char32_t( 0xffffffffu ) );
		std::string narrow;
		for ( size_t i = 0; i != wide.size(); ++i )
			narrow += "\xf7\xbf\xbf\xbf";
		check( utf_convert<char>( wide ) == narrow, "out-of-range UTF-32 encoded with payload masked" );
		wide.assign( 32, char32_t( 0x110000 ) );
		wide[ 7 ]  = U'A';
		wide[ 19 ] = U'😀';
		check( utf_convert<char>( wide ) == scalar_transcode<char32_t, char>( wide, 0 ).output, "mixed valid and out-of-range UTF-32" );

		constexpr char16_t picks[] = { 0x41, 0xe9, 0x416, 0x65e5, 0xffff, 0xd83d, 0xde00, 0xd800, 0xdfff };
		uint64_t seed              = 0x2545f4914f6cdd1dull;
		auto random                = [ & ] {
			seed ^= seed << 13;
			seed ^= seed >> 7;
			seed ^= seed << 17;
			return seed;
		};
		for ( size_t round = 0; round != 2000; ++round ) {
			std::u16string s;
			size_t n = 16 + random() % 80;
			while ( s.size() < n ) {
				char16_t u = picks[ random() % std::size( picks ) ];
				if ( round % 4 != 0 && ( u == 0xd83d || u == 0xde00 ) ) {
					s.push_back( char16_t( 0xd83d ) );
					u = char16_t( 0xde00 + random() % 0x100 );
				} else if ( round % 4 != 0 && ( u == 0xd800 || u == 0xdfff ) ) {
					u = u' ';
				}
				s.push_back( u );
			}
			check( utf_convert<char>( s ) == scalar_transcode<char16_t, char>( s, 0 ).output, "UTF-16 surrogate windows vs scalar" );
		}
	}

	std::string repeat( std::string_view s, size_t n ) {
		std::string out;
		out.reserve( s.size() * n );
		while ( n-- )
			out += s;
		return out;
	}

	void utf8_blocks_and_offsets() {
		std::string_view mostly_ascii = "Café patrons enjoy a naïve résumé of 42 items — mostly plain text. ";
		std::string_view lead         = "\xd8\0\x01\0[\0\0\0\0\0\x15\x01\x01\0/"sv;
		std::string blocks[]          = {
			"a" + repeat( "\xc0\x80", 31 ) + " ",
			"a" + repeat( "\xe0\x80\x80", 21 ),
			"\x7f" + repeat( "\xe0\x80\x80", 21 ),
			"a" + repeat( "\xed\xa0\x80", 21 ),
			repeat( mostly_ascii, 4 ),
			"\xd8\xb5" + std::string( 61, 'a' ) + "\xe0\x80\x80",
			repeat( "a\x80\x80", 16 ) + std::string( 16, ' ' ),
			std::string{ lead } + std::string( 7, char( 0xa1 ) ) + std::string( 45, '7' ),
		};
		for ( auto& input : blocks ) {
			check( utf_convert<char16_t>( input ) == scalar_transcode<char, char16_t>( input, 0 ).output, "UTF-8 mixed block 8->16" );
			check( utf_convert<char32_t>( input ) == scalar_transcode<char, char32_t>( input, 0 ).output, "UTF-8 mixed block 8->32" );
		}

		constexpr std::string_view valid[]     = { "x", "The quick brown fox jumps over the lazy dog, ", "é", "Ж", "日", "\uffff", "😀", "\U0010ffff" };
		constexpr std::string_view malformed[] = { "\x80", "\xbf\xbf", "\xc3", "\xe6\x97", "\xf0\x9f\x98", "\xf8", "\xff\x80", "\xf0\x80\x80\x80", "\xf4\x90\x80\x80", "\xc0\x80" };
		uint64_t state                         = 0x9e3779b97f4a7c15ull;
		for ( size_t round = 0; round != 600; ++round ) {
			std::string src;
			while ( src.size() < round % 300 ) {
				state       = state * 6364136223846793005ull + 1442695040888963407ull;
				size_t pick = state >> 33;
				src += round % 3 != 0 && pick % 16 == 0 ? malformed[ pick / 16 % std::size( malformed ) ] : valid[ pick % std::size( valid ) ];
			}
			expect_every_offset<char, char32_t>( src );
			expect_every_offset<char, char16_t>( src );
			expect_every_offset<char, utf16be_t>( src );
			expect_every_offset<char, char>( src );

			// The same malformed soup viewed as wider units exercises both the scalar codec
			// and the ASCII runs independently of the UTF-8 block classifier.
			//
			std::u16string units16;
			for ( size_t i = 0; i < src.size(); i += 2 ) {
				uint8_t lo = uint8_t( src[ i ] );
				uint8_t hi = i + 1 < src.size() ? uint8_t( src[ i + 1 ] ) : uint8_t( 0xd8 );
				units16.push_back( char16_t( ( uint16_t( hi ) << 8 ) | lo ) );
			}
			expect_every_offset<char16_t, char>( units16 );
			expect_every_offset<char16_t, char32_t>( units16 );
			expect_every_offset<char16_t, utf16be_t>( units16 );
			expect_every_offset<char16_t, char16_t>( units16 );
			expect_every_offset<utf16be_t, char>( units16 );

			auto units32 = scalar_transcode<char, char32_t>( src, 0 ).output;
			expect_every_offset<char32_t, char>( units32 );
			expect_every_offset<char32_t, char16_t>( units32 );
			expect_every_offset<char32_t, utf32be_t>( units32 );
		}
	}

	void comparison_edges() {
		std::string_view a = "The Quick BROWN Fox With A Long Enough ASCII Prefix 12345";
		std::string_view b = "the quick brown fox with a long enough ascii prefix 12345";
		check( utf_icompare( a, b ) == 0 && utf_compare( a, b ) != 0, "ASCII case pair with SIMD-length prefix" );
		check( utf_icmpeq( a, u"the quick brown fox with a long enough ascii prefix 12345" ), "UTF-8/16 ASCII case pair" );
		check( utf_compare( "abc\0"sv, "abc"sv ) > 0 && utf_compare( "abc"sv, "abc\0"sv ) < 0 && !utf_cmpeq( "abc\0"sv, "abc"sv ), "trailing NUL is not equal to prefix" );
		check( utf_compare( u"\U00010000", u"\ue000" ) > 0, "UTF-16 compares by codepoint rather than first unit" );
		check( utf_compare( U"b", u8"a" ) > 0 && utf_compare( u8"a", U"b" ) < 0, "mixed-width ordering keeps operand order" );
		auto narrow_ascii   = "AAAAAAAAAAAAAAAA"sv;
		auto wide_non_ascii = u"AAAAAAA\u0141AAAAAAAA"sv;
		check( utf_compare( narrow_ascii, wide_non_ascii ) < 0 && !utf_cmpeq( narrow_ascii, wide_non_ascii ) && !utf_icmpeq( wide_non_ascii, narrow_ascii ), "mixed-width ASCII sweeps check both operands before narrowing" );

		auto pair             = u"\U00010000"sv;
		std::string_view cesu = "\xed\xa0\x80\xed\xb0\x80";
		check( !utf_cmpeq( cesu, pair ) && !utf_cmpeq( pair, cesu ), "CESU surrogate pair is not one supplementary codepoint" );
		check( utf_cmpeq( "\xf0\x90\x80\x80"sv, pair ), "genuine UTF-8 supplementary codepoint equals UTF-16 pair" );
		std::string long_cesu = "prefix that is long enough to vectorize ";
		long_cesu += cesu;
		check( !utf_cmpeq( long_cesu, u"prefix that is long enough to vectorize \U00010000" ), "CESU tails bypass chunked raw equality" );
		check( !utf_cmpeq( "\xf4\x90\x80\x80"sv, std::u16string( 2, char16_t( 0xdc00 ) ) ), "out-of-range UTF-8 differs from its permissive re-encoding" );
		check( !utf_cmpeq( "\xf0\x8d\xa0\x80\xf0\x8d\xb0\x80"sv, pair ), "overlong CESU differs from a supplementary codepoint" );
		check( !utf_cmpeq( "\xed\x60\x80\xed\x70\x80"sv, pair ), "masked UTF-8 surrogate codepoints differ from one UTF-16 pair" );
		check( utf_cmpeq( "\xc1\x81"sv, "A"sv ) && utf_icmpeq( "\xc1\x81"sv, "a"sv ), "raw UTF-8 mismatch still decodes for equality" );

		std::u16string upper( 1, char16_t( 0x4100 ) ), lower( 1, char16_t( 0x6100 ) );
		check( utf_icmpeq<utf16be_t, utf16be_t>( upper, lower ) && utf_icompare<utf16be_t, utf16be_t>( upper, lower ) == 0, "foreign ASCII case folds after decoding" );
		check( !utf_cmpeq<utf16be_t>( u"A", "A" ) && !utf_icmpeq<utf16be_t>( u"A", "a" ), "raw ASCII-looking foreign units must not fold" );

		std::string owned      = "naïve café 👋";
		std::u16string units16 = u"naïve café 👋";
		std::u32string units32 = U"naïve café 👋";
		check( utf_convert<char16_t>( std::string_view{ owned } ) == units16 && utf_convert<char32_t>( owned ) == units32, "owned and borrowed text conversion" );
		check( utf_convert<char>( owned ) == owned && utf_convert<char>( units16 ) == owned, "owned and borrowed text round trip" );
		std::string dest( utf_length<char>( units16 ), '\0' );
		auto res = utf_convert<char>( std::u16string_view{ units16 }, std::span{ dest } );
		check( res.read == units16.size() && res.written == owned.size() && dest == owned, "text conversion into preallocated output" );
		check( utf_cmpeq( owned, units16 ) && utf_cmpeq( units16, units32 ) && utf_cmpeq( owned, std::u32string_view{ units32 } ) && utf_cmpeq( units16, std::move( owned ) ), "owned and borrowed text equality" );
		check( utf_icmpeq( "naive cafe 👋", "NAIVE CAFE 👋" ) && utf_icmpeq( "naïve café 👋", units16 ), "owned and borrowed caseless equality" );
	}

	template<typename C>
	std::vector<uint8_t> bom_bytes( std::basic_string_view<C> text, bool big ) {
		std::vector<uint8_t> out{ 0xaa };  // Exercise conversion from an unaligned address.
		auto push = [ & ]( C c ) {
			for ( size_t i = 0; i != sizeof( C ); ++i ) {
				size_t at = big ? sizeof( C ) - i - 1 : i;
				out.push_back( uint8_t( uint32_t( c ) >> ( 8 * at ) ) );
			}
		};
		push( C( 0xfeff ) );
		for ( C c : text )
			push( c );
		out.push_back( 0xcc );  // A partial trailing unit is not text.
		return out;
	}

	void bom_cases() {
		auto s   = "BOM test ασδφ 𝔴𝔬𝔯𝔨s fine with long ascii tails everywhere"sv;
		auto u16 = u"BOM test ασδφ 𝔴𝔬𝔯𝔨s fine with long ascii tails everywhere"sv;
		auto u32 = U"BOM test ασδφ 𝔴𝔬𝔯𝔨s fine with long ascii tails everywhere"sv;
		std::vector<uint8_t> utf8_mark{ 0xef, 0xbb, 0xbf };
		utf8_mark.insert( utf8_mark.end(), s.begin(), s.end() );
		check( utf_detect_bom( utf8_mark ) == std::pair{ utf_bom::utf8, size_t( 3 ) }, "detect UTF-8 BOM" );
		check( utf_convert<char16_t>( utf8_mark ) == u16, "UTF-8 BOM is stripped" );
		for ( bool big : { false, true } ) {
			auto b16   = bom_bytes( u16, big );
			auto b32   = bom_bytes( u32, big );
			auto raw16 = std::span<const uint8_t>{ b16 }.subspan( 1 );
			auto raw32 = std::span<const uint8_t>{ b32 }.subspan( 1 );
			check( utf_detect_bom( raw16 ) == std::pair{ big ? utf_bom::utf16be : utf_bom::utf16le, size_t( 2 ) }, "detect UTF-16 BOM in either byte order" );
			check( utf_detect_bom( raw32 ) == std::pair{ big ? utf_bom::utf32be : utf_bom::utf32le, size_t( 4 ) }, "detect UTF-32 before overlapping UTF-16 BOM" );
			check( utf_convert<char>( raw16 ) == s && utf_convert<char>( raw32 ) == s, "decode unaligned UTF-16/32, dropping partial trailing units" );
			check( utf_convert<char16_t>( raw16 ) == u16 && utf_convert<char32_t>( raw16 ) == u32, "BOM conversion to wide encodings" );
			check( utf_convert<utf16be_t>( raw16 ) == swapped( u16 ), "BOM conversion accepts foreign output" );
		}
		std::span<const uint8_t> raw8{ reinterpret_cast<const uint8_t*>( s.data() ), s.size() };
		check( utf_detect_bom( raw8 ) == std::pair{ utf_bom::none, size_t( 0 ) } && utf_convert<char32_t>( raw8 ) == u32, "BOM-less text defaults to UTF-8" );
	}
}

static_assert( [] {
	constexpr uint8_t utf32le[] = { 0xff, 0xfe, 0, 0 };
	return xstd::utf_detect_bom( utf32le ) == std::pair{ xstd::utf_bom::utf32le, size_t( 4 ) };
}() );
static_assert( xstd::utf_length<char16_t>( "a😀b" ) == 4 );
static_assert( xstd::utf_offset<char16_t>( "a😀b", 2 ) == 1 );
static_assert( xstd::utf_offset<char32_t>( "a😀b", 2 ) == 5 );
static_assert( xstd::utf_cmpeq( u8"𒀀", u"𒀀" ) );
static_assert( xstd::utf_icmpeq<xstd::utf16be_t>( u"\u4100", U"a" ) );
static_assert( xstd::utf_compare( std::string_view{ "a\0", 2 }, "a" ) > 0 );
static_assert( [] {
	char16_t out[ 3 ]{};
	auto [ read, written ] = xstd::utf_convert<char16_t, char, false, true>( std::string_view{ "a😀b" }, std::span{ out } );
	return read == 5 && written == 3 && std::u16string_view{ out, 3 } == u"A😀";
}() );

int main() {
	corpus_cases();
	transcode_all_scalars();
	conversion_edges();
	utf8_blocks_and_offsets();
	comparison_edges();
	bom_cases();
	differential();
	if ( failures ) {
		fprintf( stderr, "%zu UTF check(s) failed\n", failures );
		return 1;
	}
	puts( "UTF transcode, compare, offset and BOM checks passed" );
	return 0;
}
