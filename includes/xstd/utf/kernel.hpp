#pragma once
#include "tables.hpp"
#include "x86.hpp"
#include "../simd.hpp"
#include <bit>
#include <limits>
#include <optional>
#include <tuple>
#include <utility>

// Native-endian fixed-pattern transcode kernels.
namespace xstd::impl::utf::kernel {
	using u8x8      = xstd::simd::vec<uint8_t, 8>;
	using u8x16     = xstd::simd::vec<uint8_t, 16>;
	using u16x4     = xstd::simd::vec<uint16_t, 4>;
	using u16x8     = xstd::simd::vec<uint16_t, 8>;
	using u16x16    = xstd::simd::vec<uint16_t, 16>;
	using u32x4     = xstd::simd::vec<uint32_t, 4>;
	using u32x16    = xstd::simd::vec<uint32_t, 16>;
	using byte_pack = std::tuple<u8x16, size_t, u8x16, size_t>;

	template<int... I, typename T, typename Abi>
	FORCE_INLINE inline auto swizzle( xstd::simd::basic_vec<T, Abi> a, xstd::simd::basic_vec<T, Abi> b ) {
		return xstd::simd_shuffle( a, b, std::integer_sequence<int, I...>{} );
	}
	template<int... I, typename T, typename Abi>
	FORCE_INLINE inline auto swizzle( xstd::simd::basic_vec<T, Abi> a ) {
		return swizzle<I...>( a, a );
	}

	FORCE_INLINE inline u8x16 load_u8x16( const uint8_t* src ) { return xstd::simd::unchecked_load<u8x16>( src, u8x16::size() ); }
	FORCE_INLINE inline u16x8 load_u16x8( const uint16_t* src ) { return xstd::simd::unchecked_load<u16x8>( src, u16x8::size() ); }
	FORCE_INLINE inline u32x4 load_u32x4( const uint32_t* src ) { return xstd::simd::unchecked_load<u32x4>( src, u32x4::size() ); }
	FORCE_INLINE inline void store_u16x8( uint16_t* dst, u16x8 value ) { xstd::simd::unchecked_store( value, dst, decltype( value )::size() ); }
	FORCE_INLINE inline void store_u16x16( uint16_t* dst, u16x16 value ) { xstd::simd::unchecked_store( value, dst, decltype( value )::size() ); }
	FORCE_INLINE inline void store_u32x4( uint32_t* dst, u32x4 value ) { xstd::simd::unchecked_store( value, dst, decltype( value )::size() ); }
	FORCE_INLINE inline void store_u32x16( uint32_t* dst, u32x16 value ) { xstd::simd::unchecked_store( value, dst, decltype( value )::size() ); }
	FORCE_INLINE inline void store_u8x16( uint8_t* dst, u8x16 value ) { xstd::simd::unchecked_store( value, dst, decltype( value )::size() ); }

	FORCE_INLINE inline u8x16 combine_u8x8( u8x8 low, u8x8 high ) { return swizzle<0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15>( low, high ); }
#if !ARM64_TARGET
	FORCE_INLINE inline std::pair<u8x8, u8x8> split_u8x16( u8x16 value ) { return { xstd::simd_slice<0, 8>( value ), xstd::simd_slice<8, 8>( value ) }; }
#endif
	FORCE_INLINE inline u16x8 combine_u16x4( u16x4 low, u16x4 high ) { return swizzle<0, 1, 2, 3, 4, 5, 6, 7>( low, high ); }

	FORCE_INLINE inline void store_utf8_2x16( u8x16 lead, u8x16 tail, uint8_t* dst ) {
		xstd::simd::unchecked_store( swizzle<0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23, 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31>( lead, tail ), dst,
									 decltype( swizzle<0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23, 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31>( lead, tail ) )::size() );
	}
	FORCE_INLINE inline void store_utf8_3x8( u8x8 lead, u8x8 middle, u8x8 tail, uint8_t* dst ) {
		const auto lm = swizzle<0, 8, 1, 9, 2, 10, 3, 11, 4, 12, 5, 13, 6, 14, 7, 15>( lead, middle );
		const auto tt = swizzle<0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7>( tail );
		store_u8x16( dst, swizzle<0, 1, 16, 2, 3, 17, 4, 5, 18, 6, 7, 19, 8, 9, 20, 10>( lm, tt ) );
		xstd::simd::unchecked_store( swizzle<11, 21, 12, 13, 22, 14, 15, 23>( lm, tt ), dst + 16, decltype( swizzle<11, 21, 12, 13, 22, 14, 15, 23>( lm, tt ) )::size() );
	}
	FORCE_INLINE inline void store_utf8_3x16( u8x16 lead, u8x16 middle, u8x16 tail, uint8_t* dst ) {
#if ARM64_TARGET
		vst3q_u8( dst, ( uint8x16x3_t{ { xstd::simd_to_native<uint8x16_t>( lead ), xstd::simd_to_native<uint8x16_t>( middle ), xstd::simd_to_native<uint8x16_t>( tail ) } } ) );
#else
		const auto [ lead_lo, lead_hi ]     = split_u8x16( lead );
		const auto [ middle_lo, middle_hi ] = split_u8x16( middle );
		const auto [ tail_lo, tail_hi ]     = split_u8x16( tail );
		store_utf8_3x8( lead_lo, middle_lo, tail_lo, dst );
		store_utf8_3x8( lead_hi, middle_hi, tail_hi, dst + 24 );
#endif
	}

	// Shuffle bytes according to lane indices, zero-filling out-of-range indices.
	FORCE_INLINE inline u8x16 shuffle_u8x16( u8x16 input, const std::array<uint8_t, 16>& indexes ) { return xstd::simd_lookup_bytes( input, xstd::simd::unchecked_load<u8x16>( indexes ) ); }

	FORCE_INLINE inline uint32_t max_u16x8( u16x8 value ) { return xstd::simd::reduce_max( value ); }
	FORCE_INLINE inline uint32_t sum_u16x8( u16x8 value ) { return xstd::simd::reduce( value ); }

	// The [ascii, cont] and [lead3, lead2/mid] byte pairs for eight BMP non-surrogates.
	FORCE_INLINE inline std::pair<u16x8, u16x8> zip_halves( u16x8 v ) {
		const auto t2 = ( v & uint16_t( 0x7f ) ) | ( ( v & uint16_t( 0x3f ) ) << 8 ) | uint16_t( 0x8000 );
		const auto s3 = ( v >> 12 ) | ( ( v & uint16_t( 0x0fc0 ) ) << 2 ) | uint16_t( 0xc0e0 );
		const auto s4 = s3 ^ xstd::simd::select( v <= uint16_t( 0x07ff ), u16x8{}, u16x8{ static_cast<typename u16x8::value_type>( 0x4000 ) } );
		return { t2, s4 };
	}

	// Compact eight four-byte zip groups into two UTF-8 halves.
	//
	FORCE_INLINE inline byte_pack pack_zip_groups( u16x8 t2, u16x8 s4, u16x8::mask_type one, u16x8::mask_type one_or_two ) {
		const auto z0        = swizzle<0, 8, 1, 9, 2, 10, 3, 11>( t2, s4 );
		const auto z1        = swizzle<4, 12, 5, 13, 6, 14, 7, 15>( t2, s4 );
		constexpr auto ONE_W = xstd::simd::unchecked_load<u16x8>( std::array<uint16_t, 8>{ 0x0001, 0x0004, 0x0010, 0x0040, 0x0100, 0x0400, 0x1000, 0x4000 } );
		constexpr auto TWO_W = xstd::simd::unchecked_load<u16x8>( std::array<uint16_t, 8>{ 0x0002, 0x0008, 0x0020, 0x0080, 0x0200, 0x0800, 0x2000, 0x8000 } );
		const auto mask      = sum_u16x8( xstd::simd::select( one, ONE_W, u16x8{} ) | xstd::simd::select( one_or_two, TWO_W, u16x8{} ) );
		const auto& row0     = tables::UTF8_ONE_TWO_THREE_PACK[ mask & 0xff ];
		const auto& row1     = tables::UTF8_ONE_TWO_THREE_PACK[ mask >> 8 ];
		return { shuffle_u8x16( xstd::simd_bit_cast<uint8_t>( z0 ), row0.shuffle ), row0.written, shuffle_u8x16( xstd::simd_bit_cast<uint8_t>( z1 ), row1.shuffle ), row1.written };
	}

	// Pack eight BMP non-surrogates into two compact UTF-8 halves.
	//
	FORCE_INLINE inline byte_pack pack_utf16_1_2_3( u16x8 v ) {
		const auto [ t2, s4 ] = zip_halves( v );
		return pack_zip_groups( t2, s4, v <= uint16_t( 0x7f ), v <= uint16_t( 0x07ff ) );
	}

	// As above, but each paired surrogate half writes two UTF-8 bytes. `prev`
	// supplies each lane's preceding unit (including a partner in the prior block).
	FORCE_INLINE inline byte_pack pack_utf16_pairs( u16x8 v, u16x8 prev ) {
		const auto kind               = v & uint16_t( 0xfc00 );
		const auto high               = kind == uint16_t( 0xd800 );
		const auto low                = kind == uint16_t( 0xdc00 );
		const auto [ bmp_t2, bmp_s4 ] = zip_halves( v );
		const auto u                  = ( v & uint16_t( 0x3ff ) ) + uint16_t( 0x40 );
		const auto t2                 = xstd::simd::select( high, ( ( u << 6 ) & uint16_t( 0x3f00 ) ) | uint16_t( 0x8000 ), bmp_t2 );
		const auto s4 = xstd::simd::select( high, ( u & uint16_t( 0x0700 ) ) | uint16_t( 0xf000 ), xstd::simd::select( low, ( ( prev & uint16_t( 3 ) ) << 12 ) | ( ( v << 2 ) & uint16_t( 0x0f00 ) ) | uint16_t( 0x8000 ), bmp_s4 ) );
		return pack_zip_groups( t2, s4, v <= uint16_t( 0x7f ), ( v <= uint16_t( 0x07ff ) ) | high | low );
	}

	// Decode up to eight adjacent one- or two-byte sequences selected by indexes.
	FORCE_INLINE inline u16x8 decode_utf8_1_2( u8x16 input, const std::array<uint8_t, 16>& indexes ) {
		const auto words = xstd::simd_bit_cast<uint16_t>( shuffle_u8x16( input, indexes ) );
		return ( words & uint16_t( 0x007f ) ) | ( ( words & uint16_t( 0x1f00 ) ) >> 2 );
	}

	// Decode four adjacent three-byte sequences.
	//
	FORCE_INLINE inline u16x4 decode_utf8_3x4( u8x16 input ) {
#if ARM64_TARGET
		constexpr uint8_t indexes[]{ 0, 2, 3, 5, 6, 8, 9, 11, 1, 1, 4, 4, 7, 7, 10, 10 };
		const auto permuted    = vqtbl1q_u8( xstd::simd_to_native<uint8x16_t>( input ), vld1q_u8( indexes ) );
		const auto low         = vget_low_u8( permuted );
		const auto middle      = vreinterpret_u16_u8( vget_high_u8( permuted ) );
		const auto lead        = vreinterpret_u16_u8( low );
		const auto middle_lead = vsli_n_u16( middle, lead, 6 );
		const auto tail        = vreinterpret_u16_u8( vrev16_u8( low ) );
		return xstd::simd_from_native<u16x4>( vsli_n_u16( tail, middle_lead, 6 ) );
#else
		const auto lead   = swizzle<0, 3, 6, 9>( input );
		const auto middle = swizzle<1, 4, 7, 10>( input );
		const auto tail   = swizzle<2, 5, 8, 11>( input );
		return ( xstd::simd_cast<uint16_t>( lead & uint8_t( 0x0f ) ) << 12 ) | ( xstd::simd_cast<uint16_t>( middle & uint8_t( 0x3f ) ) << 6 ) | xstd::simd_cast<uint16_t>( tail & uint8_t( 0x3f ) );
#endif
	}

#if ARM64_TARGET
	// Pack four 16-lane byte masks, lane zero in bit zero, using pairwise adds.
	//
	FORCE_INLINE inline uint64_t bitmask64( uint8x16_t m0, uint8x16_t m1, uint8x16_t m2, uint8x16_t m3 ) {
		const auto bit = vreinterpretq_u8_u64( vdupq_n_u64( 0x8040201008040201ull ) );
		const auto s0  = vpaddq_u8( vandq_u8( m0, bit ), vandq_u8( m1, bit ) );
		const auto s1  = vpaddq_u8( vandq_u8( m2, bit ), vandq_u8( m3, bit ) );
		const auto s2  = vpaddq_u8( s0, s1 );
		return vgetq_lane_u64( vreinterpretq_u64_u8( vpaddq_u8( s2, s2 ) ), 0 );
	}
#endif

	// Return continuation, lead, three-or-more-byte lead masks, and whether a four-byte lead occurs.
	//
	FORCE_INLINE inline std::tuple<uint64_t, uint64_t, uint64_t, bool> classify_block_u8x64( const uint8_t* src ) {
#if ARM64_TARGET
		const auto a = vld1q_u8( src ), b = vld1q_u8( src + 16 ), c = vld1q_u8( src + 32 ), d = vld1q_u8( src + 48 );
		const auto prefix = vdupq_n_u8( 0xc0 ), continuation_bits = vdupq_n_u8( 0x80 ), lead3 = vdupq_n_u8( 0xe0 );
		const auto continuation =
			bitmask64( vceqq_u8( vandq_u8( a, prefix ), continuation_bits ), vceqq_u8( vandq_u8( b, prefix ), continuation_bits ), vceqq_u8( vandq_u8( c, prefix ), continuation_bits ), vceqq_u8( vandq_u8( d, prefix ), continuation_bits ) );
		const auto leads = bitmask64( vcgeq_u8( a, prefix ), vcgeq_u8( b, prefix ), vcgeq_u8( c, prefix ), vcgeq_u8( d, prefix ) );
		const auto three = bitmask64( vcgeq_u8( a, lead3 ), vcgeq_u8( b, lead3 ), vcgeq_u8( c, lead3 ), vcgeq_u8( d, lead3 ) );
		const bool has4  = vmaxvq_u8( vcgeq_u8( vmaxq_u8( vmaxq_u8( a, b ), vmaxq_u8( c, d ) ), vdupq_n_u8( 0xf0 ) ) ) != 0;
		return { continuation, leads, three, has4 };
#else
	#if AMD64_TARGET
		if ( auto classified = x86::classify_block( src ) )
			return *classified;
	#endif
		const auto input = xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, 64>>( src, 64 );
		return { ( ( input & uint8_t( 0xc0 ) ) == uint8_t( 0x80 ) ).to_ullong(), ( input >= uint8_t( 0xc0 ) ).to_ullong(), ( input >= uint8_t( 0xe0 ) ).to_ullong(), xstd::simd::any_of( input >= uint8_t( 0xf0 ) ) };
#endif
	}

	// Masks that identify which four-byte sequences produce two UTF-16 units:
	// four-byte leads, those with any low three bits set, and bytes with any 0x30 bit set.
	//
	FORCE_INLINE inline std::tuple<uint64_t, uint64_t, uint64_t> utf8_four_u8x64( const uint8_t* src ) {
#if ARM64_TARGET
		const auto a = vld1q_u8( src ), b = vld1q_u8( src + 16 ), c = vld1q_u8( src + 32 ), d = vld1q_u8( src + 48 );
		const auto lead = vdupq_n_u8( 0xf0 ), high = vdupq_n_u8( 0x07 ), low = vdupq_n_u8( 0x30 );
		const auto four  = bitmask64( vcgeq_u8( a, lead ), vcgeq_u8( b, lead ), vcgeq_u8( c, lead ), vcgeq_u8( d, lead ) );
		const auto plane = bitmask64( vtstq_u8( a, high ), vtstq_u8( b, high ), vtstq_u8( c, high ), vtstq_u8( d, high ) );
		const auto next  = bitmask64( vtstq_u8( a, low ), vtstq_u8( b, low ), vtstq_u8( c, low ), vtstq_u8( d, low ) );
#else
		const auto input = xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, 64>>( src, 64 );
		const auto four  = ( input >= uint8_t( 0xf0 ) ).to_ullong();
		const auto plane = ( ( input & uint8_t( 0x07 ) ) != uint8_t( 0 ) ).to_ullong();
		const auto next  = ( ( input & uint8_t( 0x30 ) ) != uint8_t( 0 ) ).to_ullong();
#endif
		return { four, four & plane, next };
	}

	// Position of set bit k, lowest first. x must have more than k set bits.
	//
	inline uint32_t nth_set_bit( uint64_t x, uint32_t k ) {
#if XSTD_HW_PDEP_PEXT
		return std::countr_zero( uint64_t( _pdep_u64( uint64_t( 1 ) << k, x ) ) );
#else
		uint32_t base = 0;
		for ( ;; ) {
			const auto ones = uint32_t( std::popcount( x & 0xff ) );
			if ( k < ones )
				break;
			k -= ones;
			x >>= 8;
			base += 8;
		}
		for ( uint32_t i = 0; i < k; ++i )
			x &= x - 1;
		return base + std::countr_zero( x );
#endif
	}

	// Widen 64 ASCII bytes after checking all four registers together.
	template<typename U>
	FORCE_INLINE inline bool ascii_u8_to_units( const uint8_t* src, U* dst ) {
		const auto a = load_u8x16( src ), b = load_u8x16( src + 16 ), c = load_u8x16( src + 32 ), d = load_u8x16( src + 48 );
		if ( xstd::simd::reduce_max( ( a | b ) | ( c | d ) ) > 0x7f )
			return false;
		auto store = []( u8x16 bytes, U* out ) {
#if ARM64_TARGET
			if constexpr ( std::same_as<U, uint16_t> && std::endian::native == std::endian::little ) {
				// Interleave zero high bytes without materializing the widened lanes.
				const uint8x16x2_t pairs{ { xstd::simd_to_native<uint8x16_t>( bytes ), vdupq_n_u8( 0 ) } };
				vst2q_u8( reinterpret_cast<uint8_t*>( out ), pairs );
			} else
#endif
			{
				xstd::simd::unchecked_store( xstd::simd_cast<U>( bytes ), out, 16 );
			}
		};
		store( a, dst );
		store( b, dst + 16 );
		store( c, dst + 32 );
		store( d, dst + 48 );
		return true;
	}

	// Continue an ASCII streak without carrying the mixed decoder's state through the widening loop.
	template<typename U>
	NO_INLINE inline size_t ascii_u8_to_units_prefix( const uint8_t* src, U* dst, size_t count ) {
		const auto end = count & ~size_t( 63 );
		size_t i       = 0;
		while ( i != end && ascii_u8_to_units( src + i, dst + i ) )
			i += 64;
		return i;
	}

	FORCE_INLINE inline std::pair<u8x16, u8x16> deinterleave_utf8_2( u8x16 a, u8x16 b ) {
		return { swizzle<0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30>( a, b ), swizzle<1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31>( a, b ) };
	}
	FORCE_INLINE inline u16x16 decode_utf8_2x16( u8x16 leads, u8x16 tails ) { return ( xstd::simd_cast<uint16_t>( leads & uint8_t( 0x1f ) ) << 6 ) | xstd::simd_cast<uint16_t>( tails & uint8_t( 0x3f ) ); }

	// Convert 32 consecutive two-byte UTF-8 sequences.
	//
	template<typename U>
	FORCE_INLINE inline bool utf8_2x32_to_units( const uint8_t* src, U* dst ) {
		const auto [ lead0, tail0 ] = deinterleave_utf8_2( load_u8x16( src ), load_u8x16( src + 16 ) );
		const auto [ lead1, tail1 ] = deinterleave_utf8_2( load_u8x16( src + 32 ), load_u8x16( src + 48 ) );
		const auto range            = ( lead0 - uint8_t( 0x80 ) ) | ( lead1 - uint8_t( 0x80 ) );
		if ( !xstd::simd::none_of( ( range > uint8_t( 0x5f ) ) ) )
			return false;
		xstd::simd::unchecked_store( xstd::simd_cast<U>( decode_utf8_2x16( lead0, tail0 ) ), dst, decltype( xstd::simd_cast<U>( decode_utf8_2x16( lead0, tail0 ) ) )::size() );
		xstd::simd::unchecked_store( xstd::simd_cast<U>( decode_utf8_2x16( lead1, tail1 ) ), dst + 16, decltype( xstd::simd_cast<U>( decode_utf8_2x16( lead1, tail1 ) ) )::size() );
		return true;
	}

	// The first, second and third bytes of 16 three-byte sequences, each in a vector.
	//
	FORCE_INLINE inline std::tuple<u8x16, u8x16, u8x16> load_utf8_3x16( const uint8_t* src ) {
#if ARM64_TARGET
	#if GNU_COMPILER && __GNUC__ <= 13
		// Inlining through a span can leave the LD3 address as a subregister
		// of the span's 128-bit register. GCC 13 cannot recognize that insn.
		//
		src = black_box( src );
	#endif
		const auto lanes = vld3q_u8( src );
		return { xstd::simd_from_native<u8x16>( lanes.val[ 0 ] ), xstd::simd_from_native<u8x16>( lanes.val[ 1 ] ), xstd::simd_from_native<u8x16>( lanes.val[ 2 ] ) };
#else
		const auto a = load_u8x16( src ), b = load_u8x16( src + 16 ), c = load_u8x16( src + 32 );
		const auto lead_lo   = swizzle<0, 3, 6, 9, 12, 15, 18, 21>( a, b );
		const auto lead_hi   = swizzle<8, 11, 14, 17, 20, 23, 26, 29>( b, c );
		const auto middle_lo = swizzle<1, 4, 7, 10, 13, 16, 19, 22>( a, b );
		const auto middle_hi = swizzle<9, 12, 15, 18, 21, 24, 27, 30>( b, c );
		const auto tail_lo   = swizzle<2, 5, 8, 11, 14, 17, 20, 23>( a, b );
		const auto tail_hi   = swizzle<10, 13, 16, 19, 22, 25, 28, 31>( b, c );
		return { combine_u8x8( lead_lo, lead_hi ), combine_u8x8( middle_lo, middle_hi ), combine_u8x8( tail_lo, tail_hi ) };
#endif
	}
	FORCE_INLINE inline bool valid_utf8_3x16( u8x16 leads, u8x16 middles, u8x16 tails ) {
		return xstd::simd::none_of( ( ( leads - uint8_t( 0xe0 ) ) > uint8_t( 0x0f ) ) ) && xstd::simd::none_of( ( ( middles & uint8_t( 0xc0 ) ) != uint8_t( 0x80 ) ) ) &&
			   xstd::simd::none_of( ( ( tails & uint8_t( 0xc0 ) ) != uint8_t( 0x80 ) ) );
	}

	// Decode 16 three-byte sequences split by load_utf8_3x16, trusting their shape.
	//
	FORCE_INLINE inline u16x16 decode_utf8_3x16( u8x16 leads, u8x16 middles, u8x16 tails ) {
		return ( xstd::simd_cast<uint16_t>( leads & uint8_t( 0x0f ) ) << 12 ) | ( xstd::simd_cast<uint16_t>( middles & uint8_t( 0x3f ) ) << 6 ) | xstd::simd_cast<uint16_t>( tails & uint8_t( 0x3f ) );
	}

	// Convert 16 consecutive three-byte UTF-8 sequences.
	//
	template<typename U>
	FORCE_INLINE inline bool utf8_3x16_to_units( const uint8_t* src, U* dst ) {
		const auto [ leads, middles, tails ] = load_utf8_3x16( src );
		if ( !valid_utf8_3x16( leads, middles, tails ) )
			return false;
		xstd::simd::unchecked_store( xstd::simd_cast<U>( decode_utf8_3x16( leads, middles, tails ) ), dst, decltype( xstd::simd_cast<U>( decode_utf8_3x16( leads, middles, tails ) ) )::size() );
		return true;
	}

	// Convert 16 consecutive four-byte UTF-8 sequences yielding supplementary codepoints.
	//
	template<typename U>
	FORCE_INLINE inline bool utf8_4x16_to_units( const uint8_t* src, U* dst ) {
		// Each dword holds one input sequence. Extract its four payloads
		// in place instead of shuffling them into separate byte vectors.
		constexpr bool le = std::endian::native == std::endian::little;
		const auto words  = xstd::simd_bit_cast<uint32_t>( xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, 64>>( src, 64 ) );
		const auto lead   = words >> ( le ? 0 : 24 );
		if ( !xstd::simd::none_of( ( ( lead & uint32_t( 0xf0 ) ) != uint32_t( 0xf0 ) ) ) )
			return false;
		const auto cp =
			( ( lead & uint32_t( 0x07 ) ) << 18 ) | ( ( ( words >> ( le ? 8 : 16 ) ) & uint32_t( 0x3f ) ) << 12 ) | ( ( ( words >> ( le ? 16 : 8 ) ) & uint32_t( 0x3f ) ) << 6 ) | ( ( words >> ( le ? 24 : 0 ) ) & uint32_t( 0x3f ) );
		if ( !xstd::simd::none_of( ( cp <= uint32_t( 0xffff ) ) ) )
			return false;
		if constexpr ( sizeof( U ) == 2 ) {
			const auto adjusted = cp - uint32_t( 0x10000 );
			const auto hi       = ( adjusted >> 10 ) | uint32_t( 0xd800 );
			const auto lo       = ( adjusted & uint32_t( 0x03ff ) ) | uint32_t( 0xdc00 );
			const auto pairs    = ( hi << ( le ? 0 : 16 ) ) | ( lo << ( le ? 16 : 0 ) );
			xstd::simd::unchecked_store( xstd::simd_bit_cast<uint16_t>( pairs ), dst, decltype( xstd::simd_bit_cast<uint16_t>( pairs ) )::size() );
		} else {
			xstd::simd::unchecked_store( cp, dst, decltype( cp )::size() );
		}
		return true;
	}

	FORCE_INLINE inline std::pair<u8x16, u8x16> pack_utf8_2x16( u16x8 a, u16x8 b ) {
		const auto lead = combine_u8x8( xstd::simd_cast<uint8_t>( ( a >> 6 ) | uint16_t( 0xc0 ) ), xstd::simd_cast<uint8_t>( ( b >> 6 ) | uint16_t( 0xc0 ) ) );
		const auto tail = combine_u8x8( xstd::simd_cast<uint8_t>( ( a & uint16_t( 0x3f ) ) | uint16_t( 0x80 ) ), xstd::simd_cast<uint8_t>( ( b & uint16_t( 0x3f ) ) | uint16_t( 0x80 ) ) );
		return { lead, tail };
	}
	FORCE_INLINE inline std::tuple<u8x16, u8x16, u8x16> pack_utf8_3x16( u16x8 a, u16x8 b ) {
		const auto lead   = combine_u8x8( xstd::simd_cast<uint8_t>( ( a >> 12 ) | uint16_t( 0xe0 ) ), xstd::simd_cast<uint8_t>( ( b >> 12 ) | uint16_t( 0xe0 ) ) );
		const auto middle = combine_u8x8( xstd::simd_cast<uint8_t>( ( ( a >> 6 ) & uint16_t( 0x3f ) ) | uint16_t( 0x80 ) ), xstd::simd_cast<uint8_t>( ( ( b >> 6 ) & uint16_t( 0x3f ) ) | uint16_t( 0x80 ) ) );
		const auto tail   = combine_u8x8( xstd::simd_cast<uint8_t>( ( a & uint16_t( 0x3f ) ) | uint16_t( 0x80 ) ), xstd::simd_cast<uint8_t>( ( b & uint16_t( 0x3f ) ) | uint16_t( 0x80 ) ) );
		return { lead, middle, tail };
	}
	FORCE_INLINE inline u8x16 pack_utf8_4x4( u32x4 cp ) {
		const auto lead   = ( cp >> 18 ) | uint32_t( 0xf0 );
		const auto second = ( ( ( cp >> 12 ) & uint32_t( 0x3f ) ) | uint32_t( 0x80 ) ) << 8;
		const auto third  = ( ( ( cp >> 6 ) & uint32_t( 0x3f ) ) | uint32_t( 0x80 ) ) << 16;
		const auto tail   = ( ( cp & uint32_t( 0x3f ) ) | uint32_t( 0x80 ) ) << 24;
		return xstd::simd_bit_cast<uint8_t>( ( lead | second | third | tail ) );
	}

	// Convert 32 codepoints in U+0080..=U+07FF to two-byte UTF-8.
	//
	FORCE_INLINE inline bool utf16_2x32_to_utf8( const uint16_t* src, uint8_t* dst ) {
		const auto a = load_u16x8( src ), b = load_u16x8( src + 8 ), c = load_u16x8( src + 16 ), d = load_u16x8( src + 24 );
		const auto min = xstd::simd::reduce_min( xstd::simd::min( xstd::simd::min( a, b ), xstd::simd::min( c, d ) ) );
		const auto max = xstd::simd::reduce_max( xstd::simd::max( xstd::simd::max( a, b ), xstd::simd::max( c, d ) ) );
		if ( min < 0x80 || max > 0x07ff )
			return false;
		const auto [ lead0, tail0 ] = pack_utf8_2x16( a, b );
		const auto [ lead1, tail1 ] = pack_utf8_2x16( c, d );
		store_utf8_2x16( lead0, tail0, dst );
		store_utf8_2x16( lead1, tail1, dst + 32 );
		return true;
	}
	FORCE_INLINE inline size_t utf16_one_two_half_to_utf8( u16x8 input, uint8_t* dst ) {
		const auto ascii   = input <= uint16_t( 0x7f );
		const auto encoded = ( input >> 6 ) | ( ( input & uint16_t( 0x003f ) ) << 8 ) | uint16_t( 0x80c0 );
		const auto pairs   = xstd::simd::select( ascii, input, encoded );
		const auto& row    = tables::UTF16_ONE_TWO[ ascii.to_ullong() ];
		store_u8x16( dst, shuffle_u8x16( xstd::simd_bit_cast<uint8_t>( pairs ), row.shuffle ) );
		return row.written;
	}
	FORCE_INLINE inline size_t utf16_3_to_utf8( u16x8 input, uint8_t* dst ) {
		const auto [ out0, written0, out1, written1 ] = pack_utf16_1_2_3( input );
		store_u8x16( dst, out0 );
		store_u8x16( dst + written0, out1 );
		return written0 + written1;
	}

	// Encode eight codepoints already known to occupy three UTF-8 bytes.
	FORCE_INLINE inline void utf16_3x8_to_utf8( u16x8 input, uint8_t* dst ) {
		const auto lead   = xstd::simd_cast<uint8_t>( ( input >> 12 ) | uint16_t( 0xe0 ) );
		const auto middle = xstd::simd_cast<uint8_t>( ( ( input >> 6 ) & uint16_t( 0x3f ) ) | uint16_t( 0x80 ) );
		const auto tail   = xstd::simd_cast<uint8_t>( ( input & uint16_t( 0x3f ) ) | uint16_t( 0x80 ) );
		store_utf8_3x8( lead, middle, tail, dst );
	}
	FORCE_INLINE inline size_t utf16_bmp_half_to_utf8( u16x8 input, uint16_t max, uint8_t* dst ) {
		if ( max <= 0x7f ) {
			xstd::simd::unchecked_store( xstd::simd_cast<uint8_t>( input ), dst, decltype( xstd::simd_cast<uint8_t>( input ) )::size() );
			return 8;
		}
		if ( max <= 0x07ff )
			return utf16_one_two_half_to_utf8( input, dst );
		if ( xstd::simd::reduce_min( input ) >= 0x0800 ) {
			utf16_3x8_to_utf8( input, dst );
			return 24;
		}
		return utf16_3_to_utf8( input, dst );
	}

	// Convert one validated non-surrogate UTF-16 block already in registers.
	//
	FORCE_INLINE inline size_t utf16_block_to_utf8( u16x8 a, u16x8 b, uint16_t max_a, uint16_t max_b, uint8_t* dst ) {
		const auto written = utf16_bmp_half_to_utf8( a, max_a, dst );
		return written + utf16_bmp_half_to_utf8( b, max_b, dst + written );
	}

	// Convert 16 non-surrogate BMP UTF-16 codepoints to three-byte UTF-8.
	//
	FORCE_INLINE inline bool utf16_3x16_to_utf8( const uint16_t* src, uint8_t* dst ) {
		const auto a = load_u16x8( src ), b = load_u16x8( src + 8 );
		const auto range     = xstd::simd::max( a - uint16_t( 0x0800 ), b - uint16_t( 0x0800 ) );
		const auto surrogate = ( ( a & uint16_t( 0xf800 ) ) == uint16_t( 0xd800 ) ) | ( ( b & uint16_t( 0xf800 ) ) == uint16_t( 0xd800 ) );
		if ( !xstd::simd::none_of( ( range > uint16_t( 0xf7ff ) ) ) || !xstd::simd::none_of( surrogate ) )
			return false;
		const auto [ lead, middle, tail ] = pack_utf8_3x16( a, b );
		store_utf8_3x16( lead, middle, tail, dst );
		return true;
	}

#if ARM64_TARGET
	NO_INLINE inline bool utf16_is_sparse_three( const uint16_t* src ) {
		const auto a = load_u16x8( src ), b = load_u16x8( src + 8 ), c = load_u16x8( src + 16 ), d = load_u16x8( src + 24 );
		const auto e = load_u16x8( src + 32 ), f = load_u16x8( src + 40 ), g = load_u16x8( src + 48 ), h = load_u16x8( src + 56 );
		const auto below_three = std::popcount( ( a < uint16_t( 0x0800 ) ).to_ullong() ) + std::popcount( ( b < uint16_t( 0x0800 ) ).to_ullong() ) + std::popcount( ( c < uint16_t( 0x0800 ) ).to_ullong() ) +
								 std::popcount( ( d < uint16_t( 0x0800 ) ).to_ullong() ) + std::popcount( ( e < uint16_t( 0x0800 ) ).to_ullong() ) + std::popcount( ( f < uint16_t( 0x0800 ) ).to_ullong() ) +
								 std::popcount( ( g < uint16_t( 0x0800 ) ).to_ullong() ) + std::popcount( ( h < uint16_t( 0x0800 ) ).to_ullong() );
		return below_three <= 8;
	}
	NO_INLINE inline std::pair<size_t, size_t> utf16_sparse_three_prefix( const uint16_t* src, size_t len, uint8_t* dst ) {
		size_t i = 0, o = 0;
		while ( len - i >= 8 ) {
			if ( len - i >= 16 && utf16_3x16_to_utf8( src + i, dst + o ) ) {
				i += 16;
				o += 48;
				continue;
			}
			const auto units = load_u16x8( src + i );
			const auto max   = max_u16x8( units );
			if ( max >= 0xd800 && !xstd::simd::none_of( ( ( units & uint16_t( 0xf800 ) ) == uint16_t( 0xd800 ) ) ) )
				break;
			if ( xstd::simd::reduce_min( units ) >= 0x0800 ) {
				utf16_3x8_to_utf8( units, dst + o );
				o += 24;
			} else {
				o += utf16_3_to_utf8( units, dst + o );
			}
			i += 8;
		}
		return { i, o };
	}
#endif

	FORCE_INLINE inline std::pair<size_t, size_t> utf16_one_two_prefix( const uint16_t* src, size_t len, uint8_t* dst ) {
		size_t i = 0, o = 0;
		while ( len - i >= 64 ) {
			const auto a = load_u16x8( src + i ), b = load_u16x8( src + i + 8 ), c = load_u16x8( src + i + 16 ), d = load_u16x8( src + i + 24 );
			const auto e = load_u16x8( src + i + 32 ), f = load_u16x8( src + i + 40 ), g = load_u16x8( src + i + 48 ), h = load_u16x8( src + i + 56 );
			const auto max = xstd::simd::reduce_max( xstd::simd::max( xstd::simd::max( xstd::simd::max( a, b ), xstd::simd::max( c, d ) ), xstd::simd::max( xstd::simd::max( e, f ), xstd::simd::max( g, h ) ) ) );
			if ( max > 0x07ff )
				break;
			o += utf16_one_two_half_to_utf8( a, dst + o );
			o += utf16_one_two_half_to_utf8( b, dst + o );
			o += utf16_one_two_half_to_utf8( c, dst + o );
			o += utf16_one_two_half_to_utf8( d, dst + o );
			o += utf16_one_two_half_to_utf8( e, dst + o );
			o += utf16_one_two_half_to_utf8( f, dst + o );
			o += utf16_one_two_half_to_utf8( g, dst + o );
			o += utf16_one_two_half_to_utf8( h, dst + o );
			i += 64;
		}
		return { i, o };
	}

	// Convert non-surrogate UTF-16 blocks until the first unsupported block.
	//
	FORCE_INLINE inline std::pair<size_t, size_t> utf16_fast_prefix( const uint16_t* src, size_t len, uint8_t* dst, size_t dst_len ) {
		if ( len > ( ( std::numeric_limits<size_t>::max )() - 16 ) / 3 || dst_len < len * 3 + 16 )
			return { 0, 0 };
#if AMD64_TARGET
		if ( x86::available() )
			return { 0, 0 };
#endif
		if ( len >= 64 ) {
			const auto a = load_u16x8( src ), b = load_u16x8( src + 8 ), c = load_u16x8( src + 16 ), d = load_u16x8( src + 24 );
			const auto e = load_u16x8( src + 32 ), f = load_u16x8( src + 40 ), g = load_u16x8( src + 48 ), h = load_u16x8( src + 56 );
			const auto min = xstd::simd::reduce_min( xstd::simd::min( xstd::simd::min( xstd::simd::min( a, b ), xstd::simd::min( c, d ) ), xstd::simd::min( xstd::simd::min( e, f ), xstd::simd::min( g, h ) ) ) );
			const auto max = xstd::simd::reduce_max( xstd::simd::max( xstd::simd::max( xstd::simd::max( a, b ), xstd::simd::max( c, d ) ), xstd::simd::max( xstd::simd::max( e, f ), xstd::simd::max( g, h ) ) ) );
			if ( max <= 0x07ff ) {
				if ( min >= 0x80 )
					return { 0, 0 };
				const auto non_ascii = std::popcount( ( a > uint16_t( 0x7f ) ).to_ullong() ) + std::popcount( ( b > uint16_t( 0x7f ) ).to_ullong() ) + std::popcount( ( c > uint16_t( 0x7f ) ).to_ullong() ) +
									   std::popcount( ( d > uint16_t( 0x7f ) ).to_ullong() ) + std::popcount( ( e > uint16_t( 0x7f ) ).to_ullong() ) + std::popcount( ( f > uint16_t( 0x7f ) ).to_ullong() ) +
									   std::popcount( ( g > uint16_t( 0x7f ) ).to_ullong() ) + std::popcount( ( h > uint16_t( 0x7f ) ).to_ullong() );
				if ( non_ascii >= 32 )
					return utf16_one_two_prefix( src, len, dst );
			}
			if ( min >= 0x0800 && ( max < 0xd800 || min > 0xdfff ) )
				return { 0, 0 };
#if ARM64_TARGET
			if ( max >= 0x0800 && utf16_is_sparse_three( src ) )
				return utf16_sparse_three_prefix( src, len, dst );
#endif
		}
		size_t i = 0, o = 0;
		while ( len - i >= 8 ) {
			auto units = load_u16x8( src + i );
			auto max   = max_u16x8( units );
			if ( ( max & 0xff80 ) == 0 ) {
				if ( len - i < 16 ) {
					xstd::simd::unchecked_store( xstd::simd_cast<uint8_t>( units ), dst + o, decltype( xstd::simd_cast<uint8_t>( units ) )::size() );
					i += 8;
					o += 8;
					continue;
				}
				const auto next     = load_u16x8( src + i + 8 );
				const auto next_max = max_u16x8( next );
				if ( ( next_max & 0xff80 ) == 0 ) {
					store_u8x16( dst + o, combine_u8x8( xstd::simd_cast<uint8_t>( units ), xstd::simd_cast<uint8_t>( next ) ) );
					i += 16;
					o += 16;
					continue;
				}
				xstd::simd::unchecked_store( xstd::simd_cast<uint8_t>( units ), dst + o, decltype( xstd::simd_cast<uint8_t>( units ) )::size() );
				i += 8;
				o += 8;
				units = next;
				max   = next_max;
			}
			if ( ( max & 0xf800 ) == 0 ) {
				o += utf16_one_two_half_to_utf8( units, dst + o );
				i += 8;
				continue;
			}
			if ( max < 0xd800 ) {
				o += utf16_3_to_utf8( units, dst + o );
				i += 8;
				continue;
			}
			if ( !xstd::simd::none_of( ( ( units & uint16_t( 0xf800 ) ) == uint16_t( 0xd800 ) ) ) )
				break;
			o += utf16_3_to_utf8( units, dst + o );
			i += 8;
		}
		return { i, o };
	}

	// Convert 16 UTF-16 surrogate pairs to four-byte UTF-8.
	//
	FORCE_INLINE inline bool utf16_4x16_to_utf8( const uint16_t* src, uint8_t* dst ) {
		const auto a = load_u16x8( src ), b = load_u16x8( src + 8 ), c = load_u16x8( src + 16 ), d = load_u16x8( src + 24 );
		const auto parts      = []( u16x8 input ) { return std::pair{ swizzle<0, 2, 4, 6>( input ), swizzle<1, 3, 5, 7>( input ) }; };
		const auto [ ah, al ] = parts( a );
		const auto [ bh, bl ] = parts( b );
		const auto [ ch, cl ] = parts( c );
		const auto [ dh, dl ] = parts( d );
		const auto valid      = []( u16x4 hi, u16x4 lo ) { return ( ( hi & uint16_t( 0xfc00 ) ) == uint16_t( 0xd800 ) ) & ( ( lo & uint16_t( 0xfc00 ) ) == uint16_t( 0xdc00 ) ); };
		if ( !xstd::simd::none_of( ( !( valid( ah, al ) & valid( bh, bl ) & valid( ch, cl ) & valid( dh, dl ) ) ) ) )
			return false;
		const auto decode = []( u16x4 hi, u16x4 lo ) { return ( ( xstd::simd_cast<uint32_t>( hi ) - uint16_t( 0xd800 ) ) << 10 ) + ( xstd::simd_cast<uint32_t>( lo ) - uint16_t( 0xdc00 ) ) + uint32_t( 0x10000 ); };
		store_u8x16( dst, pack_utf8_4x4( decode( ah, al ) ) );
		store_u8x16( dst + 16, pack_utf8_4x4( decode( bh, bl ) ) );
		store_u8x16( dst + 32, pack_utf8_4x4( decode( ch, cl ) ) );
		store_u8x16( dst + 48, pack_utf8_4x4( decode( dh, dl ) ) );
		return true;
	}

	// Convert 16 UTF-32 codepoints in U+0080..=U+07FF to UTF-8.
	//
	FORCE_INLINE inline bool utf32_2x16_to_utf8( const uint32_t* src, uint8_t* dst ) {
		const auto a = load_u32x4( src ), b = load_u32x4( src + 4 ), c = load_u32x4( src + 8 ), d = load_u32x4( src + 12 );
		const auto min = xstd::simd::reduce_min( xstd::simd::min( xstd::simd::min( a, b ), xstd::simd::min( c, d ) ) );
		const auto max = xstd::simd::reduce_max( xstd::simd::max( xstd::simd::max( a, b ), xstd::simd::max( c, d ) ) );
		if ( min < 0x80 || max > 0x07ff )
			return false;
		const auto lo             = combine_u16x4( xstd::simd_cast<uint16_t>( a ), xstd::simd_cast<uint16_t>( b ) );
		const auto hi             = combine_u16x4( xstd::simd_cast<uint16_t>( c ), xstd::simd_cast<uint16_t>( d ) );
		const auto [ lead, tail ] = pack_utf8_2x16( lo, hi );
		store_utf8_2x16( lead, tail, dst );
		return true;
	}

	// Convert 16 UTF-32 codepoints in U+0800..=U+FFFF to UTF-8.
	//
	template<bool Strict>
	FORCE_INLINE inline bool utf32_3x16_to_utf8( const uint32_t* src, uint8_t* dst ) {
		const auto a = load_u32x4( src ), b = load_u32x4( src + 4 ), c = load_u32x4( src + 8 ), d = load_u32x4( src + 12 );
		const auto min = xstd::simd::reduce_min( xstd::simd::min( xstd::simd::min( a, b ), xstd::simd::min( c, d ) ) );
		const auto max = xstd::simd::reduce_max( xstd::simd::max( xstd::simd::max( a, b ), xstd::simd::max( c, d ) ) );
		if ( min < 0x0800 || max > 0xffff )
			return false;
		if constexpr ( Strict ) {
			if ( max >= 0xd800 && min <= 0xdfff ) {
				const auto surrogate = []( u32x4 v ) { return ( v ^ uint32_t( 0xd800 ) ) < uint32_t( 0x800 ); };
				if ( !xstd::simd::none_of( ( surrogate( a ) | surrogate( b ) | surrogate( c ) | surrogate( d ) ) ) )
					return false;
			}
		}
		const auto lo                     = combine_u16x4( xstd::simd_cast<uint16_t>( a ), xstd::simd_cast<uint16_t>( b ) );
		const auto hi                     = combine_u16x4( xstd::simd_cast<uint16_t>( c ), xstd::simd_cast<uint16_t>( d ) );
		const auto [ lead, middle, tail ] = pack_utf8_3x16( lo, hi );
		store_utf8_3x16( lead, middle, tail, dst );
		return true;
	}

	// Convert 16 UTF-32 codepoints in U+10000..=U+10FFFF to UTF-8.
	//
	FORCE_INLINE inline bool utf32_4x16_to_utf8( const uint32_t* src, uint8_t* dst ) {
		const auto a = load_u32x4( src ), b = load_u32x4( src + 4 ), c = load_u32x4( src + 8 ), d = load_u32x4( src + 12 );
		const auto min = xstd::simd::reduce_min( xstd::simd::min( xstd::simd::min( a, b ), xstd::simd::min( c, d ) ) );
		const auto max = xstd::simd::reduce_max( xstd::simd::max( xstd::simd::max( a, b ), xstd::simd::max( c, d ) ) );
		if ( min < 0x10000 || max > 0x10ffff )
			return false;
		store_u8x16( dst, pack_utf8_4x4( a ) );
		store_u8x16( dst + 16, pack_utf8_4x4( b ) );
		store_u8x16( dst + 32, pack_utf8_4x4( c ) );
		store_u8x16( dst + 48, pack_utf8_4x4( d ) );
		return true;
	}

	// Decode an arbitrary one-to-three-byte block when profitable compaction is available.
	//
	FORCE_INLINE inline std::optional<std::pair<size_t, size_t>> utf8_block_to_utf16( const uint8_t* src, uint16_t* dst, uint64_t continuation, uint64_t leads, uint64_t three ) {
#if AMD64_TARGET
		return x86::utf8_block_to_utf16( src, dst, continuation, leads, three );
#else
		( void ) src;
		( void ) dst;
		( void ) continuation;
		( void ) leads;
		( void ) three;
		return std::nullopt;
#endif
	}
	FORCE_INLINE inline std::optional<size_t> utf8_block_to_utf32( const uint8_t* src, uint32_t* dst, uint64_t continuation, uint64_t leads, uint64_t three ) {
#if AMD64_TARGET
		return x86::utf8_block_to_utf32( src, dst, continuation, leads, three );
#else
		( void ) src;
		( void ) dst;
		( void ) continuation;
		( void ) leads;
		( void ) three;
		return std::nullopt;
#endif
	}
};
