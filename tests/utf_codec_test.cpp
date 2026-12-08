#include <xstd/utf.hpp>
#include <xstd/utf/simd.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
	namespace codec = xstd::impl::utf::codec;

	size_t failures = 0;

	void check( bool condition, const char* what ) {
		if ( !condition ) {
			std::fprintf( stderr, "FAIL %s\n", what );
			++failures;
		}
	}

	// Independent encoders keep a mutually consistent encode/decode bug
	// from passing the round trip, particularly on the surrogate boundary.
	//
	template<typename E>
	size_t reference( uint32_t cp, typename E::unit* out ) {
		using U  = typename E::unit;
		size_t n = 1;
		if constexpr ( E::KIND == codec::kind::utf8 ) {
			if ( cp < 0x80 ) {
				out[ 0 ] = U( cp );
			} else if ( cp < 0x800 ) {
				n        = 2;
				out[ 0 ] = U( 0xc0 + cp / 64 );
				out[ 1 ] = U( 0x80 + cp % 64 );
			} else if ( cp < 0x10000 ) {
				n        = 3;
				out[ 0 ] = U( 0xe0 + cp / 4096 );
				out[ 1 ] = U( 0x80 + ( cp / 64 ) % 64 );
				out[ 2 ] = U( 0x80 + cp % 64 );
			} else {
				n        = 4;
				out[ 0 ] = U( 0xf0 + cp / 262144 );
				out[ 1 ] = U( 0x80 + ( cp / 4096 ) % 64 );
				out[ 2 ] = U( 0x80 + ( cp / 64 ) % 64 );
				out[ 3 ] = U( 0x80 + cp % 64 );
			}
		} else if constexpr ( E::KIND == codec::kind::utf16 ) {
			if ( cp < 0x10000 ) {
				out[ 0 ] = U( cp );
			} else {
				n        = 2;
				out[ 0 ] = U( 0xd800 + ( cp - 0x10000 ) / 1024 );
				out[ 1 ] = U( 0xdc00 + ( cp - 0x10000 ) % 1024 );
			}
		} else {
			out[ 0 ] = U( cp );
		}

		if constexpr ( E::FOREIGN ) {
			for ( size_t i = 0; i != n; ++i ) {
				uint32_t val     = out[ i ];
				uint32_t swapped = 0;
				for ( size_t j = 0; j != sizeof( U ); ++j ) {
					swapped = ( swapped << 8 ) + val % 256;
					val /= 256;
				}
				out[ i ] = U( swapped );
			}
		}
		return n;
	}

	// The scalar reference also checks the public UTF-32 transcode path
	// without allocating for every scalar.
	//
	template<typename E>
	bool transcode_scalar( uint32_t cp, std::span<const typename E::unit> expected ) {
		using C              = std::conditional_t<E::KIND == codec::kind::utf8, char8_t, char16_t>;
		const char32_t point = char32_t( cp );
		std::array<C, E::MAX_UNITS> units;
		const auto encoded = xstd::utf_convert<C>( std::u32string_view{ &point, 1 }, std::span<C>{ units }.first( expected.size() ) );
		if ( encoded.read != 1 || encoded.written != expected.size() || !std::equal( expected.begin(), expected.end(), units.begin() ) )
			return false;
		char32_t decoded;
		const auto result = xstd::utf_convert<char32_t>( std::basic_string_view<C>{ units.data(), expected.size() }, std::span<char32_t>{ &decoded, 1 } );
		return result.read == expected.size() && result.written == 1 && decoded == point;
	}

	template<typename E>
	void all_scalars( const char* encoding ) {
		using U = typename E::unit;
		for ( uint32_t cp = 0; cp <= 0x10ffff; ++cp ) {
			if ( cp >= 0xd800 && cp <= 0xdfff )
				continue;
			std::array<U, E::MAX_UNITS> expected{};
			const size_t n = reference<E>( cp, expected.data() );
			std::array<U, E::MAX_UNITS + 1> actual;
			actual.fill( U( 0x5a ) );
			const size_t written = E::encode( cp, actual.data() );
			std::span<const U> front{ actual.data(), n }, back = front;
			if ( written != n || E::encoded_length( cp ) != n || E::run_length( expected[ 0 ] ) != n || !std::equal( expected.begin(), expected.begin() + n, actual.begin() ) || actual[ n ] != U( 0x5a ) || E::decode( front ) != cp ||
				 !front.empty() || E::decode_back( back ) != cp || !back.empty() ) {
				std::fprintf( stderr, "FAIL %s at U+%04X\n", encoding, unsigned( cp ) );
				++failures;
				return;
			}
			if constexpr ( !E::FOREIGN && E::KIND != codec::kind::utf32 ) {
				if ( !transcode_scalar<E>( cp, { expected.data(), n } ) ) {
					std::fprintf( stderr, "FAIL %s transcode at U+%04X\n", encoding, unsigned( cp ) );
					++failures;
					return;
				}
			}
		}
	}

	constexpr bool c_typed_codec() {
		using cvt = xstd::codepoint_cvt<char16_t>;
		char16_t units[ 3 ]{};
		auto* out = units;
		cvt::encode( 0x12000, out );
		if ( out != units + 2 || units[ 0 ] != 0xd808 || units[ 1 ] != 0xdc00 )
			return false;
		const char16_t* in = units;
		if ( cvt::decode( in ) != 0x12000 || in != out )
			return false;
		std::u16string_view back{ units, 2 };
		return cvt::decode_back( back ) == 0x12000 && back.empty();
	}
	static_assert( c_typed_codec() );

	template<typename Range>
	std::vector<uint32_t> collect( Range range ) {
		std::vector<uint32_t> points;
		for ( uint32_t cp : range )
			points.push_back( cp );
		return points;
	}

	template<typename Range>
	void expect_both_directions( Range range, const std::vector<uint32_t>& expected, const char* what ) {
		std::vector<uint32_t> backward;
		auto reverse = range;
		while ( auto cp = reverse.next_back() )
			backward.push_back( *cp );
		std::reverse( backward.begin(), backward.end() );
		check( collect( range ) == expected && backward == expected, what );
	}

	void iteration() {
		const std::vector<uint32_t> expected{ 'a', 0xe9, 0x4e2d, 0x1f600 };
		expect_both_directions( xstd::utf_codepoints( "a\u00e9\u4e2d\U0001f600" ), expected, "UTF-8 forward and backward" );
		expect_both_directions( xstd::utf_codepoints( u"a\u00e9\u4e2d\U0001f600" ), expected, "UTF-16 forward and backward" );
		expect_both_directions( xstd::utf_codepoints( U"a\u00e9\u4e2d\U0001f600" ), expected, "UTF-32 forward and backward" );

		std::array<char16_t, 5> s16;
		auto* p16 = s16.data();
		for ( auto cp : expected )
			xstd::utf16be_t::encode( cp, p16 );
		expect_both_directions( xstd::utf_codepoints<xstd::utf16be_t>( std::u16string_view{ s16.data(), s16.size() } ), expected, "UTF-16BE forward and backward" );

		std::array<char32_t, 4> s32;
		auto* p32 = s32.data();
		for ( auto cp : expected )
			xstd::utf32be_t::encode( cp, p32 );
		expect_both_directions( xstd::utf_codepoints<xstd::utf32be_t>( std::u32string_view{ s32.data(), s32.size() } ), expected, "UTF-32BE forward and backward" );

		auto mixed = xstd::utf_codepoints( u8"a\u00e9\u4e2d\U0001f600" );
		using hint = decltype( mixed.size_hint() );
		check( mixed.size_hint() == hint{ 3, 10 } && mixed.next() == 'a' && mixed.next_back() == 0x1f600 && mixed.size_hint() == hint{ 2, 5 } && mixed.next() == 0xe9 && mixed.next_back() == 0x4e2d && mixed.size_hint() == hint{ 0, 0 } &&
				   !mixed.next() && !mixed.next_back(),
			   "mixed-direction cursor bounds track the remaining units" );

		const std::string_view truncated{ "a\xf0\x90\x80", 4 };
		check( collect( xstd::utf_codepoints( truncated ) ) == std::vector<uint32_t>{ 'a', 0 }, "truncated UTF-8 tail consumes the remainder as zero" );
		auto back = xstd::utf_codepoints( truncated );
		check( back.next_back() == 0x80 && back.next_back() == 0x90 && back.next_back() == 0xf0 && back.next_back() == 'a' && !back.next_back(), "malformed UTF-8 reverse tail passes through each unit" );

		auto extra = xstd::utf_codepoints( "\xf0\x90\x80\x80\x80" );
		check( extra.next_back() == 0x80 && extra.next_back() == 0x10000 && !extra.next_back(), "backward UTF-8 recovers a valid four-unit sequence after an extra continuation" );

		auto bad_pair = xstd::utf_codepoints(
			u"\xd801"
			u"A" );
		auto bad_pair_back = bad_pair;
		check( bad_pair.next() == 0x2841 && !bad_pair.next() && bad_pair_back.next_back() == 'A' && bad_pair_back.next_back() == 0xd801 && !bad_pair_back.next_back(), "UTF-16 pairs malformed surrogates only when decoding forward" );

		expect_both_directions( xstd::utf_codepoints( u"\xd808" ), { 0xd808 }, "lone high surrogate is a raw codepoint" );
		expect_both_directions( xstd::utf_codepoints( u"\xdc37" ), { 0xdc37 }, "lone low surrogate is a raw codepoint" );
		expect_both_directions( xstd::utf_scalars( u"A\xd808" ), { 'A', 0xfffd }, "lone surrogate is replaced as a scalar" );
		expect_both_directions( xstd::utf_scalars( U"\x110000\xd800\x10ffff" ), { 0xfffd, 0xfffd, 0x10ffff }, "UTF-32 scalar range is enforced" );
	}

	void plain_prefix() {
		std::array<char, 80> buffer;
		buffer.fill( 'a' );
		for ( size_t len = 0; len < buffer.size(); ++len ) {
			const std::string_view text{ buffer.data(), len };
			check( xstd::utf_plain_prefix( text ) == len, "full printable ASCII run" );
			for ( size_t at = 0; at < len; ++at ) {
				for ( unsigned byte = 0; byte <= 255; ++byte ) {
					buffer[ at ]          = char( byte );
					const size_t expected = 0x20 <= byte && byte <= 0x7e ? len : at;
					if ( xstd::utf_plain_prefix( text ) != expected ) {
						std::fprintf( stderr, "FAIL plain prefix at len=%zu at=%zu byte=0x%02X\n", len, at, byte );
						++failures;
						return;
					}
				}
				buffer[ at ] = 'a';
			}
		}

		std::array<char16_t, 35> wide16;
		auto* p16 = wide16.data();
		for ( size_t i = 0; i != wide16.size(); ++i )
			xstd::utf16be_t::encode( i == 34 ? 0x17e : ' ', p16 );
		check( xstd::utf_plain_prefix<xstd::utf16be_t>( std::u16string_view{ wide16.data(), wide16.size() } ) == 34, "UTF-16BE printable prefix stops in the overlapping tail" );

		std::array<char32_t, 33> wide32;
		auto* p32 = wide32.data();
		for ( size_t i = 0; i != wide32.size(); ++i )
			xstd::utf32be_t::encode( i == 16 ? 0x1007e : '~', p32 );
		check( xstd::utf_plain_prefix<xstd::utf32be_t>( std::u32string_view{ wide32.data(), wide32.size() } ) == 16, "UTF-32BE printable prefix checks the whole unit, not just its ASCII byte" );
	}

	void windows() {
		namespace lane_ops = xstd::impl::utf::lane_ops;
		std::array<uint16_t, 79> units{};
		units[ 15 ] = units[ 32 ] = units[ 77 ] = 0x8000;
		const std::span<const uint16_t> input{ units };
		auto hit  = []( xstd::simd::vec<uint16_t, 16> q ) { return q == uint16_t( 0x8000 ); };
		auto zero = []( xstd::simd::vec<uint16_t, 16> q ) { return q == uint16_t( 0 ); };

		auto [ tail, tail_origin ] = lane_ops::window( input, 72 );
		check( tail_origin == 15 && tail.any( hit ) && tail.bits( hit ) == ( ( 1ull << 62 ) | ( 1ull << 17 ) | 1 ), "overlapped whole window preserves quarter bit order" );
		auto [ short_window, short_origin ] = lane_ops::window( input.first( 63 ), 1 );
		check( short_origin == 1 && short_window.bits( hit ) == ( ( 1ull << 31 ) | ( 1ull << 14 ) ), "overlapped short window neither drops nor duplicates hits" );
		auto [ padded, padded_origin ] = lane_ops::window( input.first( 10 ), 8 );
		check( padded_origin == 8 && padded.bits( zero ) == 3 && !padded.any( hit ), "padded window clears out-of-bounds lanes" );
	}

	void ascii_comparison() {
		namespace lane_ops = xstd::impl::utf::lane_ops;
		using kind         = lane_ops::cmp_step::kind_t;
		std::array<uint8_t, 33> a;
		std::array<uint16_t, 33> b;
		a.fill( 'A' );
		b.fill( 'a' );
		size_t advanced = 0;
		auto eq         = [ & ] { return lane_ops::ascii_eq_u8_u16<16>( a, b, a.size(), true, advanced ); };
		auto cmp        = [ & ]( bool for_eq ) { return lane_ops::ascii_cmp<uint8_t, uint16_t, 16>( a, b, a.size(), true, for_eq, advanced ); };

		check( eq().kind == kind::equal && advanced == a.size(), "ASCII equality accepts folded units through an overlapping tail" );
		b.back()  = 'z';
		auto step = cmp( false );
		check( step.kind == kind::diff && step.diff == 'a' - 'z' && advanced == 17, "ASCII ordering reports the folded difference in the final window" );
		step = cmp( true );
		check( step.kind == kind::diff && step.diff == 1 && advanced == 17, "generic ASCII equality returns a unit mismatch" );
		step = eq();
		check( step.kind == kind::diff && step.diff == 1 && advanced == 17, "mixed-width ASCII equality returns a unit mismatch" );

		b.back() = 0x161;
		check( eq().kind == kind::non_ascii && advanced == 17 && cmp( false ).kind == kind::non_ascii && advanced == 17, "both ASCII comparison kernels reject a wide unit that truncates to ASCII" );
		b.back() = 'a';
		a.back() = 0xe1;
		check( eq().kind == kind::non_ascii && advanced == 17 && cmp( false ).kind == kind::non_ascii && advanced == 17, "both ASCII comparison kernels reject a non-ASCII narrow unit" );
	}

	void raw_equality() {
		namespace lane_ops = xstd::impl::utf::lane_ops;
		std::array<uint16_t, 208> a{}, b{};
		const auto input = std::span<const uint16_t>{ a }.subspan( 1 );
		auto other       = std::span<uint16_t>{ b }.subspan( 1 );
		check( lane_ops::raw_eq( input, std::span<const uint16_t>{ other } ), "unaligned equal buffers across 256/128/16-byte chunks and the tail" );
		check( !lane_ops::raw_eq( input, std::span<const uint16_t>{ other }.first( input.size() - 1 ) ), "raw equality requires the same unit count" );
		for ( auto& word : other ) {
			word = 0x100;
			check( !lane_ops::raw_eq( input, std::span<const uint16_t>{ other } ), "raw equality sees mismatches in every folded segment" );
			word = 0;
		}
	}

	bool select_preserves_bits() {
		const auto yes      = xstd::simd::unchecked_load<xstd::simd::vec<uint32_t, 4>>( std::array<uint32_t, 4>{ 0x7fc000ab, 0x3f800000, 0x80000000u, 0 } );
		const auto no       = xstd::simd::unchecked_load<xstd::simd::vec<uint32_t, 4>>( std::array<uint32_t, 4>{ 0, 0xffc00012u, 0, 0xc0000000u } );
		const auto mask     = xstd::simd::mask<float, 4>( 0b0101u );
		const auto selected = xstd::simd_bit_cast<uint32_t>( xstd::simd::select( mask, xstd::simd_bit_cast<float>( yes ), xstd::simd_bit_cast<float>( no ) ) );
		return xstd::simd::all_of( selected == xstd::simd::unchecked_load<xstd::simd::vec<uint32_t, 4>>( std::array<uint32_t, 4>{ 0x7fc000ab, 0xffc00012u, 0x80000000u, 0xc0000000u } ) );
	}

	template<typename U, size_t N>
	bool lane_mask() {
		std::array<U, N> data;
		uint64_t expected = 0;
		const U sign      = U( 1 ) << ( sizeof( U ) * 8 - 1 );
		for ( size_t i = 0; i != N; ++i ) {
			const bool high = i % 7 == 0 || i % 5 == 3 || i == N - 1;
			data[ i ]       = high ? sign : U( sign - 1 );
			expected |= uint64_t( high ) << i;
		}
		return xstd::simd_sign_bits( xstd::simd::unchecked_load<xstd::simd::vec<U, N>>( data.data(), N ) ) == expected;
	}
}

int main() {
	all_scalars<codec::utf8>( "UTF-8" );
	all_scalars<codec::utf16<false>>( "native UTF-16" );
	all_scalars<codec::utf16<true>>( "foreign UTF-16" );
	all_scalars<codec::utf32<false>>( "native UTF-32" );
	all_scalars<codec::utf32<true>>( "foreign UTF-32" );
	check( c_typed_codec(), "UTF-16 U+12000 uses D808 DC00, not D808 FC00" );
	iteration();
	plain_prefix();
	windows();
	ascii_comparison();
	raw_equality();
	check( select_preserves_bits(), "lane selection preserves floating-point payloads and zero signs" );
	check( lane_mask<uint8_t, 16>() && lane_mask<uint8_t, 32>() && lane_mask<uint8_t, 64>(), "byte movemask order across register boundaries" );
	check( lane_mask<uint8_t, 2>() && lane_mask<uint8_t, 4>() && lane_mask<uint8_t, 8>(), "short byte registers widen without spurious lanes" );
	check( lane_mask<uint16_t, 64>() && lane_mask<uint32_t, 16>() && lane_mask<uint64_t, 8>(), "lane movemask takes the most significant byte" );
	check( lane_mask<uint16_t, 4>() && lane_mask<uint32_t, 2>(), "short wide-lane registers narrow then widen" );
	return failures != 0;
}
