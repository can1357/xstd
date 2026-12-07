#include <xstd/terminal.hpp>
#include <xstd/utf.hpp>
#include <array>
#include <cstdio>
#include <initializer_list>
#include <tuple>
#include <vector>

namespace {
	using namespace xstd;
	using namespace std::literals;
	int failures = 0;

	void check( bool ok, const char* what ) {
		if ( !ok ) {
			++failures;
			std::fprintf( stderr, "FAIL %s\n", what );
		}
	}

	template<typename C>
	auto swapped( std::basic_string<C> str ) {
		for ( auto& c : str )
			c = bswap( c );
		return str;
	}

	uint64_t random( uint64_t& state, uint64_t add ) { return state = state * 6364136223846793005ull + add; }

	void truncation() {
		using row = std::tuple<std::string_view, size_t, std::string_view>;
		for ( auto [ input, budget, expected ] : std::initializer_list<row>{
				  { "hello", 3, "hel" },
				  { "ab👨‍👩‍👧", 3, "ab" },
				  { "ab👨‍👩‍👧", 4, "ab👨‍👩‍👧" },
				  { "a界", 2, "a" },
				  { "a界", 3, "a界" },
				  { "e\u0301x", 1, "e\u0301" },
				  { "x0\ufe0f\u20e3", 2, "x" },
				  { "a\r\nb", 1, "a\r\n" },
				  { "\u0300x", 0, "\u0300" },
				  { "xy", 0, "" },
				  { "ascii", 3, "asc" },
				  { "a界b", 2, "a" },
				  { "👨‍👩‍👧", 2, "👨‍👩‍👧" },
				  { "", 4, "" },
				  { "abc", 0, "" },
				  { "a界", 20, "a界" },
			  } ) {
			const auto [ prefix, cells ] = utf_truncate_measured( input, budget );
			check( prefix == expected && cells == utf_width( expected ), "measured truncation" );
			check( utf_truncate( input, budget ) == expected, "truncate" );
		}
		const auto exact = "exact 👨‍👩 fit"sv;
		const auto full  = utf_truncate( exact, utf_width( exact ) );
		check( full.data() == exact.data() && full.size() == exact.size(), "exact fit borrows input" );
		for ( auto length : { 15u, 16u, 17u, 63u, 64u, 65u } ) {
			const std::string plain( length, 'a' );
			for ( auto budget : { 15u, 16u, 17u, 63u, 64u, 65u } )
				check( utf_truncate( plain, budget ) == std::string_view( plain ).substr( 0, budget ), "truncation SIMD edges" );
		}
		const std::string digits( 64, '0' );
		const auto keycap = digits + "0\ufe0f\u20e3";
		check( utf_truncate( keycap, 64 ) == digits && utf_truncate( keycap, 66 ) == keycap, "SIMD tail widens keycap" );

		for ( auto input : { ""sv, "plain ASCII text"sv, "a界語z"sv, "e\u0301x 0\ufe0f\u20e3"sv, "👨‍👩‍👧 🇺🇸 각 क्‍ष"sv, "a\r\nb\t界"sv } ) {
			const auto u16 = utf_convert<char16_t>( input ), be16 = swapped( u16 );
			const auto u32 = utf_convert<char32_t>( input ), be32 = swapped( u32 );
			for ( size_t budget = 0; budget <= 20; ++budget ) {
				const auto expected = utf_truncate( input, budget );
				const auto want16   = utf_convert<char16_t>( expected );
				const auto want32   = utf_convert<char32_t>( expected );
				check( utf_truncate( u16, budget ) == want16 && utf_truncate<utf16be_t>( be16, budget ) == swapped( want16 ), "UTF-16 truncation parity" );
				check( utf_truncate( u32, budget ) == want32 && utf_truncate<utf32be_t>( be32, budget ) == swapped( want32 ), "UTF-32 truncation parity" );
			}
		}

		auto [ prefix, width ] = utf_truncate_measured( "ab界z", 2 );
		auto [ tail, dropped ] = utf_skip_columns( "ab界z", 2 );
		check( prefix == "ab" && width == 2 && tail == "界z" && dropped == 2, "truncate and skip meet at boundary" );
		check( utf_truncate( "界x", 1 ).empty() && utf_skip_columns( "界x", 1 ) == std::pair{ "x"sv, size_t( 2 ) }, "skip consumes a straddling cluster" );
		const auto identity      = "a\u200bb"sv;
		auto [ unchanged, zero ] = utf_skip_columns( identity, 0 );
		check( unchanged.data() == identity.data() && unchanged == identity && zero == 0, "zero skip leaves input unchanged" );
		check( utf_skip_columns( identity, 1 ) == std::pair{ "b"sv, size_t( 1 ) }, "skip also drops zero-width tail" );
		check( utf_skip_columns( "abcdef", 2 ) == std::pair{ "cdef"sv, size_t( 2 ) }, "plain skip stops at the requested column" );
		const auto promoted =
			"ab1\ufe0f"
			"cd"sv;
		check( utf_skip_columns( promoted, 2 ) == std::pair{ "1\ufe0f"
															 "cd"sv,
															 size_t( 2 ) },
			   "skip leaves a held-back digit and its selector intact" );
		check( utf_skip_columns( promoted, 3 ) == std::pair{ "cd"sv, size_t( 4 ) }, "skip consumes the whole widened cluster when it straddles the target" );
		check( utf_skip_columns( "ab\u0301cd", 2 ) == std::pair{ "cd"sv, size_t( 2 ) }, "skip drops the combining mark with its base" );
		for ( size_t n : { 3, 99 } )
			check( utf_skip_columns( "a界", n ) == std::pair{ ""sv, size_t( 3 ) }, "skip past end returns total width" );
		const auto scroll   = "ab界👨‍👩‍👧\u200bz"sv;
		const auto scroll16 = utf_convert<char16_t>( scroll );
		for ( size_t n = 0; n <= 8; ++n ) {
			const auto [ want, want_width ]     = utf_skip_columns( scroll, n );
			const auto [ actual, actual_width ] = utf_skip_columns( scroll16, n );
			check( actual == utf_convert<char16_t>( want ) && actual_width == want_width, "UTF-16 skip parity" );
		}

		constexpr std::array tokens{ "a"sv, "Z"sv, "0"sv, " "sv, "\t"sv, "界"sv, "語"sv, "\u0301"sv, "\u0300"sv, "👨‍👩‍👧"sv, "🇺🇸"sv, "0\ufe0f\u20e3"sv, "각"sv, "क्"sv, "ष"sv };
		uint64_t seed = 0xd1b54a32d192ed03ull;
		for ( size_t i = 0; i < 2000; ++i ) {
			std::string input;
			const auto count = random( seed, 1442695040888963407ull ) % 40;
			for ( size_t j = 0; j < count; ++j )
				input += tokens[ random( seed, 1442695040888963407ull ) % tokens.size() ];
			const auto max   = random( seed, 1442695040888963407ull ) % 41;
			const auto out   = utf_truncate( input, max );
			const auto cells = utf_width( out );
			check( input.starts_with( out ) && cells <= max, "random truncation preserves prefix and budget" );
			const auto units = impl::utf::unit::as_units<uint8_t>( std::span{ std::string_view( input ) } );
			size_t boundary  = 0;
			while ( boundary < out.size() )
				boundary += impl::utf::grapheme::next_cluster<impl::utf::codec::utf8>( units.subspan( boundary ) ).units;
			check( boundary == out.size(), "random truncation cuts on a cluster boundary" );
			if ( boundary < input.size() )
				check( cells + impl::utf::grapheme::next_cluster<impl::utf::codec::utf8>( units.subspan( boundary ) ).width > max, "random truncation keeps longest fitting prefix" );
			check( utf_truncate( input, SIZE_MAX ) == input, "unbounded truncation" );
		}
	}

	auto lines( std::string_view input, size_t max ) {
		std::vector<std::string_view> out;
		for ( auto line : utf_wrap( input, max ) )
			out.push_back( line );
		return out;
	}

	void wrapping() {
		using row = std::tuple<std::string_view, size_t, std::vector<std::string_view>>;
		for ( const auto& [ input, max, expected ] : std::initializer_list<row>{
				  { "hello world", 5, { "hello", "world" } },
				  { "foo barbazqux", 6, { "foo", "barbaz", "qux" } },
				  { "   longword", 4, { "", "long", "word" } },
				  { "a b c", 1, { "a", "b", "c" } },
				  { "aa   bb", 2, { "aa", "bb" } },
				  { "ab   ", 10, { "ab" } },
				  { "", 10, { "" } },
				  { "a\n\nb", 10, { "a", "", "b" } },
				  { "a\n", 10, { "a", "" } },
				  { "\n", 10, { "", "" } },
				  { "a\r\nb", 10, { "a", "b" } },
				  { "a\rb", 10, { "a", "b" } },
				  { "  hi", 10, { "  hi" } },
				  { "a\n  b", 10, { "a", "  b" } },
				  { "a\tb", 1, { "a\t", "b" } },
				  { "👨‍👩‍👧", 1, { "👨‍👩‍👧" } },
				  { "界界界", 4, { "界界", "界" } },
				  { "a\u0301b", 1, { "a\u0301", "b" } },
				  { "🇺🇸🇨🇦", 2, { "🇺🇸", "🇨🇦" } },
				  { "aaa", 0, { "a", "a", "a" } },
				  { "x \u0301y", 1, { "x", " \u0301", "y" } },
			  } ) {
			check( lines( input, max ) == expected, "wrap reference shape" );
			const auto u16 = utf_convert<char16_t>( input ), be16 = swapped( u16 );
			const auto u32 = utf_convert<char32_t>( input );
			auto n16       = utf_wrap( u16, max );
			auto n32       = utf_wrap( u32, max );
			auto b16       = utf_wrap<utf16be_t>( be16, max );
			for ( auto want : expected ) {
				const auto want16 = utf_convert<char16_t>( want );
				const auto want32 = utf_convert<char32_t>( want );
				const auto a = n16.next(), b = b16.next();
				const auto c = n32.next();
				check( a && *a == want16 && b && *b == swapped( want16 ) && c && *c == want32, "wrap encoding parity" );
			}
			check( !n16.next() && !n32.next() && !b16.next(), "wrap encoding line counts" );
		}
		const auto malformed = "\x86\x25\x96\x20\xec"sv;
		check( lines( malformed, 0 ) == std::vector{ malformed.substr( 0, 4 ), malformed.substr( 4 ) }, "wrap does not trim a malformed codepoint's space tail" );
		const auto prose = "the quick brown fox jumps over the lazy dog"sv;
		check( lines( prose, 10 ) == std::vector{ "the quick"sv, "brown fox"sv, "jumps over"sv, "the lazy"sv, "dog"sv }, "ASCII prose, width 10" );
		check( lines( prose, 20 ) == std::vector{ "the quick brown fox"sv, "jumps over the lazy"sv, "dog"sv }, "ASCII prose, width 20" );
		const std::string long_word( 10000, 'a' );
		size_t count = 0;
		for ( auto line : utf_wrap( long_word, 8 ) ) {
			check( line.size() == 8, "long word line width" );
			if ( ++count > 1250 )
				break;
		}
		check( count == 1250, "long word makes progress" );

		for ( auto input : { ""sv, "plain ascii paragraph with several words"sv, "  leading and trailing spaces   "sv, "aa   bb      cc"sv, "a\r\nb\rc\n\nd"sv, "界 界界 長い単語"sv, "👨‍👩‍👧 family 🇺🇸 flag"sv,
							 "supercalifragilisticexpialidocious"sv, "\n"sv, "a\n"sv } ) {
			for ( size_t max : { 0, 1, 4, 10, 80 } ) {
				auto plain = utf_wrap( input, max );
				std::optional<size_t> previous;
				for ( auto line : utf_wrap_measured( input, max ) ) {
					const auto expected = plain.next();
					const auto text     = line.as_str();
					check( expected && *expected == text, "measured wrap agrees with plain wrap" );
					check( line.at <= input.size() && input.substr( line.at, text.size() ) == text && input.data() + line.at == text.data(), "measured wrap identifies source slice" );
					check( line.width == utf_width( text ), "measured wrap reports actual width" );
					check( !previous || line.at > *previous, "measured wrap offsets advance" );
					previous = line.at;
				}
				check( !plain.next(), "measured wrap line count" );
			}
		}
		const auto u16   = u"a 😀 b\n界界 z"sv;
		auto measured    = utf_wrap_measured( u16, 4 );
		using offset_row = std::tuple<size_t, size_t, std::u16string_view>;
		for ( auto [ at, cells, text ] : std::initializer_list<offset_row>{ { 0, 4, u"a 😀" }, { 5, 1, u"b" }, { 7, 4, u"界界" }, { 10, 1, u"z" } } ) {
			const auto line = measured.next();
			check( line && line->text == text && line->at == at && line->text.data() == u16.data() + at && line->width == cells && line->width == utf_width( line->text ), "UTF-16 measured wrap uses code-unit offsets" );
		}
		check( !measured.next(), "UTF-16 measured wrap line count" );

		constexpr std::array pieces{ "a"sv, "b"sv, " "sv, " "sv, "\n"sv, "\r\n"sv, "界"sv, "語"sv, "😀"sv, "👨‍👩‍👧"sv, "e\u0301"sv, "🇺🇸"sv };
		uint64_t seed = 0x8e6d5a4391c27b0dull;
		for ( size_t i = 0; i < 1000; ++i ) {
			std::string input;
			const size_t n = 1 + random( seed, 1 ) % 80;
			for ( size_t j = 0; j < n; ++j )
				input += pieces[ random( seed, 1 ) % pieces.size() ];
			const size_t max  = random( seed, 1 ) % 25;
			const auto output = lines( input, max );
			check( !output.empty(), "random wrapping produces a line" );
			std::string source, joined;
			for ( char c : input )
				if ( c != ' ' && c != '\n' && c != '\r' )
					source += c;
			for ( size_t j = 0; j < output.size(); ++j ) {
				const auto line  = output[ j ];
				const auto units = impl::utf::unit::as_units<uint8_t>( std::span{ line } );
				check( utf_width( line ) <= max || impl::utf::grapheme::next_cluster<impl::utf::codec::utf8>( units ).units == line.size(), "random wrapping fits or yields an overwide cluster" );
				check( !line.ends_with( ' ' ), "random wrapping trims trailing spaces" );
				if ( j && line.starts_with( ' ' ) )
					check( input.find( "\n " ) != input.npos || input.find( "\r " ) != input.npos, "hard breaks may retain leading spaces" );
				for ( char c : line )
					if ( c != ' ' )
						joined += c;
			}
			check( source == joined, "random wrapping preserves non-breaking content" );
		}
	}

	void stripping() {
		constexpr auto corpus =
			"plain \x1b[31mred\x1b[0m \u009b"
			"1mbold\u009b"
			"0m "
			"\x1b]8;;https://example.com\x07link\x1b]8;;\x1b\\ \u009dtitle\u009cvisible "
			"\x1bPdevice-data\x1b\\dcs \u0090device-data\u009c"
			"c1-dcs "
			"\x1bXsos-data\x1b\\sos \x1b^private\x1b\\pm \x1b_application\x1b\\apc "
			"\x1b(0q\x1b(B \x1b[1m\x1b[4madjacent\x1b[0m \x1b"
			"7saved"sv;
		constexpr auto expected = "plain red bold link visible dcs c1-dcs sos pm apc q adjacent saved"sv;
		const auto owned        = []( std::string input, std::string_view want ) {
			const auto ptr      = input.data();
			const auto capacity = input.capacity();
			const auto out      = ansi_strip( std::move( input ) );
			check( out == want && out.data() == ptr && out.capacity() == capacity, "owned ANSI stripping preserves allocation and text" );
		};
		owned( std::string( corpus ), expected );
		check( ansi_strip( corpus ) == expected, "borrowed ANSI stripping" );
		auto u8  = std::string( corpus );
		auto u16 = utf_convert<char16_t>( corpus );
		auto u32 = utf_convert<char32_t>( corpus );
		check( ansi_strip<utf16be_t>( swapped( u16 ) ) == swapped( utf_convert<char16_t>( expected ) ), "foreign UTF-16 ANSI stripping" );
		check( ansi_strip<utf32be_t>( swapped( u32 ) ) == swapped( utf_convert<char32_t>( expected ) ), "foreign UTF-32 ANSI stripping" );
		const auto len = ansi_strip_in_place( std::span{ u8 } );
		ansi_strip_in_place( u16 );
		ansi_strip_in_place( u32 );
		check( std::string_view( u8 ).substr( 0, len ) == expected && u16 == utf_convert<char16_t>( expected ) && u32 == utf_convert<char32_t>( expected ), "UTF-8/16/32 in-place ANSI stripping" );
		check( ansi_strip( "\x1b[31m© café \u0085 漢字 🦀\x1b[0m" ) == "© café \u0085 漢字 🦀", "preserve C1 false positives and multibyte text" );
		check( ansi_strip( "before\x1b🦀after" ) == "beforeafter", "unknown escape swallows one whole codepoint" );
		for ( auto input : { "kept\x1b"sv, "kept\x1b[31"sv, "kept\x1b]title"sv, "kept\u0090payload"sv } )
			check( ansi_strip( input ) == "kept", "unterminated ANSI sequences consume remainder" );
		owned( "plain © café \u0085 漢字 🦀 text", "plain © café \u0085 漢字 🦀 text" );
		std::string long_input, long_expected;
		for ( int i = 0; i < 512; ++i ) {
			const auto index = std::to_string( i );
			const auto part  = "segment-" + std::string( 4 - index.size(), '0' ) + index + "-café-漢字-🦀;";
			long_input += "\x1b[38;5;244m" + part + "\x1b[0m";
			long_expected += part;
		}
		owned( std::move( long_input ), long_expected );
		for ( size_t n : { 0, 1, 15, 16, 17, 63, 64, 65, 127, 128, 129, 191, 192, 193, 255, 256, 257, 511, 512, 513 } ) {
			const std::string plain( n, 'x' ), suffix( 73, 'y' );
			check( ansi_strip( plain ) == plain, "borrowed copy vector boundaries without escapes" );
			const auto input = plain + "\x1b[38;5;244mred\x1b[0m" + suffix;
			check( ansi_strip( input ) == plain + "red" + suffix, "borrowed copy vector boundaries with escapes" );
		}
		for ( auto input : { "a\u009b?25lb"sv,
							 "a\u009dtitle\x07"
							 "b"sv,
							 "a\x1b]title\u009c"
							 "b"sv,
							 "a\u0090data\x07\x1b\\b"sv,
							 "a\u0098data\x1b!more\u009c"
							 "b"sv,
							 "a\x1b^private\u009c"
							 "b"sv,
							 "a\u009fapp\x1b\\b"sv } ) {
			const auto units16 = utf_convert<char16_t>( input );
			const auto units32 = utf_convert<char32_t>( input );
			check( ansi_strip( input ) == "ab" && utf_width_ansi( input ) == 2, "ANSI CSI, OSC and ST-only grammar" );
			check( ansi_strip( units16 ) == u"ab" && ansi_strip( units32 ) == U"ab", "wide ANSI control grammar" );
			check( ansi_strip<utf16be_t>( swapped( units16 ) ) == swapped( std::u16string( u"ab" ) ) && ansi_strip<utf32be_t>( swapped( units32 ) ) == swapped( std::u32string( U"ab" ) ), "foreign ANSI control grammar" );
		}
		check( ansi_strip( "a\x1b[\x86"
						   "A0mb" ) == "a0mb" &&
				   ansi_strip( "a\u009b\x86"
							   "A0mb" ) == "ab",
			   "ESC CSI scans units; C1 CSI scans codepoints" );

		const auto vector_compaction = []<typename C, typename Enc = C>() {
			using view            = std::basic_string_view<C>;
			const auto encode     = []( std::string_view text ) { return utf_convert<Enc>( text ); };
			constexpr size_t wide = 64 / sizeof( C ), narrow = wide / 4;
			for ( size_t start : { narrow - 1, narrow, narrow + wide - 1, narrow + wide, narrow + 4 * wide - 1, narrow + 4 * wide } ) {
				const std::string prefix( start, 'x' ), suffix( 2 * wide + 1, 'y' );
				const auto want       = encode( prefix + suffix );
				auto input            = encode( prefix +
												"\u009b"
												"0m" +
												suffix );
				auto inplace          = input;
				const size_t retained = ansi_strip_in_place<Enc>( std::span{ inplace } );
				check( view( inplace ).substr( 0, retained ) == want, "overlapping vector compaction at SIMD scan edges" );
				const auto data = input.data();
				const auto out  = ansi_strip<Enc>( std::move( input ) );
				check( out == want && out.data() == data, "owned ANSI compaction preserves the buffer at SIMD scan edges" );
			}
		};
		vector_compaction.operator()<char>();
		vector_compaction.operator()<char16_t>();
		vector_compaction.operator()<char32_t>();
		vector_compaction.operator()<char16_t, utf16be_t>();
		vector_compaction.operator()<char32_t, utf32be_t>();
		std::array<char16_t, 0> empty{};
		check( ansi_strip( std::string{} ).empty() && ansi_strip( "" ).empty() && ansi_strip_in_place( std::span{ empty } ) == 0, "empty ANSI inputs" );
	}

	void ansi_width() {
		for ( auto input : {
				  "\x1b[31mred\x1b[0m plain"sv,
				  "\x1b]8;;https://example.com\x07link\x1b]8;;\x1b\\"sv,
				  "left\x1b[12Cright\u009b"
				  "2Ddone"sv,
				  "\x1bPdevice-data\x1b\\dcs \x1bXsos-data\x1b\\sos \x1b^private\x1b\\pm \x1b_application\x1b\\apc"sv,
				  "\u0090device-data\u009c"
				  "c1-dcs \u0098sos\u009c \u009epm\u009c \u009fapc\u009c"sv,
				  "\x1b[1m\x1b[4madjacent\x1b[0m"sv,
				  "visible\x1b]unterminated tail"sv,
				  "escape-free ASCII text"sv,
				  "状态 café 漢字 🦀 👩‍🚀"sv,
				  "\x1b[36m状态\x1b[0m café \x1b[33m漢字 🦀 👩‍🚀\x1b[0m"sv,
				  ""sv,
			  } ) {
			const auto cells = utf_width_ansi( input );
			check( cells == utf_width( ansi_strip( input ) ), "ANSI width parity with stripped text" );
			const auto u16 = utf_convert<char16_t>( input );
			const auto u32 = utf_convert<char32_t>( input );
			check( utf_width_ansi( u16 ) == cells && utf_width_ansi<utf16be_t>( swapped( u16 ) ) == cells, "UTF-16 ANSI width parity" );
			check( utf_width_ansi( u32 ) == cells && utf_width_ansi<utf32be_t>( swapped( u32 ) ) == cells, "UTF-32 ANSI width parity" );
		}
		for ( auto input : { ""sv, "The quick brown fox"sv, "状态 café 漢字 🦀 👩‍🚀"sv, "©"sv, "\u0085"sv, "©\u0085 text"sv } )
			check( utf_width_ansi( input ) == utf_width( input ), "ANSI width without escapes" );
		check( utf_width_ansi( "\x1b[31m©\u0085 text\x1b[0m" ) == utf_width( "©\u0085 text" ), "ANSI width keeps C2 false positives visible" );
		check( utf_width_ansi( "visible\x1b]unterminated" ) == 7 && utf_width_ansi( "visible\u0090unterminated" ) == 7, "unterminated sequences hide their payload" );
		const auto split = "👩\x1b[0m\u200d🚀"sv;
		check( utf_width_ansi( split ) == 4 && utf_width( ansi_strip( split ) ) == 2, "ANSI escapes break grapheme clusters" );
	}
}

int main() {
	truncation();
	wrapping();
	stripping();
	ansi_width();
	return failures != 0;
}
