#include <xstd/utf_reader.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace {
	size_t failures = 0;

	void check( bool cond, const char* what ) {
		if ( !cond ) {
			std::fprintf( stderr, "FAIL %s\n", what );
			++failures;
		}
	}

	std::span<const uint8_t> bytes_of( std::string_view text ) { return { reinterpret_cast<const uint8_t*>( text.data() ), text.size() }; }

	struct memory_reader {
		std::span<const uint8_t> input;
		size_t capacity = 8192;
		std::span<const size_t> sizes{};
		size_t position   = 0;
		size_t chunk_end  = 0;
		size_t next_chunk = 0;

		std::span<const uint8_t> fill_buf() {
			if ( position == chunk_end && position < input.size() ) {
				const size_t size = next_chunk < sizes.size() ? sizes[ next_chunk++ ] : capacity;
				chunk_end         = position + std::min( size, input.size() - position );
			}
			return input.subspan( position, chunk_end - position );
		}
		void consume( size_t n ) { position += n; }
	};

	static_assert( xstd::buffered_reader<memory_reader> );
	static_assert( std::ranges::input_range<xstd::utf_chars_raw<memory_reader>> );

	using error = xstd::read_char_error;
	using kind  = error::kind_t;
	using item  = std::variant<uint32_t, error>;

	bool scalar_is( const auto& result, uint32_t cp ) {
		const auto* value = result ? std::get_if<uint32_t>( &*result ) : nullptr;
		return value && *value == cp;
	}

	struct want_char {
		std::optional<uint32_t> cp;
		std::vector<uint8_t> bytes;
		kind code;
	};
	want_char scalar( uint32_t cp ) { return { cp, {}, kind::invalid_data }; }
	want_char bad( std::initializer_list<uint8_t> bytes, kind code = kind::invalid_data ) { return { std::nullopt, bytes, code }; }

	template<typename Enc = char>
	void expect_chars( std::initializer_list<uint8_t> input, std::initializer_list<want_char> expected, std::initializer_list<size_t> capacities = { 1, 3, 8192 } ) {
		for ( size_t cap : capacities ) {
			memory_reader reader{ { input.begin(), input.size() }, cap };
			auto chars = xstd::utf_decode_chars_raw<Enc>( reader );
			for ( const auto& want : expected ) {
				const auto got = chars.next();
				if ( want.cp ) {
					check( scalar_is( got, *want.cp ), "read scalar" );
				} else {
					const auto* e = got ? std::get_if<error>( &*got ) : nullptr;
					check( e && e->kind() == want.code && std::ranges::equal( e->as_bytes(), want.bytes ), "error kind and bytes in stream order" );
				}
			}
			check( !chars.next() && reader.position == input.size(), "read chars reaches exact EOF" );
		}
	}

	void utf8_char_examples() {
		using namespace std::string_view_literals;
		constexpr auto text     = "ABcd АБвгд U\0"sv;
		constexpr auto with_nul = U"ABcd АБвгд U\0"sv;
		memory_reader raw_reader{ bytes_of( text ) };
		std::u32string raw;
		for ( const auto& got : xstd::utf_read_chars_raw( raw_reader ) ) {
			if ( const auto* cp = std::get_if<uint32_t>( &got ) )
				raw.push_back( char32_t( *cp ) );
		}
		check( raw == with_nul, "read valid UTF-8 (raw)" );

		memory_reader io_reader{ bytes_of( text ) };
		auto io = xstd::utf_read_chars( io_reader ).fold( std::u32string{}, []( std::u32string acc, auto got ) {
			if ( const auto* cp = std::get_if<uint32_t>( &got ) )
				acc.push_back( char32_t( *cp ) );
			return acc;
		} );
		check( io == with_nul, "read valid UTF-8 (I/O result and fold)" );

		memory_reader prefix_reader{ bytes_of( "ABcd АБвгд UV" ) };
		std::u32string head;
		for ( const auto& got : xstd::utf_read_chars_raw( prefix_reader ) ) {
			if ( const auto* cp = std::get_if<uint32_t>( &got ) )
				head.push_back( char32_t( *cp ) );
			if ( head.size() == 4 )
				break;
		}
		check( head == U"ABcd" && prefix_reader.position == 4, "drop range without consuming lookahead" );
		std::u32string tail;
		for ( const auto& got : xstd::utf_read_chars_raw( prefix_reader ) ) {
			if ( const auto* cp = std::get_if<uint32_t>( &got ) )
				tail.push_back( char32_t( *cp ) );
		}
		check( tail == U" АБвгд UV", "new range resumes after last yielded char" );

		expect_chars( { 0x7f }, { scalar( 0x7f ) } );
		expect_chars( { 0xc2, 0x80 }, { scalar( 0x80 ) } );
		expect_chars( { 0xc2 }, { bad( { 0xc2 }, kind::unexpected_eof ) } );
		expect_chars( { 0xc1, 0xbf }, { bad( { 0xc1, 0xbf } ) } );
		expect_chars( { 0xdf, 0xbf }, { scalar( 0x7ff ) } );
		expect_chars( { 0xe0, 0xa0, 0x80 }, { scalar( 0x800 ) } );
		expect_chars( { 0xe0, 0xa0 }, { bad( { 0xe0, 0xa0 }, kind::unexpected_eof ) } );
		expect_chars( { 0xe0, 0x9f, 0xbf }, { bad( { 0xe0, 0x9f, 0xbf } ) } );
		expect_chars( { 0xef, 0xbf, 0xbf }, { scalar( 0xffff ) } );
		expect_chars( { 0xf0, 0x90, 0x80, 0x80 }, { scalar( 0x10000 ) } );
		expect_chars( { 0xf0, 0x90, 0x80 }, { bad( { 0xf0, 0x90, 0x80 }, kind::unexpected_eof ) } );
		expect_chars( { 0xf0, 0x8f, 0xbf, 0xbf }, { bad( { 0xf0, 0x8f, 0xbf, 0xbf } ) } );
		expect_chars( { 0xf4, 0x8f, 0xbf, 0xbf }, { scalar( 0x10ffff ) } );
		expect_chars( { 0xf8, 0x41 }, { bad( { 0xf8 } ), scalar( 'A' ) } );
		expect_chars( { 0xf4, 0x90, 0x80, 0x80 }, { bad( { 0xf4, 0x90, 0x80, 0x80 } ) } );
		expect_chars( { 0xf5, 0x8f, 0xbf, 0xbf }, { bad( { 0xf5, 0x8f, 0xbf, 0xbf } ) } );
		expect_chars( { 0xed, 0xa0, 0x80 }, { bad( { 0xed, 0xa0, 0x80 } ) } );
		expect_chars( { 0x81, 0x82, 0xc1, 0x07, 0xc1, 0x87, 0xc2, 0xc2, 0x82, 0xf7, 0x88, 0x89, 0x07 },
					  { bad( { 0x81 } ), bad( { 0x82 } ), bad( { 0xc1 } ), scalar( 7 ), bad( { 0xc1, 0x87 } ), bad( { 0xc2 } ), scalar( 0x82 ), bad( { 0xf7, 0x88, 0x89 } ), scalar( 7 ) } );

		for ( auto [ bytes, code ] : std::initializer_list<std::pair<std::string_view, kind>>{
				  { "\xf5\x8f\xbf\xbf", kind::invalid_data }, { "\xc3", kind::unexpected_eof }, { "\xe1\xba", kind::unexpected_eof }, { "\xe0\xa0", kind::unexpected_eof }, { "\xed\xa0\x80", kind::invalid_data } } ) {
			memory_reader reader{ bytes_of( bytes ) };
			auto chars         = xstd::utf_read_chars( reader );
			const auto got     = chars.next();
			const auto* e      = got ? std::get_if<error::io_error>( &*got ) : nullptr;
			const auto* source = e ? e->source() : nullptr;
			check( source && source->kind() == code && source->as_io_error() == e->code() && !chars.next(), "I/O result classifies malformed value or EOF and retains its source" );
			if ( bytes == "\xe0\xa0" )
				check( source && source->message() == "invalid byte sequence E0 A0 read (unexpected EOF)", "truncated unit diagnostic includes bytes and EOF" );
			if ( bytes == "\xed\xa0\x80" )
				check( e && e->code() == std::errc::illegal_byte_sequence && std::string_view{ e->what() }.find( "ED A0 80" ) != std::string_view::npos, "converting to system_error preserves class and byte context" );
		}

		memory_reader single{ bytes_of( "aи𐍈" ), 2 };
		check( scalar_is( xstd::utf_read_char( single ), 'a' ) && scalar_is( xstd::utf_read_char_raw( single ), U'и' ) && scalar_is( xstd::utf_read_char( single ), U'𐍈' ) && !xstd::utf_read_char( single ),
			   "single-shot UTF-8 decoding (raw and I/O result)" );
	}

	// Independent scalar serialization for constructing valid input and
	// verifying that a parse accounts for every byte in the original order.
	//
	void append_units( std::vector<uint8_t>& out, uint32_t cp, size_t width, bool big = false ) {
		const auto emit = [ & ]( uint32_t unit ) {
			for ( size_t i = 0; i < width; ++i )
				out.push_back( uint8_t( unit >> ( 8 * ( big ? width - 1 - i : i ) ) ) );
		};
		if ( width == 1 ) {
			const size_t n  = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
			const auto lead = std::array{ 0u, 0u, 0xc0u, 0xe0u, 0xf0u }[ n ];
			out.push_back( uint8_t( lead | ( cp >> ( 6 * ( n - 1 ) ) ) ) );
			for ( size_t i = n - 1; i > 0; --i )
				out.push_back( uint8_t( 0x80 | ( ( cp >> ( 6 * ( i - 1 ) ) ) & 0x3f ) ) );
		} else if ( width == 2 && cp >= 0x10000 ) {
			cp -= 0x10000;
			emit( 0xd800 | ( cp >> 10 ) );
			emit( 0xdc00 | ( cp & 0x3ff ) );
		} else {
			emit( cp );
		}
	}

	uint64_t lcg( uint64_t& state ) {
		state = state * 6364136223846793005ull + 1442695040888963407ull;
		return state >> 33;
	}

	std::u32string random_string( uint64_t state, size_t len ) {
		std::u32string text;
		while ( text.size() < len ) {
			const uint32_t cp = uint32_t( lcg( state ) % 0x110000 );
			if ( cp < 0xd800 || cp >= 0xe000 )
				text.push_back( char32_t( cp ) );
		}
		return text;
	}

	template<typename Enc>
	void roundtrip( std::u32string_view text, size_t width, bool big, std::initializer_list<size_t> capacities ) {
		std::vector<uint8_t> encoded;
		for ( uint32_t cp : text )
			append_units( encoded, cp, width, big );
		for ( size_t cap : capacities ) {
			memory_reader reader{ encoded, cap };
			const auto got = xstd::utf_read_chars_raw<Enc>( reader ).fold( std::u32string{}, []( std::u32string acc, const item& value ) {
				if ( const auto* cp = std::get_if<uint32_t>( &value ) )
					acc.push_back( char32_t( *cp ) );
				return acc;
			} );
			check( got == text && reader.position == encoded.size(), "valid scalars round-trip across every buffer size" );
		}
	}

	template<typename Enc>
	void arbitrary_bytes( uint64_t seeds, uint64_t offset, size_t max_len, size_t width, std::initializer_list<size_t> capacities ) {
		for ( uint64_t seed = 0; seed < seeds; ++seed ) {
			uint64_t state = seed + offset;
			std::vector<uint8_t> input( lcg( state ) % max_len );
			for ( auto& b : input )
				b = uint8_t( lcg( state ) );
			for ( size_t cap : capacities ) {
				memory_reader reader{ input, cap };
				std::vector<uint8_t> got;
				for ( const auto& value : xstd::utf_read_chars_raw<Enc>( reader ) ) {
					if ( const auto* cp = std::get_if<uint32_t>( &value ) ) {
						append_units( got, *cp, width );
					} else {
						const auto raw = std::get<error>( value ).as_bytes();
						got.insert( got.end(), raw.begin(), raw.end() );
					}
				}
				check( got == input && reader.position == input.size(), "arbitrary bytes accounted for by scalars and errors" );
			}
		}
	}

	void wide_char_examples() {
		using xstd::utf16be_t;
		using xstd::utf16le_t;
		using xstd::utf32be_t;
		using xstd::utf32le_t;
		expect_chars<utf16be_t>( { 0xdc, 0x00, 0x00, 0x41 }, { bad( { 0xdc, 0x00 } ), scalar( 'A' ) } );
		expect_chars<utf16be_t>( { 0xd8, 0x00, 0x00, 0x41 }, { bad( { 0xd8, 0x00 } ), scalar( 'A' ) }, { 1, 2, 3, 8192 } );
		expect_chars<utf16le_t>( { 0x00, 0xd8 }, { bad( { 0x00, 0xd8 }, kind::unexpected_eof ) } );
		expect_chars<utf16le_t>( { 0x41, 0x00, 0x42 }, { scalar( 'A' ), bad( { 0x42 }, kind::unexpected_eof ) } );
		expect_chars<utf16le_t>( { 0x3e, 0xd8, 0x80, 0xdd }, { scalar( U'🦀' ) } );
		expect_chars<utf16be_t>( { 0xd8, 0x3e, 0xdd, 0x80 }, { scalar( U'🦀' ) }, { 2 } );
		expect_chars<utf32be_t>( { 0x00, 0x00, 0xd8, 0x00, 0x00, 0x00, 0x00, 0x41 }, { bad( { 0x00, 0x00, 0xd8, 0x00 } ), scalar( 'A' ) } );
		expect_chars<utf32le_t>( { 0x00, 0x00, 0x11, 0x00 }, { bad( { 0x00, 0x00, 0x11, 0x00 } ) } );
		expect_chars<utf32le_t>( { 0x41, 0x00, 0x00 }, { bad( { 0x41, 0x00, 0x00 }, kind::unexpected_eof ) } );

		const std::array<uint8_t, 4> utf16{ 0xd8, 0x00, 0x00, 0x41 };
		memory_reader reader{ utf16 };
		const auto malformed = xstd::utf_read_char_raw<xstd::codepoint_cvt<char16_t, true>>( reader );
		check( malformed && std::holds_alternative<error>( *malformed ) && reader.position == 2 && scalar_is( xstd::utf_read_char<utf16be_t>( reader ), 'A' ) && !xstd::utf_read_char<utf16be_t>( reader ),
			   "single-shot foreign UTF-16 leaves a buffered non-low surrogate follower" );

		for ( uint64_t seed = 0; seed < 32; ++seed ) {
			const auto s16 = random_string( seed + 7, 151 );
			roundtrip<utf16le_t>( s16, 2, false, { 1, 2, 3, 7, 8192 } );
			roundtrip<utf16be_t>( s16, 2, true, { 1, 2, 3, 7, 8192 } );
			const auto s32 = random_string( seed + 13, 151 );
			roundtrip<utf32le_t>( s32, 4, false, { 1, 3, 5, 8192 } );
			roundtrip<utf32be_t>( s32, 4, true, { 1, 3, 5, 8192 } );
		}
		arbitrary_bytes<utf16le_t>( 128, 31, 200, 2, { 1, 2, 3, 8192 } );
	}

	template<typename Enc>
	void full_batch_then_fold( std::u32string_view text, size_t width ) {
		std::vector<uint8_t> bytes;
		for ( uint32_t cp : text )
			append_units( bytes, cp, width );
		memory_reader reader{ bytes };
		auto chars = xstd::utf_read_chars_raw<Enc>( reader );
		std::u32string head;
		for ( size_t i = 0; i < 64; ++i ) {
			const auto value = chars.next();
			if ( value && std::holds_alternative<uint32_t>( *value ) )
				head.push_back( char32_t( std::get<uint32_t>( *value ) ) );
		}
		const auto all = chars.fold( std::move( head ), []( std::u32string acc, const item& value ) {
			if ( const auto* cp = std::get_if<uint32_t>( &value ) )
				acc.push_back( char32_t( *cp ) );
			return acc;
		} );
		check( all == text, "fold refills a fully drained lookahead queue" );
	}

	void fold_consumption() {
		std::string text;
		std::u32string scalars;
		for ( size_t i = 0; i < 200; ++i ) {
			const auto c = char( 'a' + i % 26 );
			text.push_back( c );
			scalars.push_back( char32_t( c ) );
		}
		const auto batch_example = std::u32string_view{ scalars }.substr( 0, 100 );
		full_batch_then_fold<char>( batch_example, 1 );
		full_batch_then_fold<xstd::utf16le_t>( batch_example, 2 );
		full_batch_then_fold<xstd::utf32le_t>( batch_example, 4 );

		struct stopped {};
		std::string seen;
		memory_reader reader{ bytes_of( text ) };
		bool unwound = false;
		try {
			xstd::utf_read_chars_raw( reader ).fold( 0, [ & ]( int n, const item& value ) {
				if ( const auto* cp = std::get_if<uint32_t>( &value ) ) {
					seen.push_back( char( *cp ) );
					if ( *cp == 'e' )
						throw stopped{};
				}
				return n + 1;
			} );
		} catch ( const stopped& ) {
			unwound = true;
		}
		const auto rest = xstd::utf_read_chars_raw( reader ).fold( std::string{}, []( std::string acc, const item& value ) {
			if ( const auto* cp = std::get_if<uint32_t>( &value ) )
				acc.push_back( char( *cp ) );
			return acc;
		} );
		check( unwound && seen == "abcde" && rest == std::string_view{ text }.substr( seen.size() ), "fold settles precisely the consumed bytes when a callback throws" );
	}

	using decoder      = xstd::utf8_reader_decoder<memory_reader>;
	using decode_error = xstd::utf8_reader_decoder_error;

	std::string collect_lossy( decoder& dec ) {
		std::string out;
		while ( const auto next = dec.next_lossy() )
			out += std::get<std::string_view>( *next );
		return out;
	}

	template<typename F>
	void all_partitions( size_t remaining, std::vector<size_t>& sizes, F& visit ) {
		if ( remaining == 0 ) {
			visit( sizes );
			return;
		}
		for ( size_t n = 1; n <= remaining; ++n ) {
			sizes.push_back( n );
			all_partitions( remaining - n, sizes, visit );
			sizes.pop_back();
		}
	}

	void lossy_partitions() {
		constexpr std::pair<std::string_view, std::string_view> cases[]{
			{ "hello", "hello" },
			{ "ศไทย中华", "ศไทย中华" },
			{ "Việt Nam", "Việt Nam" },
			{ "Hello\xC2 There\xFF ", "Hello\uFFFD There\uFFFD " },
			{ "Hello\xC0\x80 There", "Hello\uFFFD\uFFFD There" },
			{ "\xE6\x83 Goodbye", "\uFFFD Goodbye" },
			{ "\xF5"
			  "foo\xF5\x80"
			  "bar",
			  "\uFFFDfoo\uFFFD\uFFFDbar" },
			{ "\xF5"
			  "foo\xF5\xC2",
			  "\uFFFDfoo\uFFFD\uFFFD" },
			{ "\xF1"
			  "foo\xF1\x80"
			  "bar\xF1\x80\x80"
			  "baz",
			  "\uFFFDfoo\uFFFDbar\uFFFDbaz" },
			{ "\xF4"
			  "foo\xF4\x80"
			  "bar\xF4\xBF"
			  "baz",
			  "\uFFFDfoo\uFFFDbar\uFFFD\uFFFDbaz" },
			{ "\xF0\x80\x80\x80"
			  "foo\xF0\x90\x80\x80"
			  "bar",
			  "\uFFFD\uFFFD\uFFFD\uFFFDfoo\U00010000bar" },
			{ "\xF0\x90\x80"
			  "foo",
			  "\uFFFDfoo" },
			{ "\xED\xA0\x80"
			  "foo\xED\xBF\xBF"
			  "bar",
			  "\uFFFD\uFFFD\uFFFDfoo\uFFFD\uFFFD\uFFFDbar" },
		};
		std::vector<size_t> sizes;
		for ( const auto& [ text, expected ] : cases ) {
			auto visit = [ & ]( const std::vector<size_t>& chunks ) {
				memory_reader read_all{ bytes_of( text ), 8192, chunks };
				check( decoder::read_to_string_lossy( read_all ) == expected, "read_to_string_lossy over all partitions" );
				memory_reader read_pieces{ bytes_of( text ), 8192, chunks };
				decoder dec{ read_pieces };
				check( collect_lossy( dec ) == expected, "lossy borrowed pieces over all partitions" );
			};
			all_partitions( text.size(), sizes, visit );
		}
	}

	void borrowed_pieces() {
		constexpr std::string_view input = "ab\xf0\x9f\xa6\x80z\xff\xe4\xb8";
		const std::array<size_t, 4> ragged{ 4, 1, 3, 2 };
		memory_reader reader{ bytes_of( input ), 8192, ragged };
		decoder dec{ reader };
		const auto text_piece = [ & ]( std::string_view expected, bool borrowed = false ) {
			const auto next = dec.next_strict();
			const auto* got = next ? std::get_if<std::string_view>( &*next ) : nullptr;
			check( got && *got == expected && ( !borrowed || got->data() == input.data() + reader.position ), "strict text piece is correct and directly borrowed when buffered" );
		};
		const auto error_piece = [ & ]( std::string_view expected ) {
			const auto next = dec.next_strict();
			const auto* e   = next ? std::get_if<decode_error>( &*next ) : nullptr;
			check( e && !e->as_io_error() && std::ranges::equal( e->as_bytes(), bytes_of( expected ) ) && std::get<std::string_view>( e->lossy() ) == "\uFFFD", "strict malformed piece reports borrowed bytes and lossy replacement" );
		};
		text_piece( "ab", true );
		check( reader.position == 0, "strict text view defers reader consumption" );
		text_piece( "🦀" );
		text_piece( "z", true );
		error_piece( "\xff" );
		error_piece( "\xe4\xb8" );
		check( !dec.next_strict() && reader.position == input.size(), "strict decoder flushes held bytes at EOF" );

		constexpr std::string_view interrupted =
			"\xe4"
			"Az";
		memory_reader invalid{ bytes_of( interrupted ), 1 };
		decoder invalid_decoder{ invalid };
		const auto first = invalid_decoder.next_strict();
		check( first && std::holds_alternative<decode_error>( *first ) && std::ranges::equal( std::get<decode_error>( *first ).as_bytes(), bytes_of( "\xe4" ) ) && collect_lossy( invalid_decoder ) == "Az",
			   "a non-continuation is not consumed with an incomplete char" );
	}

	// Independent scalar maximal-subpart parser. Its malformed lengths differ
	// from the read_char API on range errors such as overlongs and surrogates.
	//
	std::pair<bool, size_t> reference_token( std::span<const uint8_t> in ) {
		const uint8_t lead = in.front();
		if ( lead < 0x80 )
			return { true, 1 };
		const size_t need = lead >= 0xc2 && lead <= 0xdf ? 2 : lead >= 0xe0 && lead <= 0xef ? 3 : lead >= 0xf0 && lead <= 0xf4 ? 4 : 1;
		if ( need == 1 )
			return { false, 1 };
		for ( size_t i = 1; i < need; ++i ) {
			const uint8_t lo = i == 1 && lead == 0xe0 ? 0xa0 : i == 1 && lead == 0xf0 ? 0x90 : 0x80;
			const uint8_t hi = i == 1 && lead == 0xed ? 0x9f : i == 1 && lead == 0xf4 ? 0x8f : 0xbf;
			if ( i == in.size() || in[ i ] < lo || in[ i ] > hi )
				return { false, i };
		}
		return { true, need };
	}

	std::string reference_lossy( std::span<const uint8_t> input ) {
		std::string out;
		while ( !input.empty() ) {
			const auto [ valid, n ] = reference_token( input );
			if ( valid )
				out.append( reinterpret_cast<const char*>( input.data() ), n );
			else
				out += "\uFFFD";
			input = input.subspan( n );
		}
		return out;
	}

	bool strict_matches( memory_reader& reader ) {
		auto reference   = reader;
		const auto input = reader.input;
		decoder dec{ reader };
		while ( reference.position < input.size() ) {
			const auto rest             = input.subspan( reference.position );
			const auto [ valid, first ] = reference_token( rest );
			size_t len                  = first;
			size_t buffered             = reference.fill_buf().size();
			size_t held                 = 0;
			if ( valid ) {
				// Completing a character across buffers may also return
				// following text that fits in the four-byte scratch space.
				if ( first > buffered ) {
					do {
						reference.consume( buffered - held );
						held = buffered;
						buffered += reference.fill_buf().size();
					} while ( first > buffered );
					buffered = std::min<size_t>( buffered, 4 );
				}
				while ( len < buffered ) {
					const auto [ next_valid, next_len ] = reference_token( rest.subspan( len ) );
					if ( !next_valid || next_len > buffered - len )
						break;
					len += next_len;
				}
			}

			const auto got = dec.next_strict();
			if ( !got )
				return false;
			const auto expected = rest.first( len );
			if ( valid ) {
				const auto* text = std::get_if<std::string_view>( &*got );
				if ( !text || !std::ranges::equal( bytes_of( *text ), expected ) )
					return false;
			} else {
				const auto* error = std::get_if<decode_error>( &*got );
				if ( !error || error->as_io_error() || !std::ranges::equal( error->as_bytes(), expected ) )
					return false;
			}
			len -= held;
			while ( len != 0 ) {
				const auto consumed = std::min( len, reference.fill_buf().size() );
				reference.consume( consumed );
				len -= consumed;
			}
		}
		return !dec.next_strict() && reader.position == input.size();
	}

	struct rng {
		uint64_t state;
		size_t next( size_t bound ) {
			state ^= state << 13;
			state ^= state >> 7;
			state ^= state << 17;
			return state % bound;
		}
	};

	std::vector<uint8_t> random_text( rng& random, size_t length ) {
		constexpr std::string_view pieces[]{ "a", "text ", "é", "中", "🦀", "\xe4\xb8", "\xf0\x9f", "\xc3", "\xff", "\x80" };
		std::vector<uint8_t> out;
		out.reserve( length + 8 );
		while ( out.size() < length ) {
			if ( random.next( 4 ) == 0 ) {
				out.push_back( uint8_t( random.next( 256 ) ) );
			} else {
				const auto chunk = bytes_of( pieces[ random.next( std::size( pieces ) ) ] );
				out.insert( out.end(), chunk.begin(), chunk.end() );
			}
		}
		return out;
	}

	void random_decoder_comparison() {
		rng random{ 0x9e3779b97f4a7c15ull };
		for ( size_t round = 0; round < 4000; ++round ) {
			const auto text = random_text( random, random.next( 300 ) );
			// The Rust test builds a continuation for its slice-decoder
			// comparison before drawing the BufRead chunk sizes.
			( void ) random_text( random, 6 );
			std::vector<size_t> sizes;
			for ( size_t left = text.size(); left != 0; left -= sizes.back() )
				sizes.push_back( random.next( std::min<size_t>( left, 70 ) ) + 1 );
			memory_reader ragged{ text, 8192, sizes };
			check( strict_matches( ragged ), "ragged strict pieces match the scalar parser" );
			memory_reader lossy{ text, 8192, sizes };
			check( decoder::read_to_string_lossy( lossy ) == reference_lossy( text ), "ragged lossy decode matches scalar parser" );
		}
		random.state = 0x2545f4914f6cdd1dull;
		for ( size_t cap = 1; cap <= 5; ++cap ) {
			for ( size_t round = 0; round < 300; ++round ) {
				const auto text = random_text( random, random.next( 120 ) );
				memory_reader reader{ text, cap };
				check( strict_matches( reader ), "small-buffer strict pieces match scalar parser" );
			}
		}
	}

	struct failing_reader {
		memory_reader inner;
		std::optional<size_t> fail_at;
		std::errc failure;

		std::span<const uint8_t> fill_buf() {
			if ( fail_at == inner.position ) {
				fail_at.reset();
				throw std::system_error( std::make_error_code( failure ) );
			}
			return inner.fill_buf();
		}
		void consume( size_t n ) { inner.consume( n ); }
	};

	bool throws_error( std::errc expected, auto f ) {
		try {
			f();
		} catch ( const std::system_error& e ) {
			return e.code() == expected;
		}
		return false;
	}

	void reader_exceptions() {
		using namespace std::string_view_literals;
		const auto text = bytes_of( "é" );
		failing_reader interrupted{ { text, 1 }, 0, std::errc::interrupted };
		check( scalar_is( xstd::utf_read_chars_raw( interrupted ).next(), U'é' ), "batch reader retries interrupted fills" );
		failing_reader split{ { text, 1 }, 1, std::errc::interrupted };
		check( scalar_is( xstd::utf_read_char_raw( split ), U'é' ), "straddling char retries interrupted fills" );

		failing_reader front{ { text }, 0, std::errc::broken_pipe };
		auto chars              = xstd::utf_read_chars_raw( front );
		const auto first        = chars.next();
		const auto* front_error = first ? std::get_if<error>( &*first ) : nullptr;
		check( front_error && front_error->kind() == kind::io && front_error->as_bytes().empty() && front_error->as_io_error() == std::errc::broken_pipe && scalar_is( chars.next(), U'é' ),
			   "batch I/O error is yielded without consuming any bytes" );

		failing_reader failure{ { text, 1 }, 1, std::errc::broken_pipe };
		const auto single        = xstd::utf_read_char( failure );
		const auto* single_error = single ? std::get_if<error::io_error>( &*single ) : nullptr;
		check( single_error && single_error->code() == std::errc::broken_pipe && single_error->source() && std::ranges::equal( single_error->source()->as_bytes(), text.first( 1 ) ) && failure.inner.position == 1,
			   "single-char UTF-8 I/O error captures the consumed lead byte" );

		for ( const bool utf16 : { true, false } ) {
			const auto units = utf16 ? bytes_of( "\xd8\x00\x00\x41"sv ) : bytes_of( "\x00\x00\x00\x41"sv );
			failing_reader wide{ { units, 1 }, 3, std::errc::broken_pipe };
			const auto got = utf16 ? xstd::utf_read_chars_raw<xstd::utf16be_t>( wide ).next() : xstd::utf_read_chars_raw<xstd::utf32be_t>( wide ).next();
			const auto* e  = got ? std::get_if<error>( &*got ) : nullptr;
			check( e && e->as_io_error() == std::errc::broken_pipe && std::ranges::equal( e->as_bytes(), units.first( 3 ) ), "wide character I/O error captures pending bytes in stream order" );
		}

		failing_reader strict{ { text }, 0, std::errc::broken_pipe };
		xstd::utf8_reader_decoder dec{ strict };
		const auto result        = dec.next_strict();
		const auto* strict_error = result ? std::get_if<decode_error>( &*result ) : nullptr;
		check( strict_error && strict_error->as_io_error() && strict_error->as_io_error()->code() == std::errc::broken_pipe, "strict UTF-8 decoder reports the reader's I/O error as an item" );
		failing_reader all{ { text }, 0, std::errc::broken_pipe };
		check( throws_error( std::errc::broken_pipe, [ & ] { decltype( dec )::read_to_string_lossy( all ); } ), "lossy read-to-end propagates the first I/O error" );
		failing_reader after_prefix{ { text, 1 }, 1, std::errc::broken_pipe };
		check( throws_error( std::errc::broken_pipe, [ & ] { decltype( dec )::read_to_string_lossy( after_prefix ); } ), "lossy read-to-end propagates I/O failure with an incomplete character" );

		failing_reader unretried{ { text, 1 }, 1, std::errc::interrupted };
		xstd::utf8_reader_decoder no_retry{ unretried };
		const auto lossy         = no_retry.next_lossy();
		const auto* io           = lossy ? std::get_if<std::system_error>( &*lossy ) : nullptr;
		const auto resumed       = no_retry.next_lossy();
		const auto* resumed_text = resumed ? std::get_if<std::string_view>( &*resumed ) : nullptr;
		check( io && io->code() == std::errc::interrupted && resumed_text && *resumed_text == "é" && !no_retry.next_lossy(), "lossy chunk decoder reports interrupt without retrying and retains the incomplete character" );
	}

	struct area_buffer : std::streambuf {
		char storage[ 4 ] = { 't', 'e', 'x', 't' };
		int_type underflow() override {
			if ( gptr() )
				return traits_type::eof();
			setg( storage, storage, storage + 4 );
			return traits_type::to_int_type( *gptr() );
		}
	};

	struct unbuffered : std::streambuf {
		std::string_view view = "a🦀z";
		int_type underflow() override { return view.empty() ? traits_type::eof() : traits_type::to_int_type( view.front() ); }
		int_type uflow() override {
			const auto c = underflow();
			if ( !view.empty() )
				view.remove_prefix( 1 );
			return c;
		}
	};

	void streambuf_examples() {
		area_buffer area;
		xstd::streambuf_reader direct{ area };
		const auto buf = direct.fill_buf();
		check( buf.size() == 4 && buf.data() == reinterpret_cast<const uint8_t*>( area.storage ), "streambuf get area is zero-copy" );
		direct.consume( 2 );
		const auto rest = direct.fill_buf();
		check( rest.size() == 2 && rest.data() == buf.data() + 2 && area.sgetc() == 'x', "streambuf consume advances the real get pointer" );

		unbuffered source;
		xstd::streambuf_reader unbuf{ source };
		const auto peek = unbuf.fill_buf();
		check( peek.size() == 1 && peek.front() == 'a' && source.view.size() == 6, "unbuffered fill peeks without consuming" );
		auto chars = xstd::utf_read_chars_raw( unbuf );
		check( scalar_is( chars.next(), 'a' ) && scalar_is( chars.next(), U'🦀' ) && scalar_is( chars.next(), 'z' ) && !chars.next(), "strict char range decodes an unbuffered streambuf" );

		unbuffered dynamic;
		dynamic.view           = "ABcd АБвгд UV";
		std::streambuf& erased = dynamic;
		xstd::streambuf_reader reader{ erased };
		std::u32string text;
		for ( const auto& item : xstd::utf_read_chars_raw( reader ) ) {
			if ( const auto* cp = std::get_if<uint32_t>( &item ) )
				text.push_back( char32_t( *cp ) );
		}
		check( text == U"ABcd АБвгд UV", "read valid Unicode through a dynamic buffered reader" );
	}
}

int main() {
	utf8_char_examples();
	wide_char_examples();
	fold_consumption();
	for ( uint64_t seed = 0; seed < 64; ++seed )
		roundtrip<char>( random_string( seed + 1, 199 ), 1, false, { 1, 2, 3, 7, 64, 8192 } );
	arbitrary_bytes<char>( 256, 99, 300, 1, { 1, 3, 8192 } );
	lossy_partitions();
	borrowed_pieces();
	random_decoder_comparison();
	reader_exceptions();
	streambuf_examples();
	return failures != 0;
}
