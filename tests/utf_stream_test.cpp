#include <xstd/utf_stream.hpp>
#include <xstd/grapheme.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace {
	using bytes   = std::span<const uint8_t>;
	using units16 = std::span<const char16_t>;
	using units32 = std::span<const char32_t>;
	using decoded = std::pair<std::string, std::optional<uint32_t>>;
	using namespace std::string_view_literals;

	size_t failures = 0;

	void check( bool ok, const char* what ) {
		if ( !ok && failures++ < 20 )
			std::fprintf( stderr, "FAIL %s\n", what );
	}

	bytes as_bytes( std::string_view s ) { return { reinterpret_cast<const uint8_t*>( s.data() ), s.size() }; }

	std::string_view as_text( bytes b ) { return { reinterpret_cast<const char*>( b.data() ), b.size() }; }

	bool equal( bytes a, bytes b ) { return std::equal( a.begin(), a.end(), b.begin(), b.end() ); }

	struct xorshift {
		uint64_t seed;
		size_t operator()( size_t bound ) {
			seed ^= seed << 13;
			seed ^= seed >> 7;
			seed ^= seed << 17;
			return size_t( seed % bound );
		}
	};
	xorshift rng( uint64_t seed ) { return { seed }; }

	struct scalar_step {
		size_t valid, malformed;
		uint32_t scalar = 0;
	};

	// Scalar RFC 3629 oracle, independent of both the vector tables and DFA.
	// Returns a character, the length of one maximal subpart, or zero when
	// the bytes end while still a prefix of a well-formed character.
	//
	scalar_step reference_one( bytes b ) {
		const uint8_t first = b.front();
		if ( first < 0x80 )
			return { 1, 0, first };
		if ( first < 0xc2 || first > 0xf4 )
			return { 0, 1 };
		const size_t count = first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
		uint32_t cp        = first & ( 0x7f >> count );
		for ( size_t i = 1; i < count; ++i ) {
			if ( i == b.size() )
				return { 0, 0 };
			const uint8_t x = b[ i ];
			if ( x < 0x80 || x > 0xbf )
				return { 0, i };
			if ( i == 1 && ( ( first == 0xe0 && x < 0xa0 ) || ( first == 0xed && x >= 0xa0 ) || ( first == 0xf0 && x < 0x90 ) || ( first == 0xf4 && x >= 0x90 ) ) )
				return { 0, 1 };
			cp = ( cp << 6 ) | ( x & 0x3f );
		}
		return { count, 0, cp };
	}

	std::pair<size_t, size_t> reference_prefix( bytes b ) {
		for ( size_t i = 0; i < b.size(); ) {
			auto s = reference_one( b.subspan( i ) );
			if ( s.valid == 0 )
				return { i, s.malformed };
			i += s.valid;
		}
		return { b.size(), 0 };
	}

	std::string reference_lossy8( bytes b ) {
		std::string out;
		while ( !b.empty() ) {
			auto s = reference_one( b );
			if ( s.valid ) {
				out += as_text( b.first( s.valid ) );
				b = b.subspan( s.valid );
			} else {
				out += "\xef\xbf\xbd";
				b = b.subspan( s.malformed ? s.malformed : b.size() );
			}
		}
		return out;
	}

	void append_scalar( std::string& out, uint32_t cp ) {
		constexpr std::array<uint8_t, 4> leads{ 0, 0xc0, 0xe0, 0xf0 };
		const int tail = cp < 0x80 ? 0 : cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
		out.push_back( char( leads[ tail ] | ( cp >> ( 6 * tail ) ) ) );
		for ( int i = tail - 1; i >= 0; --i )
			out.push_back( char( 0x80 | ( ( cp >> ( 6 * i ) ) & 0x3f ) ) );
	}

	constexpr std::array<uint8_t, 25> EDGES{
		0x00, 0x41, 0x7f, 0x80, 0x8f, 0x90, 0x9f, 0xa0, 0xbf, 0xc0, 0xc1, 0xc2, 0xdf, 0xe0, 0xe1, 0xec, 0xed, 0xee, 0xef, 0xf0, 0xf1, 0xf3, 0xf4, 0xf5, 0xff,
	};

	void check_prefixes( bytes input ) {
		const auto [ valid, malformed ] = reference_prefix( input );
		const auto expected             = as_text( input.first( valid ) );
		const auto [ run, error ]       = xstd::utf8_valid_run( input );
		check( run == expected && error == malformed, "valid run and maximal-subpart length" );
		check( xstd::utf8_valid_prefix( input ) == expected, "valid prefix" );
		const auto control    = std::find_if( input.begin(), input.end(), []( uint8_t b ) { return b < 0x20 || b == 0x7f; } );
		const size_t text_len = reference_prefix( input.first( control - input.begin() ) ).first;
		check( xstd::utf8_valid_text_prefix( input ) == as_text( input.first( text_len ) ), "valid text prefix before C0 or DEL" );
	}

	void validation() {
		check( xstd::utf8_valid_run( "\xc2\x85\xff"sv ) == std::pair{ "\xc2\x85"sv, size_t( 1 ) }, "string-view valid run" );
		check( xstd::utf8_valid_text_prefix( "\xc2\x85\x7f"sv ) == "\xc2\x85", "C1 is text but DEL is not" );
		check( xstd::utf8_valid_prefix( "ab\xe4\xb8"sv ) == "ab", "string-view cut-off prefix" );

		for ( unsigned a = 0; a != 256; ++a ) {
			for ( unsigned b = 0; b != 256; ++b )
				check_prefixes( std::array{ uint8_t( a ), uint8_t( b ) } );
		}

		constexpr std::array<std::pair<size_t, std::string_view>, 5> lanes{ {
			{ 0, "" },
			{ 13, "中🙂" },
			{ 30, "é中" },
			{ 61, "xé" },
			{ 77, "é" },
		} };
		std::array<uint8_t, 100> buffer;
		for ( uint8_t a : EDGES )
			for ( uint8_t b : EDGES )
				for ( uint8_t c : EDGES )
					for ( uint8_t d : EDGES ) {
						for ( auto [ offset, tail ] : lanes ) {
							std::fill_n( buffer.begin(), offset, uint8_t( 'a' ) );
							buffer[ offset ]     = a;
							buffer[ offset + 1 ] = b;
							buffer[ offset + 2 ] = c;
							buffer[ offset + 3 ] = d;
							auto end             = std::copy( tail.begin(), tail.end(), buffer.begin() + offset + 4 );
							std::fill( end, buffer.end(), uint8_t( 'z' ) );
							check_prefixes( buffer );
							check_prefixes( bytes{ buffer }.first( offset + 3 ) );
						}
					}

		constexpr std::array pieces{
			"a"sv, "hello "sv, "é"sv, "中文字"sv, "🙂"sv, "\u0301"sv, "\r\n"sv, "\x1b[31m"sv, "\u0085"sv, "\U0010ffff"sv, "\ud7ff"sv, "\ue000"sv,
		};
		auto next = rng( 0x9e3779b97f4a7c15ull );
		for ( size_t i = 0; i != 300; ++i ) {
			std::string text;
			for ( size_t j = 0; j != 40; ++j ) {
				if ( const size_t n = next( 30 ) )
					text += pieces[ n % pieces.size() ];
				else
					text.push_back( char( 0x80 | next( 0x80 ) ) );
			}
			for ( size_t end = 0; end <= text.size(); ++end )
				check_prefixes( as_bytes( text ).first( end ) );
		}
	}

	void byte_decoder() {
		auto next = rng( 0x2545f4914f6cdd1dull );
		constexpr std::array<uint8_t, 14> picks{ 0x80, 0x8f, 0x9f, 0xbf, 0xc2, 0xdf, 0xe0, 0xe4, 0xed, 0xef, 0xf0, 0xf4, 0xf5, 0xff };
		for ( size_t i = 0; i != 2000; ++i ) {
			std::array<uint8_t, 24> storage;
			auto input = std::span{ storage }.first( next( storage.size() ) );
			for ( auto& b : input )
				b = next( 4 ) == 0 ? uint8_t( next( 0x80 ) ) : picks[ next( picks.size() ) ];
			xstd::utf8_decoder decoder;
			std::string out;
			for ( uint8_t b : input ) {
				for ( ;; ) {
					const bool pending = decoder.is_pending();
					auto step          = decoder.push( b );
					switch ( step.kind ) {
						case xstd::utf8_step::kind_t::character: append_scalar( out, step.value ); break;
						case xstd::utf8_step::kind_t::pending: break;
						case xstd::utf8_step::kind_t::reject:
							out += xstd::utf8_replacement_character;
							if ( pending )
								continue;
							break;
					}
					break;
				}
			}
			if ( decoder.abandon() )
				out += xstd::utf8_replacement_character;
			check( out == reference_lossy8( input ), "byte decoder replaces maximal subparts" );
		}
	}

	void wide_and_plain_prefix() {
		constexpr std::array pieces{ "中"sv, "文"sv, "："sv, "。"sv, "가"sv, "ｱ"sv, "Ａ"sv, "ひ"sv, "a"sv, "é"sv, "…"sv, "🙂"sv, "\u302a"sv, "\u3000"sv };
		constexpr std::array bad{ "\xe4\xb8"sv, "\xe0\x80\x80"sv, "\xed\xa0\x80"sv };
		auto next = rng( 0x123456789abcdef1ull );
		uint16_t points[ xstd::utf8_wide_run_max ];
		for ( size_t round = 0; round != 5000; ++round ) {
			std::string text;
			for ( size_t len = next( 24 ); len != 0; --len )
				text += pieces[ next( pieces.size() ) ];
			if ( next( 4 ) == 0 ) {
				const size_t at = next( text.size() + 1 );
				text.insert( at, bad[ next( bad.size() ) ] );
			}
			std::array<uint16_t, xstd::utf8_wide_run_max> want;
			size_t n = 0;
			for ( auto b = as_bytes( text ); !b.empty() && n != want.size(); b = b.subspan( 3 ) ) {
				auto s = reference_one( b );
				if ( s.valid != 3 || xstd::simple_width( s.scalar ) != 2 )
					break;
				want[ n++ ] = uint16_t( s.scalar );
			}
			const size_t used = xstd::utf8_wide_run( as_bytes( text ), points );
			check( n == used && std::equal( want.begin(), want.begin() + n, points ), "wide run stops at the first other scalar" );
		}

		for ( size_t len = 0; len != 80; ++len ) {
			std::string text( len, 'a' );
			for ( size_t at = 0; at < len; ++at ) {
				for ( unsigned b = 0; b != 256; ++b ) {
					text[ at ] = char( b );
					check( xstd::utf_plain_prefix( std::string_view{ text } ) == ( b < 0x20 || b > 0x7e ? at : len ), "plain prefix stops at the first other byte" );
				}
				text[ at ] = 'a';
			}
			check( xstd::utf_plain_prefix( std::string_view{ text } ) == len, "plain text occupies the entire input" );
		}
	}

	template<typename F>
	void all_partitions( size_t n, F&& f ) {
		std::vector<size_t> chunks;
		chunks.reserve( n );
		for ( size_t cuts = 0; cuts != ( size_t( 1 ) << ( n - 1 ) ); ++cuts ) {
			chunks.clear();
			size_t len = 1;
			for ( size_t at = 0; at < n - 1; ++at ) {
				if ( ( cuts >> at ) & 1 ) {
					chunks.push_back( len );
					len = 0;
				}
				++len;
			}
			chunks.push_back( len );
			f( std::span<const size_t>{ chunks } );
		}
	}

	std::string string_from_decode( bytes input ) {
		std::string out;
		for ( ;; ) {
			auto result = xstd::utf8_decode( input );
			if ( auto text = std::get_if<std::string_view>( &result ) ) {
				out += *text;
				return out;
			}
			const auto& error = std::get<xstd::utf8_decode_error>( result );
			out += error.valid_prefix;
			out += xstd::utf8_replacement_character;
			if ( error.kind == xstd::utf8_decode_error::kind_t::incomplete )
				return out;
			if ( error.remaining_input.size() >= input.size() ) {
				check( false, "decode error does not advance the input" );
				return out;
			}
			input = error.remaining_input;
		}
	}

	std::string feed_lossy( bytes input, std::span<const size_t> chunks, bool empty_between = false ) {
		std::string out;
		{
			xstd::utf8_lossy_decoder decoder{ [ & ]( std::string_view text ) { out += text; } };
			for ( size_t count : chunks ) {
				decoder.feed( input.first( count ) );
				if ( empty_between )
					decoder.feed( {} );
				input = input.subspan( count );
			}
		}
		return out;
	}

	void decode_cases() {
		for ( auto text : { "hello"sv, "ศไทย中华Việt Nam"sv, "eé€\U00010000"sv, "\xc2\x80"sv, "\xdf\xbf"sv, "\xe0\xa0\x80"sv, "\xed\x9f\xbf"sv, "\xee\x80\x80"sv, "\xef\xbf\xbf"sv, "\xf0\x90\x80\x80"sv, "\xf4\x8f\xbf\xbf"sv } ) {
			auto result = xstd::utf8_decode( as_bytes( text ) );
			auto valid  = std::get_if<std::string_view>( &result );
			check( valid && *valid == text && valid->data() == text.data(), "decode returns the input's well-formed bytes without copying" );
		}
		for ( auto text : { "hello\xff"sv, "\x80"sv,     "\xc0"sv,         "\xc0\x10"sv,     "\xe0"sv,         "\xe0\x10"sv,         "\xe0\xff\x10"sv,     "\xf0"sv,         "\xf0\x10"sv,    "\xf0\xff\x10"sv, "\xf0\xff\xff\x10"sv,
							"\xc0\x80"sv,  "\xc0\xae"sv, "\xe0\x80\x80"sv, "\xe0\x80\xaf"sv, "\xe0\x81\x81"sv, "\xf0\x82\x82\xac"sv, "\xf4\x90\x80\x80"sv, "\xed\xa0\x80"sv, "\xed\xbf\xbf"sv } ) {
			check( std::holds_alternative<xstd::utf8_decode_error>( xstd::utf8_decode( as_bytes( text ) ) ), "decode rejects malformed or truncated input" );
		}

		constexpr std::pair<std::string_view, std::string_view> examples[]{
			{ "hello", "hello" },
			{ "\xe0\xb8\xa8\xe0\xb9\x84\xe0\xb8\x97\xe0\xb8\xa2\xe4\xb8\xad\xe5\x8d\x8e", "ศไทย中华" },
			{ "Vi\xe1\xbb\x87t Nam", "Việt Nam" },
			{ "Hello\xc2 There\xff ", "Hello\ufffd There\ufffd " },
			{ "Hello\xc0\x80 There", "Hello\ufffd\ufffd There" },
			{ "\xe6\x83 Goodbye", "\ufffd Goodbye" },
			{ "\xf5"
			  "foo\xf5\x80"
			  "bar",
			  "\ufffdfoo\ufffd\ufffdbar" },
			{ "\xf5"
			  "foo\xf5\xc2",
			  "\ufffdfoo\ufffd\ufffd" },
			{ "\xf1"
			  "foo\xf1\x80"
			  "bar\xf1\x80\x80"
			  "baz",
			  "\ufffdfoo\ufffdbar\ufffdbaz" },
			{ "\xf4"
			  "foo\xf4\x80"
			  "bar\xf4\xbf"
			  "baz",
			  "\ufffdfoo\ufffdbar\ufffd\ufffdbaz" },
			{ "\xf0\x80\x80\x80"
			  "foo\xf0\x90\x80\x80"
			  "bar",
			  "\ufffd\ufffd\ufffd\ufffdfoo\U00010000bar" },
			{ "\xf0\x90\x80"
			  "foo",
			  "\ufffdfoo" },
			{ "\xed\xa0\x80"
			  "foo\xed\xbf\xbf"
			  "bar",
			  "\ufffd\ufffd\ufffdfoo\ufffd\ufffd\ufffdbar" },
		};
		for ( auto [ input, want ] : examples ) {
			check( string_from_decode( as_bytes( input ) ) == want, "decode's published lossy examples" );
			all_partitions( input.size(), [ & ]( std::span<const size_t> chunks ) { check( feed_lossy( as_bytes( input ), chunks ) == want, "lossy byte decoder at every partition" ); } );
		}

		auto first = xstd::utf8_decode( as_bytes( "ab\xf0\x9f" ) );
		if ( auto error = std::get_if<xstd::utf8_decode_error>( &first ) ) {
			check( error->kind == xstd::utf8_decode_error::kind_t::incomplete && error->valid_prefix == "ab", "decode returns incomplete suffix after text" );
			auto& held = error->incomplete_suffix;
			check( !held.try_complete( as_bytes( "\xa6" ) ), "completion needs another chunk" );
			const auto completion = held.try_complete( as_bytes( "\x80z" ) );
			check( completion && std::get_if<std::string_view>( &completion->first ) && std::get<std::string_view>( completion->first ) == "🦀" && as_text( completion->second ) == "z" && held.is_empty(),
				   "completion returns the character and the trailing bytes" );
		} else {
			check( false, "truncated emoji is incomplete" );
		}
		xstd::utf8_incomplete held{ as_bytes( "\xe4" ) };
		const auto rejected = held.try_complete( as_bytes( "Az" ) );
		check( rejected && std::get_if<bytes>( &rejected->first ) && as_text( std::get<bytes>( rejected->first ) ) == "\xe4" && as_text( rejected->second ) == "Az", "completion preserves the rejecting byte for the next decode" );

		held              = xstd::utf8_incomplete{ as_bytes( "\xe4\xb8" ) };
		const auto filled = held.try_complete( as_bytes( "\xad!next" ) );
		check( filled && std::get_if<std::string_view>( &filled->first ) && std::get<std::string_view>( filled->first ) == "中!" && as_text( filled->second ) == "next" && held.is_empty(),
			   "completion decodes all valid bytes that fill the buffer" );

		held                    = xstd::utf8_incomplete{ as_bytes( "a\xff" ) };
		const auto short_prefix = held.try_complete( as_bytes( "bc" ) );
		check( short_prefix && std::get_if<std::string_view>( &short_prefix->first ) && std::get<std::string_view>( short_prefix->first ) == "a" && as_text( short_prefix->second ) == "bc" && held.is_empty(),
			   "a hand-built buffer ending after its valid prefix consumes no new input" );

		std::string out;
		{
			xstd::utf8_lossy_decoder decoder{ [ & ]( std::string_view text ) { out += text; } };
			decoder.feed( as_bytes( "ok\xe4\xb8" ) );
			check( out == "ok", "lossy byte decoder holds a truncated sequence until more input or destruction" );
		}
		check( out == "ok\ufffd", "lossy byte decoder flushes a cut-off character in its destructor" );

		out.clear();
		auto append        = [ & ]( std::string_view text ) { out += text; };
		using decoder_type = xstd::utf8_lossy_decoder<decltype( append )>;
		{
			// Like Rust's mem::forget, release the storage without invoking
			// the destructor that flushes the incomplete character.
			//
			alignas( decoder_type ) std::byte storage[ sizeof( decoder_type ) ];
			auto* decoder = new ( storage ) decoder_type{ append };
			decoder->feed( as_bytes( "ok\xe4" ) );
		}
		check( out == "ok", "a lossy decoder whose destructor is skipped does not flush" );
	}

	// Compare each error's slices (including their borrowed addresses), then
	// try completing any cut-off suffix two bytes at a time.
	//
	void check_decode( bytes input, bytes next ) {
		for ( ;; ) {
			const auto [ valid, malformed ] = reference_prefix( input );
			auto result                     = xstd::utf8_decode( input );
			if ( valid == input.size() ) {
				auto text = std::get_if<std::string_view>( &result );
				check( text && *text == as_text( input ), "decode remainder is well-formed" );
				return;
			}
			auto error = std::get_if<xstd::utf8_decode_error>( &result );
			check( error && error->valid_prefix == as_text( input.first( valid ) ) && error->valid_prefix.data() == as_text( input ).data(), "decode identifies the borrowed valid prefix before an error" );
			if ( !error )
				return;
			auto rest = input.subspan( valid );
			if ( malformed ) {
				check( error->kind == xstd::utf8_decode_error::kind_t::invalid && equal( error->invalid_sequence, rest.first( malformed ) ) && error->invalid_sequence.data() == rest.data() &&
						   equal( error->remaining_input, rest.subspan( malformed ) ) && error->remaining_input.data() == rest.data() + malformed,
					   "decode identifies the borrowed maximal subpart and remaining input" );
				input = rest.subspan( malformed );
				continue;
			}
			auto& incomplete = error->incomplete_suffix;
			check( error->kind == xstd::utf8_decode_error::kind_t::incomplete && equal( incomplete.bytes(), rest ), "decode saves precisely the truncated suffix" );
			std::array<uint8_t, 4> buffer;
			std::copy( rest.begin(), rest.end(), buffer.begin() );
			size_t held = rest.size();
			while ( !next.empty() ) {
				auto chunk          = next.first( std::min<size_t>( 2, next.size() ) );
				next                = next.subspan( chunk.size() );
				const size_t copied = std::min( chunk.size(), buffer.size() - held );
				std::copy_n( chunk.begin(), copied, buffer.begin() + held );
				auto spliced               = bytes{ buffer }.first( held + copied );
				const auto [ prefix, bad ] = reference_prefix( spliced );
				auto completion            = incomplete.try_complete( chunk );
				if ( prefix || bad ) {
					const auto used = prefix ? prefix : bad;
					bool correct    = completion && equal( completion->second, chunk.subspan( used - held ) );
					if ( correct && prefix ) {
						auto text = std::get_if<std::string_view>( &completion->first );
						correct   = text && *text == as_text( spliced.first( used ) );
					} else if ( correct ) {
						auto sequence = std::get_if<bytes>( &completion->first );
						correct       = sequence && equal( *sequence, spliced.first( used ) );
					}
					check( correct, "completion agrees with scalar decode of spliced bytes" );
					return;
				}
				held += copied;
				check( !completion, "completion keeps a suffix that is still cut off" );
			}
			return;
		}
	}

	template<typename F>
	std::string random_text( F& next, size_t len ) {
		constexpr std::array pieces{ "a"sv, "text "sv, "é"sv, "中"sv, "🦀"sv, "\xe4\xb8"sv, "\xf0\x9f"sv, "\xc3"sv, "\xff"sv, "\x80"sv };
		std::string out;
		out.reserve( len + 8 );
		while ( out.size() < len ) {
			if ( next( 4 ) == 0 )
				out.push_back( char( next( 256 ) ) );
			else
				out += pieces[ next( pieces.size() ) ];
		}
		return out;
	}

	void differential_decode() {
		constexpr std::array<std::pair<size_t, std::string_view>, 7> lanes{ {
			{ 0, "" },
			{ 13, "中🙂" },
			{ 30, "é" },
			{ 31, "" },
			{ 33, "xé" },
			{ 61, "é中" },
			{ 77, "" },
		} };
		std::string buffer;
		buffer.reserve( 100 );
		for ( uint8_t a : EDGES )
			for ( uint8_t b : EDGES )
				for ( uint8_t c : EDGES ) {
					const std::array<uint8_t, 5> more{ c, b, a, 0x80, 0xbf };
					for ( auto [ offset, tail ] : lanes ) {
						buffer.assign( offset, 'a' );
						buffer.push_back( char( a ) );
						buffer.push_back( char( b ) );
						buffer.push_back( char( c ) );
						buffer += tail;
						check_decode( as_bytes( buffer ), more );
						buffer.resize( 100, 'z' );
						check_decode( as_bytes( buffer ), {} );
					}
				}

		auto next = rng( 0x9e3779b97f4a7c15ull );
		for ( size_t i = 0; i != 4000; ++i ) {
			auto text = random_text( next, next( 300 ) );
			auto more = random_text( next, 6 );
			check_decode( as_bytes( text ), as_bytes( more ) );
			const auto want = reference_lossy8( as_bytes( text ) );
			check( string_from_decode( as_bytes( text ) ) == want, "random malformed text decoded lossily" );
			std::vector<size_t> chunks;
			for ( size_t left = text.size(); left != 0; ) {
				const size_t count = 1 + next( std::min<size_t>( left, 70 ) );
				chunks.push_back( count );
				left -= count;
			}
			check( feed_lossy( as_bytes( text ), chunks, true ) == want, "random byte chunks including empty chunks decoded lossily" );
		}
	}

	bool scalar( uint32_t cp ) { return cp <= 0x10ffff && !( 0xd800 <= cp && cp <= 0xdfff ); }

	std::pair<uint32_t, size_t> reference_one16( units16 units ) {
		const uint32_t first = units.front();
		if ( 0xd800 <= first && first < 0xdc00 && units.size() > 1 ) {
			const uint32_t second = units[ 1 ];
			if ( 0xdc00 <= second && second < 0xe000 )
				return { 0x10000 + ( first - 0xd800 ) * 0x400 + ( second - 0xdc00 ), 2 };
		}
		return { first, 1 };
	}

	template<bool Lossy, typename Unit>
	decoded reference_encode( std::span<const Unit> units ) {
		std::string out;
		while ( !units.empty() ) {
			uint32_t cp;
			if constexpr ( sizeof( Unit ) == 2 ) {
				auto [ u, n ] = reference_one16( units );
				cp            = u;
				units         = units.subspan( n );
			} else {
				cp    = units.front();
				units = units.subspan( 1 );
			}
			if ( !scalar( cp ) ) {
				if constexpr ( !Lossy )
					return { std::move( out ), cp };
				cp = 0xfffd;
			}
			append_scalar( out, cp );
		}
		return { std::move( out ), std::nullopt };
	}

	template<typename Enc>
	using encoder_units = std::span<const typename xstd::utf8_encoder<Enc>::char_type>;

	template<typename Enc>
	std::string lossy_encode( encoder_units<Enc> units, std::span<const size_t> chunks ) {
		std::string out;
		auto append = [ & ]( std::string_view s ) { out += s; };
		{
			xstd::utf8_lossy_encoder<Enc, decltype( append )> encoder{ append };
			for ( size_t i = 0; !units.empty(); ++i ) {
				const size_t n = std::min( chunks[ i % chunks.size() ], units.size() );
				encoder.feed( units.first( n ) );
				units = units.subspan( n );
			}
		}
		return out;
	}

	template<typename Enc>
	decoded strict_encode( encoder_units<Enc> units, std::span<const size_t> chunks, size_t capacity ) {
		xstd::utf8_encoder<Enc> encoder;
		std::vector<char> buffer( capacity );
		std::string out;
		for ( size_t i = 0; !units.empty(); ++i ) {
			const size_t n = std::min( chunks[ i % chunks.size() ], units.size() );
			for ( auto chunk = units.first( n ); !chunk.empty(); ) {
				const size_t before = chunk.size();
				auto result         = encoder.encode( chunk, buffer );
				if ( const auto* error = std::get_if<xstd::utf8_encode_error>( &result ) )
					return { std::move( out ), error->unit() };
				out += std::get<std::string_view>( result );
				if ( chunk.size() == before ) {
					check( false, "strict encoding does not advance despite fitting a scalar" );
					return { std::move( out ), std::nullopt };
				}
			}
			units = units.subspan( n );
		}
		if ( auto error = encoder.finish() )
			return { std::move( out ), error->unit() };
		return { std::move( out ), std::nullopt };
	}

	template<typename F>
	std::vector<char16_t> random16( F& next, size_t len ) {
		constexpr std::array<char16_t, 12> picks{ 0x41, 0x7f, 0x80, 0x7ff, 0x800, 0x4e2d, 0xd7ff, 0xe000, 0xffff, 0xd83e, 0xdd80, 0xdbff };
		std::vector<char16_t> out( len );
		for ( auto& u : out ) {
			const size_t n = next( 8 );
			if ( n <= 3 )
				u = char16_t( 'a' + next( 26 ) );
			else if ( n == 4 )
				u = char16_t( 0x4e00 + next( 0x5000 ) );
			else
				u = picks[ next( picks.size() ) ];
		}
		return out;
	}

	template<typename Unit>
	std::vector<Unit> swapped( std::span<const Unit> units ) {
		std::vector<Unit> out;
		out.reserve( units.size() );
		for ( uint32_t u : units ) {
			if constexpr ( sizeof( Unit ) == 2 )
				out.push_back( Unit( ( u >> 8 ) | ( u << 8 ) ) );
			else
				out.push_back( Unit( ( u << 24 ) | ( ( u & 0xff00 ) << 8 ) | ( ( u & 0xff0000 ) >> 8 ) | ( u >> 24 ) ) );
		}
		return out;
	}

	void utf16_encoding() {
		const std::initializer_list<char16_t> cases[]{
			{ 0x61, 0xd83e, 0xdd80, 0x62 },
			{ 0xd83e },
			{ 0xdd80, 0xd83e },
			{ 0xd83e, 0xd83e, 0xdd80 },
			{ 0xd83e, 0x61, 0xdd80 },
			{ 0x4e2d, 0xd800, 0xdc00, 0xdbff, 0xdfff },
			{ 0xe9, 0xdc00, 0xdc00, 0xd800 },
			{ 0xd800, 0xd800, 0xd800 },
			{ 0x80, 0x800, 0xffff, 0xd800, 0xdfff },
		};
		for ( units16 units : cases ) {
			const auto lossy  = reference_encode<true>( units ).first;
			const auto strict = reference_encode<false>( units );
			all_partitions( units.size(), [ & ]( std::span<const size_t> chunks ) {
				check( lossy_encode<char16_t>( units, chunks ) == lossy, "lossy UTF-16 encoding at every partition" );
				check( strict_encode<char16_t>( units, chunks, 4 ) == strict, "strict UTF-16 encoding at every partition" );
			} );
		}

		constexpr std::array<size_t, 11> lengths{ 1, 31, 32, 33, 63, 64, 65, 4095, 4096, 4097, 9000 };
		constexpr std::array<size_t, 6> capacities{ 4, 5, 7, 64, 100, 1 << 16 };
		auto next = rng( 0x9e3779b97f4a7c15ull );
		for ( size_t round = 0; round != 300; ++round ) {
			const auto units = random16( next, lengths[ round % lengths.size() ] + next( 40 ) );
			std::array<size_t, 4> chunks;
			for ( auto& n : chunks )
				n = next( 5000 ) + 1;
			check( lossy_encode<char16_t>( units, chunks ) == reference_encode<true>( units16{ units } ).first, "random UTF-16 lossy across input and output blocks" );
			check( strict_encode<char16_t>( units, chunks, capacities[ round % capacities.size() ] ) == reference_encode<false>( units16{ units } ), "random UTF-16 strict across input and output blocks" );
		}

		const std::initializer_list<char16_t> defects[]{ { 0xd800 }, { 0xdc00 }, { 0xd800, 0x41 }, { 0xd83e, 0xdd80 } };
		for ( size_t len : { 31, 32, 33, 64, 65, 100 } ) {
			for ( size_t at = 0; at != len; ++at ) {
				for ( auto defect : defects ) {
					std::vector<char16_t> units( len, u'中' );
					std::copy_n( defect.begin(), std::min( defect.size(), len - at ), units.begin() + at );
					check( lossy_encode<char16_t>( units, std::array{ len } ) == reference_encode<true>( units16{ units } ).first, "lossy UTF-16 surrogate at every SIMD lane" );
					check( strict_encode<char16_t>( units, std::array{ len }, 1 << 12 ) == reference_encode<false>( units16{ units } ), "strict UTF-16 surrogate at every SIMD lane" );
				}
			}
		}

		next = rng( 7 );
		for ( size_t len : { 5, 40, 5000 } ) {
			const auto units   = random16( next, len );
			const auto foreign = swapped( units16{ units } );
			const auto& be     = std::endian::native == std::endian::little ? foreign : units;
			const auto& le     = std::endian::native == std::endian::little ? units : foreign;
			const auto want    = reference_encode<true>( units16{ units } ).first;
			check( lossy_encode<xstd::utf16be_t>( be, std::array{ len } ) == want && lossy_encode<xstd::utf16le_t>( le, std::array{ len } ) == want, "byte-swapped UTF-16 encodes like native" );
		}
	}

	template<typename Result>
	bool is_text( const Result& result, std::string_view want ) {
		const auto* text = std::get_if<std::string_view>( &result );
		return text && *text == want;
	}

	template<typename Result>
	bool is_error( const Result& result, uint32_t want ) {
		const auto* error = std::get_if<xstd::utf8_encode_error>( &result );
		return error && error->unit() == want;
	}

	void encoder_state() {
		std::array<char, 16> out;
		xstd::utf8_encoder<char16_t> encoder;
		const std::array<char16_t, 4> invalid{ 0x61, 0x62, 0xdc00, 0x63 };
		units16 input = invalid;
		check( is_text( encoder.encode( input, out ), "ab" ) && input.size() == 2, "strict encoding stops before the first invalid unit" );
		check( is_error( encoder.encode( input, out ), 0xdc00 ) && input.size() == 1, "strict encoding reports and consumes the invalid unit" );
		check( is_text( encoder.encode( input, out ), "c" ) && input.empty(), "strict encoding resumes after an invalid unit" );

		constexpr auto units = u"a🦀中"sv;
		input                = units;
		auto room            = std::span{ out }.first<3>();
		check( is_text( encoder.encode( input, room ), "a" ), "UTF-16 stops before a pair too large for the output" );
		check( is_text( encoder.encode( input, room ), "" ) && input.size() == 3, "a full output leaves both halves of a pair unread" );
		check( is_text( encoder.encode( input, std::span{ out }.first<4>() ), "🦀" ), "UTF-16 retries a pair with more room" );
		check( encoder.encode_lossy( input, out ) == "中" && !encoder.is_pending() && input.empty(), "UTF-16 completes the remaining text" );

		const std::array<char16_t, 2> cut{ 0x61, 0xd83e };
		input = units16{ cut }.last( 1 );
		check( is_text( encoder.encode( input, out ), "" ) && input.empty() && encoder.is_pending(), "strict encoding holds a final high surrogate" );
		auto error = encoder.finish();
		check( error && error->unit() == 0xd83e && !encoder.finish(), "finish reports and clears the pending high surrogate" );

		input = units16{ cut }.last( 1 );
		encoder.encode( input, out );
		const std::array<char16_t, 1> low{ 0xdd80 };
		input = low;
		check( is_text( encoder.encode( input, room ), "" ) && input.size() == 1 && encoder.is_pending(), "full output preserves a pending pair across feeds" );
		check( is_text( encoder.encode( input, out ), "🦀" ) && input.empty() && !encoder.is_pending(), "pending pair completes with sufficient output" );

		input = units16{ cut }.last( 1 );
		encoder.encode( input, out );
		input = units16{ cut }.first( 1 );
		check( is_error( encoder.encode( input, out ), 0xd83e ) && input.size() == 1 && !encoder.is_pending(), "strict pending error does not consume the rejecting unit" );
		check( is_text( encoder.encode( input, out ), "a" ), "strict encoding retries the rejecting unit" );

		input = units16{ cut }.last( 1 );
		encoder.encode_lossy( input, out );
		input = units16{ cut }.first( 1 );
		check( encoder.encode_lossy( input, room.first<2>() ).empty() && input.size() == 1 && encoder.is_pending(), "a pending surrogate survives a lossy call with no room to replace it" );
		check( encoder.encode_lossy( input, room ) == "\ufffd" && input.size() == 1 && !encoder.is_pending(), "replacing a pending surrogate leaves the rejecting unit unread when the output fills" );
		check( encoder.encode_lossy( input, out ) == "a" && input.empty(), "lossy encoding retries the rejecting unit" );

		std::string text;
		auto push = [ & ]( std::string_view s ) { text += s; };
		{
			xstd::utf8_lossy_encoder<char16_t, decltype( push )> lossy{ push };
			lossy.feed( cut );
			lossy.feed( {} );
			check( text == "a", "lossy encoder holds a final surrogate across an empty feed" );
		}
		check( text == "a\ufffd", "lossy encoding flushes one replacement for a final surrogate" );

		std::span<const wchar_t> wide = L"中é"sv;
		xstd::utf8_encoder<wchar_t> wchar_encoder;
		check( is_text( wchar_encoder.encode( wide, out ), "中é" ) && wide.empty(), "the wchar_t encoder uses the native width" );
	}

	void encoder_output_boundaries() {
		std::u32string utf32;
		std::string text;
		for ( size_t i = 0; i != 21; ++i ) {
			utf32 += U"AÀ中🦀𐀀🍓ü\0"sv;
			text += "AÀ中🦀𐀀🍓ü\0"sv;
		}
		std::vector<char> storage( text.size() + 1 );
		for ( size_t room = 0; room <= text.size(); ++room ) {
			xstd::utf8_encoder<char32_t> encoder;
			units32 input    = utf32;
			const size_t end = reference_prefix( as_bytes( text ).first( room ) ).first;
			const auto want  = std::string_view{ text }.substr( 0, end );
			size_t scalars   = 0;
			for ( bytes b = as_bytes( want ); !b.empty(); b = b.subspan( reference_one( b ).valid ) )
				++scalars;
			check( is_text( encoder.encode( input, std::span{ storage }.first( room ) ), want ) && input.size() == utf32.size() - scalars, "UTF-32 encoding stops before the first scalar that does not fit" );
		}

		// The low surrogate in lane zero followed by 15 three-byte scalars
		// makes the longest first-half output of the AVX-512 block: 49 bytes.
		//
		std::u16string utf16( 31, u'中' );
		text.clear();
		for ( size_t i = 0; i != 31; ++i )
			text += "中";
		utf16 += u"\U0010ffff";
		text += "\U0010ffff";
		utf16.append( 15, u'中' );
		for ( size_t i = 0; i != 15; ++i )
			text += "中";
		utf16 += u"\0\U00010000"sv;
		text += "\0\U00010000"sv;
		for ( size_t i = 0; i != 32; ++i ) {
			utf16 += u"🦀éa";
			text += "🦀éa";
		}
		storage.resize( text.size() + 1 );
		for ( size_t room = 0; room <= text.size(); ++room ) {
			std::fill( storage.begin(), storage.end(), char( 0xa5 ) );
			xstd::utf8_encoder<char16_t> encoder;
			units16 input    = utf16;
			const size_t end = reference_prefix( as_bytes( text ).first( room ) ).first;
			const auto want  = std::string_view{ text }.substr( 0, end );
			size_t units     = 0;
			for ( bytes b = as_bytes( want ); !b.empty(); ) {
				const auto s = reference_one( b );
				units += s.valid == 4 ? 2 : 1;
				b = b.subspan( s.valid );
			}
			check( is_text( encoder.encode( input, std::span{ storage }.first( room ) ), want ) && input.size() == utf16.size() - units, "UTF-16 pairs cross vector and output boundaries intact" );
			check( std::all_of( storage.begin() + room, storage.end(), []( char b ) { return b == char( 0xa5 ); } ), "UTF-16 vector stores never write beyond the output span" );
		}

		std::u16string boundary( 4095, u'a' );
		boundary += u"🦀X";
		const auto foreign = swapped( units16{ boundary } );
		using foreign16    = std::conditional_t<std::endian::native == std::endian::little, xstd::utf16be_t, xstd::utf16le_t>;
		xstd::utf8_encoder<foreign16> encoder;
		units16 input = foreign;
		storage.resize( 4096 );
		check( is_text( encoder.encode( input, storage ), std::string( 4095, 'a' ) ) && input.size() == 3 && !encoder.is_pending(), "foreign-order encoder leaves a pair crossing the swap-window boundary when output is full" );
		check( is_text( encoder.encode( input, storage ), "🦀X" ) && input.empty(), "foreign-order encoder resumes at the pair crossing the swap-window boundary" );
	}

	void utf32_encoding() {
		for ( char32_t clean : { 0x7f, 0x410, 0x4e2d, 0xe000, 0x1f642 } ) {
			for ( char32_t bad : { char32_t( 0xd800 ), char32_t( 0xdfff ), char32_t( 0x110000 ), std::numeric_limits<char32_t>::max() } ) {
				for ( size_t at = 16; at != 48; ++at ) {
					std::array<char32_t, 64> units;
					units.fill( clean );
					units[ at ]   = bad;
					units32 input = units;
					xstd::utf8_encoder<char32_t> encoder;
					std::array<char, 256> out;
					const auto want = reference_encode<false>( input );
					check( is_text( encoder.encode( input, out ), want.first ), "UTF-32 strict detects invalid scalars inside a running width class" );
					check( is_error( encoder.encode( input, out ), bad ) && input.data() == units.data() + at + 1, "UTF-32 strict consumes exactly the first invalid scalar" );
				}
			}
		}

		auto next = rng( 11 );
		constexpr std::array<char32_t, 15> edges{ 0, 0x7f, 0x80, 0x7ff, 0x800, 0xd7ff, 0xd800, 0xdfff, 0xe000, 0xffff, 0x10000, 0x10ffff, 0x110000, 0xffffffff, 0x1f980 };
		for ( size_t len : { 3, 16, 17, 1000 } ) {
			std::vector<char32_t> units( len );
			for ( auto& u : units )
				u = edges[ next( edges.size() ) ];
			const auto foreign = swapped( units32{ units } );
			const auto& be     = std::endian::native == std::endian::little ? foreign : units;
			const auto want    = reference_encode<true>( units32{ units } ).first;
			check( lossy_encode<char32_t>( units, std::array{ len } ) == want, "lossy UTF-32 replaces surrogates and out-of-range scalars" );
			check( lossy_encode<xstd::utf32be_t>( be, std::array{ len } ) == want, "byte-swapped UTF-32 encodes like native" );
			check( strict_encode<char32_t>( units, std::array{ len }, 4 * len ) == reference_encode<false>( units32{ units } ), "strict UTF-32 reports the first invalid scalar" );
		}
	}
}

int main() {
	validation();
	byte_decoder();
	wide_and_plain_prefix();
	decode_cases();
	differential_decode();
	utf16_encoding();
	encoder_state();
	encoder_output_boundaries();
	utf32_encoding();
	if ( failures != 0 ) {
		std::fprintf( stderr, "%zu UTF stream check(s) failed\n", failures );
		return 1;
	}
	return 0;
}
