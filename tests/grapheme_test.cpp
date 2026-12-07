#include <xstd/grapheme.hpp>

#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

using namespace std::literals;
using namespace xstd;

namespace {
	int failures = 0;

	void check( bool condition, const char* what ) {
		if ( !condition ) {
			std::fprintf( stderr, "FAIL %s\n", what );
			++failures;
		}
	}

	constexpr std::string_view grapheme_corpus[] = {
		"",
		"plain ASCII prose",
		"a\r\nb\rc\nd\r\n",
		"e\u0301 o\u0308\u0301 cafe\u0301",
		"Ελληνικά α\u0313\u0301",
		"가나다 \u1100\u1161\u11a8 \u1102\u1161",
		"\u0915\u094d\u0937 क्षत्रिय",
		"தமிழ் ภาษาไทย",
		"\u0600123 \u0605٤٥",
		"😀 ⚠️ 0️⃣ 👍🏽",
		"👨‍👩‍👧‍👦 👩‍❤️‍💋‍👨",
		"🇺🇸🇦🇩🇨",
		"🏴\U000e0067\U000e0062\U000e0065\U000e006e\U000e0067\U000e007f",
		"a\u200cb\u200bc\u2060d",
	};

	constexpr std::string_view width_corpus[] = {
		"plain printable ASCII 0123456789 !@#$%^&*()",
		"Cafe\u0301 nai\u0308ve A\u030a",
		"Ελληνικά Кириллица",
		"漢字界面 日本語 カタカナ ひらがな",
		"ａｂｃ アイウ ｶﾀｶﾅ",
		"한글 각 값 가 각 ㄱㄴㅏㅣ \u3164",
		"नमस्ते हिन्दी தமிழ் ภาษาไทย",
		"┌─┬─┐│╳│└─┴─┘",
		"😀 🐈 🚀 ✅ 🌍",
		"⚠️ ℹ️ ❤️",
		"0️⃣ #️⃣",
		"👨‍👩‍👧 👩‍❤️‍👩 👨‍👨‍👦‍👦",
		"👋🏽 👍🏻 🧑🏿",
		"🇺🇸 🇯🇵 🇩🇪",
		grapheme_corpus[ 12 ],
	};

	template<typename To, typename From, typename C>
	auto transcode( std::basic_string_view<C> input ) {
		using dst = typename To::unit_type;
		std::basic_string<dst> result;
		while ( !input.empty() ) {
			dst buffer[ To::max_out ];
			auto* out = buffer;
			To::encode( From::decode( input ), out );
			result.append( buffer, size_t( out - buffer ) );
		}
		return result;
	}

	using decoded_clusters = std::vector<std::pair<std::string, size_t>>;

	// Evaluate UAX #29 at a boundary using literal lookbehind, independently
	// of the production join state and backward scanner.
	//
	bool reference_boundary( std::string_view before, uint32_t next ) {
		using namespace xstd::impl::utf::props;
		auto previous = [ & ] { return props( codepoint_cvt<char>::decode_back( before ) ); };
		auto a        = previous();
		auto b        = props( next );
		auto left     = a & CB_MASK;
		auto right    = b & CB_MASK;
		auto control  = []( int c ) { return c == CB_CR || c == CB_LF || c == CB_CONTROL; };
		auto extend   = []( int c ) { return c == CB_EXTEND || c == CB_EXTEND_INCB_LINKER; };

		if ( left == CB_CR && right == CB_LF )
			return false;
		if ( control( left ) || control( right ) )
			return true;
		if ( left == CB_L && ( right == CB_L || right == CB_V || right == CB_LV || right == CB_LVT ) )
			return false;
		if ( ( left == CB_LV || left == CB_V ) && ( right == CB_V || right == CB_T ) )
			return false;
		if ( ( left == CB_LVT || left == CB_T ) && right == CB_T )
			return false;
		if ( extend( right ) || right == CB_ZWJ || right == CB_SPACING_MARK || left == CB_PREPEND )
			return false;

		if ( right == CB_OTHER_INCB_CONSONANT ) {
			bool linker = false;
			for ( ;; ) {
				auto c = a & CB_MASK;
				if ( c == CB_OTHER_INCB_CONSONANT )
					return !linker;
				linker |= c == CB_EXTEND_INCB_LINKER;
				if ( ( c != CB_EXTEND_INCB_LINKER && !( a & INCB_EXTEND_BIT ) ) || before.empty() )
					return true;
				a = previous();
			}
		}

		if ( left == CB_ZWJ && ( b & EPIC_BIT ) ) {
			while ( !before.empty() ) {
				auto p = previous();
				if ( !extend( p & CB_MASK ) )
					return !( p & EPIC_BIT );
			}
		}

		if ( left == CB_RI && right == CB_RI ) {
			size_t count = 1;
			while ( !before.empty() && ( previous() & CB_MASK ) == CB_RI )
				++count;
			return count % 2 == 0;
		}
		return true;
	}

	void check_reference( std::string_view text, const decoded_clusters& actual ) {
		size_t start = 0, index = 0;
		auto cluster_ends_at = [ & ]( size_t end ) {
			check( index < actual.size() && actual[ index ].first == text.substr( start, end - start ), "cluster differs from scalar UAX #29 reference" );
			++index;
			start = end;
		};
		auto tail = text;
		while ( !tail.empty() ) {
			auto at = text.size() - tail.size();
			auto cp = codepoint_cvt<char>::decode( tail );
			if ( at && reference_boundary( text.substr( 0, at ), cp ) )
				cluster_ends_at( at );
		}
		if ( !text.empty() )
			cluster_ends_at( text.size() );
		check( actual.size() == index, "cluster count matches scalar UAX #29 reference" );
	}

	template<typename Enc = void, typename C>
	decoded_clusters iterate( std::basic_string_view<C> text ) {
		using E       = typename utf_encoding_for<Enc, decltype( text )>::encoding;
		using from    = codepoint_cvt<C, E::FOREIGN>;
		auto indices  = utf_grapheme_indices<Enc>( text );
		using indexed = typename decltype( indices )::value_type;
		std::vector<indexed> forward;
		decoded_clusters decoded;
		size_t offset = 0, width = 0;
		for ( auto [ at, g ] : indices ) {
			check( at == offset && !g.units.empty() && g.units == text.substr( offset, g.units.size() ), "forward index and cluster extent" );
			offset += g.units.size();
			width += g.width;
			forward.emplace_back( at, g );
			decoded.emplace_back( transcode<codepoint_cvt<char>, from>( g.units ), g.width );
		}
		check( offset == text.size() && indices.count() == forward.size(), "exact count and full coverage" );
		check( utf_width<Enc>( text ) == width, "flat SIMD width matches the sum of cluster widths" );
		auto equal   = []( const auto& a, const auto& b ) { return a.first == b.first && a.second.units == b.second.units && a.second.width == b.second.width; };
		auto reverse = indices;
		for ( size_t i = forward.size(); i; --i ) {
			auto item = reverse.next_back();
			check( item && equal( *item, forward[ i - 1 ] ), "reverse agrees with forward index, units and width" );
		}
		check( !reverse.next_back() && !reverse.next(), "reverse cursor stays exhausted" );
		for ( size_t front = 0, back = forward.size(); front < back; ) {
			auto item = indices.next();
			check( item && equal( *item, forward[ front ] ), "mixed front iteration" );
			++front;
			if ( front < back ) {
				item = indices.next_back();
				--back;
				check( item && equal( *item, forward[ back ] ), "mixed back iteration" );
			}
			const auto [ min, max ] = indices.size_hint();
			check( indices.size() == back - front && min == back - front && max == min, "remaining exact size after mixed iteration" );
		}
		check( !indices.next() && !indices.next_back(), "mixed cursor stays exhausted" );
		return decoded;
	}

	void check_incremental( std::string_view text, const decoded_clusters& expected ) {
		auto rest = text;
		std::optional<grapheme_cluster> open;
		decoded_clusters actual;
		while ( !rest.empty() ) {
			auto start = rest;
			auto cp    = codepoint_cvt<char>::decode( rest );
			if ( !open || !open->push( cp ) ) {
				if ( open )
					actual.back().second = open->width();
				open.emplace( cp );
				actual.emplace_back();
			}
			actual.back().first.append( start.data(), start.size() - rest.size() );
		}
		if ( open )
			actual.back().second = open->width();
		check( actual == expected, "incremental widths and boundaries agree with forward scanning" );
	}

	void check_encodings( std::string_view text ) {
		using utf8      = codepoint_cvt<char>;
		using utf16     = codepoint_cvt<char16_t>;
		using utf32     = codepoint_cvt<char32_t>;
		using foreign16 = codepoint_cvt<char16_t, true>;
		using foreign32 = codepoint_cvt<char32_t, true>;
		auto expected   = iterate( text );
		check_reference( text, expected );
		auto native16  = transcode<utf16, utf8>( text );
		auto native32  = transcode<utf32, utf8>( text );
		auto swapped16 = transcode<foreign16, utf8>( text );
		auto swapped32 = transcode<foreign32, utf8>( text );
		check( iterate( std::u16string_view( native16 ) ) == expected, "native UTF-16 boundaries and widths" );
		check( iterate( std::u32string_view( native32 ) ) == expected, "native UTF-32 boundaries and widths" );
		check( iterate<foreign16>( std::u16string_view( swapped16 ) ) == expected, "foreign UTF-16 boundaries and widths" );
		check( iterate<foreign32>( std::u32string_view( swapped32 ) ) == expected, "foreign UTF-32 boundaries and widths" );
		check_incremental( text, expected );
	}

	void known_boundaries( std::string_view text, std::initializer_list<std::string_view> expected ) {
		auto range = utf_graphemes( text );
		check( range.size() == expected.size(), "known grapheme count" );
		for ( auto units : expected ) {
			auto g = range.next();
			check( g && g->units == units, "known grapheme boundary" );
		}
		check( !range.next(), "no extra clusters beyond known boundaries" );
	}

	void segmentation() {
		known_boundaries( "", {} );
		known_boundaries( "a\r\nb\rc\nd\r\n", { "a", "\r\n", "b", "\r", "c", "\n", "d", "\r\n" } );
		known_boundaries( "e\u0301o\u0308\u0301", { "e\u0301", "o\u0308\u0301" } );
		known_boundaries( "가\u11a8\u1100\u1161\u11a8\u1102\u1161", { "가\u11a8", "\u1100\u1161\u11a8", "\u1102\u1161" } );
		known_boundaries( "क्\u200dषकष", { "क्\u200dष", "क", "ष" } );
		known_boundaries( "\u0600123 \u0605٤٥", { "\u06001", "2", "3", " ", "\u0605٤", "٥" } );
		known_boundaries( "👍🏽👨‍👩‍👧‍👦👩‍❤️‍💋‍👨🇺🇸🇦🇩🇨", { "👍🏽", "👨‍👩‍👧‍👦", "👩‍❤️‍💋‍👨", "🇺🇸", "🇦🇩", "🇨" } );
		known_boundaries( "a\u200cb\u200bc\u2060d", { "a\u200c", "b", "\u200b", "c", "\u2060", "d" } );

		std::string joined;
		for ( auto text : grapheme_corpus ) {
			check_encodings( text );
			joined += text;
		}
		check_incremental( joined, iterate( std::string_view{ joined } ) );

		auto range     = utf_graphemes( "a🇺🇸e\u0301" );
		auto has_units = []( const auto& g, std::string_view expected ) { return g && g->units == expected; };
		check( has_units( range.next(), "a" ), "clone starting point" );
		auto copy = range;
		check( has_units( range.next(), "🇺🇸" ) && has_units( copy.next(), "🇺🇸" ) && has_units( range.last(), "e\u0301" ) && has_units( copy.last(), "e\u0301" ) && has_units( range.next(), "e\u0301" ) && !range.next() &&
				   has_units( copy.next(), "e\u0301" ) && !copy.next(),
			   "copied cursors resume independently" );

		constexpr auto utf8_text = "ASCII 界 👨‍👩‍👧‍👦 🇺🇸\r\ne\u0301"sv;
		auto clusters            = utf_graphemes( utf8_text );
		for ( const auto& [ units, width ] : iterate( utf8_text ) ) {
			auto g = clusters.next();
			check( g && g->units == units && g->width == width, "indexed and unindexed UTF-8 clusters agree" );
		}
		check( !clusters.next(), "indexed UTF-8 iteration includes every cluster" );

		size_t i                                                   = 0;
		constexpr std::pair<size_t, std::u16string_view> indexed[] = {
			{ 0, u"A" }, { 1, u"😀" }, { 3, u"界" }, { 4, u"👨‍👩‍👧‍👦" }, { 15, u"e\u0301" },
		};
		for ( auto [ at, g ] : utf_grapheme_indices( u"A😀界👨‍👩‍👧‍👦e\u0301" ) ) {
			check( i < std::size( indexed ) && indexed[ i ] == std::pair{ at, g.units }, "UTF-16 offsets and clusters use code units" );
			++i;
		}
		check( i == std::size( indexed ), "UTF-16 offset item count" );

		for ( auto text : { "\r"sv, "\n"sv, "\r\n"sv, "\x07"sv, "\u009b"sv } ) {
			auto g = utf_graphemes( text ).next();
			check( g && g->is_control(), "C0, C1 and CRLF controls" );
		}
		for ( auto text : { "a"sv, "\u0301"sv, "\u200d"sv, "\u200b"sv } ) {
			auto g = utf_graphemes( text ).next();
			check( g && !g->is_control(), "formats and marks are not controls" );
		}
		auto controls = utf_graphemes( "a\r\nb" );
		for ( bool expected : { false, true, false } ) {
			auto g = controls.next();
			check( g && g->is_control() == expected, "CRLF is one control cluster between text clusters" );
		}
		check( !controls.next(), "CRLF leaves no extra cluster" );
		constexpr char16_t swapped[] = { 0x0d00, 0x0a00 };
		auto g                       = utf_graphemes<codepoint_cvt<char16_t, true>>( std::u16string_view( swapped, 2 ) ).next();
		check( g && g->is_control(), "foreign CRLF is a control" );
		check( !grapheme<char>{}.is_control(), "manually constructed empty cluster is not a control" );
	}

	template<typename C>
	void malformed( std::basic_string_view<C> text ) {
		auto clusters  = utf_graphemes( text );
		size_t forward = 0, backward = 0;
		for ( auto g : clusters )
			forward += g.units.size();
		while ( auto g = clusters.next_back() )
			backward += g->units.size();
		check( forward == text.size() && backward == text.size(), "malformed input is consumed in both directions" );
	}

	uint64_t next_random( uint64_t& state ) { return state = state * 6364136223846793005ull + 1442695040888963407ull; }

	void fuzz() {
		for ( auto input : { ""sv, "\x80"sv, "\xff\xfe\x80"sv, "\xe4\xb8"sv, "\xf0\x90\x80"sv,
							 "a\x80"
							 "b"sv } )
			malformed( input );
		const char16_t surrogate[] = { 0xd800, u'A' };
		malformed( std::u16string_view( surrogate, 2 ) );
		std::u16string_view lone_unit( surrogate, 1 );
		auto lone = utf_graphemes( lone_unit ).next();
		check( lone && lone->units == lone_unit && lone->width == 0, "lone surrogate is retained at zero width" );

		constexpr std::u32string_view weighted = U"\u200d\u200d\ufe0f\ufe0f\u20e3🇦🇧🇺🇸\u094d\u094d\u0ccd\u0ccd\u1100\u1161\u11a8🏻🏽🏿😀👩❤\u0301\u0308\u0600\r\n";
		uint64_t state                         = 0x47a98d31c2e650fbull;
		for ( size_t n = 0; n < 2000; ++n ) {
			auto len = next_random( state ) % 65;
			std::u32string points;
			for ( size_t i = 0; i < len; ++i ) {
				auto selector = next_random( state );
				if ( selector & 3 )
					points += weighted[ ( selector >> 2 ) % weighted.size() ];
				else {
					uint32_t cp;
					do
						cp = uint32_t( next_random( state ) % 0x110000 );
					while ( cp >= 0xd800 && cp <= 0xdfff );
					points += char32_t( cp );
				}
			}
			auto text   = transcode<codepoint_cvt<char>, codepoint_cvt<char32_t>>( std::u32string_view{ points } );
			auto actual = iterate( std::string_view{ text } );
			check_reference( text, actual );
			check_incremental( text, actual );
		}
	}

	void known_widths() {
		constexpr std::pair<std::string_view, size_t> clusters[] = {
			{ "⚠️", 2 },
			{ "ℹ️", 2 },
			{ "❤️", 2 },
			{ "0️⃣", 2 },
			{ "⚠", 1 },
			{ "✅", 2 },
			{ "❌", 2 },
			{ "界", 2 },
			{ "👨‍👩‍👧", 2 },
			{ "🇺🇸", 2 },
			{ "🇺", 2 },
			{ "e\u0301", 1 },
			{ "\u1100\u1161\u11a8", 2 },
			{ "가", 2 },
			{ "\u0915\u094d\u0937", 1 },
			{ "\u3164", 2 },
			{ "\u3131", 2 },
			{ "\t", 0 },
			{ "\r\n", 0 },
			{ "👍🏽", 2 },
			{ grapheme_corpus[ 12 ], 2 },
			{ "#\ufe0f\u20e3", 2 },
			{ "\ufe0f", 0 },
		};
		for ( auto [ text, expected ] : clusters ) {
			auto range = utf_graphemes( text );
			auto g     = range.next();
			check( g && g->width == expected && !range.next() && utf_width( text ) == expected, "known single cluster width" );
		}
		constexpr std::pair<std::string_view, size_t> widths[] = {
			{ "\u0915\u093e", 1 },
			{ "\u0915\u094d\u0937\u093f", 1 },
			{ "\u1161", 1 },
			{ "a\u302a", 1 },
			{ "🇺🇸🇩", 4 },
			{ "0🏽", 1 },
			{ "☝", 2 },
			{ "\u06001", 0 },
			{ "\u0301", 0 },
			{ "❤", 1 },
			{ "#\u20e3", 1 },
			{ "x\ufe0f", 1 },
			{ "❤\u0301\ufe0f", 1 },
			{ "😀\ufe0f", 2 },
			{ "😀\ufe0e", 1 },
			{ "☝\ufe0e", 1 },
			{ "😀\ufe0e\ufe0f", 1 },
			{ "中\ufe0e", 2 },
			{ "❤\ufe0e", 1 },
			{ "\u0e01\u0e33", 2 },
			{ "\u0e81\u0eb3", 2 },
			{ "\u0e01\u0e48\u0e33", 2 },
			{ "\u0e33", 1 },
			{ "中\u0e33", 2 },
			{ "\u0e01\u0e33\u0e33", 2 },
			{ "a\tb", 2 },
			{ "", 0 },
		};
		for ( auto [ text, expected ] : widths )
			check( utf_width( text ) == expected, "kitty reference width" );
		constexpr std::pair<char32_t, size_t> standalone[] = {
			{ U'a', 1 }, { U'\t', 0 }, { U'\n', 0 }, { U'\r', 0 }, { U'中', 2 }, { U'\u0301', 0 }, { U'❤', 1 }, { U'😀', 2 }, { U'\u200d', 0 },
		};
		for ( auto [ cp, expected ] : standalone )
			check( char_width( cp ) == expected, "standalone width" );
		check( is_emoji_presentation_base( U'❤' ) && !is_emoji_presentation_base( U'中' ), "emoji presentation selector bases" );
	}

	void simple_characters() {
		constexpr std::u32string_view simple = U"a9#é中가각क😀❤☝\ue000\u0378";
		for ( auto a : simple ) {
			check( simple_width( a ) != 0 && simple_width( a ) == char_width( a ), "simple character takes its standalone width" );
			for ( auto b : simple )
				check( !grapheme_cluster( a ).push( b ), "simple characters break pairwise" );
		}
		for ( auto cp : U"\u0301\u093e\u094d\u200d\ufe0f🇦\u1100\u1161\u11a8\u0600\u0d4e\u00ad\t\u0085\ufdd0🏻"sv )
			check( simple_width( cp ) == 0, "non-simple character" );

		constexpr std::pair<std::u32string_view, char32_t> joinable[] = {
			{ U"\u0600", U'a' },
			{ U"\u1100", U'가' },
			{ U"क्\u200d", U'ष' },
			{ U"👩\ufe0f\u200d", U'👩' },
		};
		for ( auto [ prefix, next ] : joinable ) {
			grapheme_cluster cluster( prefix.front() );
			for ( auto cp : prefix.substr( 1 ) )
				check( cluster.push( cp ), "simple-joining context remains one cluster" );
			check( cluster.joins_simple() && cluster.push( next ), "joins_simple recognizes Prepend, Hangul L, GB9c and GB11" );
		}
		grapheme_cluster combining( U'e' );
		check( combining.push( U'\u0301' ) && !combining.joins_simple(), "a combining mark does not open a simple join" );

		constexpr std::u32string_view sample = U"aZ9~é中가갂कष😀👨🏽ꦀ";
		for ( auto text : grapheme_corpus ) {
			auto points = transcode<codepoint_cvt<char32_t>, codepoint_cvt<char>>( text );
			for ( size_t start = 0; start < points.size(); ++start ) {
				grapheme_cluster cluster( points[ start ] );
				for ( size_t i = start + 1; i < points.size(); ++i ) {
					if ( !cluster.joins_simple() ) {
						for ( auto cp : sample )
							if ( simple_width( cp ) ) {
								auto copy = cluster;
								check( !copy.push( cp ), "joins_simple false proves a break" );
							}
					}
					if ( !cluster.push( points[ i ] ) )
						break;
				}
			}
		}
	}

	void width_bulk_and_bounded() {
		for ( auto text : width_corpus )
			check_encodings( text );
		for ( size_t k : { 1, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 129 } ) {
			std::string ascii( k, 'x' ), digits( k, '0' );
			check( utf_width( ascii ) == k, "plain ASCII SIMD boundaries" );
			check( utf_width( digits + "0\ufe0f\u20e3" ) == k + 2, "keycap after ASCII run" );
			check( utf_width( digits + "\ufe0f" ) == k + 1, "VS16 promotes final digit" );
			check( utf_width( ascii + "\ufe0f\u20e3" ) == k, "non-keycap base after ASCII run" );
			check( utf_width( digits + "\u20e3" ) == k, "bare keycap after ASCII run" );
			check( utf_width( ascii + "\u0301\u0e33" ) == k + 1, "SARA AM after ASCII and mark" );
			check( utf_width( ascii + '\t' ) == k && utf_width( ascii + '\a' ) == k, "controls terminate ASCII run" );
		}
		for ( auto text : { ""sv, "ascii"sv, "a somewhat longer printable ASCII line"sv, "漢字a"sv, "👨‍👩‍👧 and text"sv, "a"sv, "ab\u0301"sv, "界e\u0301😀"sv, "界e\u0301😀\r\n\u200b"sv,
							"ASCII 漢字 e\u0301 👨‍👩‍👧"sv, "xxxxxxxxxxxxxxx0\ufe0f"sv } ) {
			auto expected = utf_width( text );
			auto utf16    = transcode<codepoint_cvt<char16_t>, codepoint_cvt<char>>( text );
			for ( size_t budget = 0; budget <= expected + 1; ++budget ) {
				auto bounded = expected <= budget ? std::optional{ expected } : std::nullopt;
				check( utf_width_within( text, budget ) == bounded, "bounded UTF-8 width" );
				check( utf_width_within( utf16, budget ) == bounded, "bounded UTF-16 width" );
			}
			check( utf_width_within( text, std::numeric_limits<size_t>::max() ) == expected, "maximal budget does not overflow" );
		}
		check( !utf_width_within( std::string( 1024 * 1024, 'x' ), 80 ), "bounded scan rejects long ASCII input" );
	}

	void wide_runs() {
		for ( auto [ first, last ] : impl::utf::width::WIDE_RANGES )
			for ( uint32_t cp = first; cp <= last; ++cp )
				check( simple_width( cp ) == 2, "known SIMD range contains only simple wide characters" );
		uint16_t points[ utf8_wide_run_max ];
		auto run = [ & ]( std::string_view bytes ) { return utf8_wide_run( { reinterpret_cast<const uint8_t*>( bytes.data() ), bytes.size() }, points ); };
		check( run( "中文字a" ) == 3 && points[ 0 ] == 0x4e2d && points[ 1 ] == 0x6587 && points[ 2 ] == 0x5b57, "short wide run interleaved decode" );
		check( run( "a中" ) == 0 && run( "" ) == 0, "empty or non-wide start" );
		check( run( "☝中" ) == 2, "unknown range uses the property table" );
		check( run( "中\xed\xa0\x80界" ) == 1 && run( "中\xe0\x80\x80界" ) == 1 && run( "中\xe4\xb8" ) == 1, "surrogate, overlong and truncated sequences end wide runs" );
		std::string full                       = "中文字☝ＡＢＣ가각界世代。、〜〇中";
		constexpr std::u16string_view expected = u"中文字☝ＡＢＣ가각界世代。、〜〇";
		check( run( full ) == expected.size() && std::equal( std::begin( points ), std::end( points ), expected.begin(), expected.end() ), "full wide SIMD run preserves lane order and caps at 16" );
		full.replace( 24, 3, "\u0301a" );
		check( run( full ) == 8, "malformed lane in full-width SIMD block" );
	}
}

int main() {
	segmentation();
	fuzz();
	known_widths();
	simple_characters();
	width_bulk_and_bounded();
	wide_runs();
	return failures != 0;
}
