#pragma once
#include "tables.hpp"
#include "x86.hpp"
#include "../xvector.hpp"
#include <bit>
#include <limits>
#include <optional>
#include <tuple>
#include <utility>
#if ARM64_TARGET
	#include <arm_neon.h>
#elif AMD64_TARGET
	#include <immintrin.h>
#endif

// Native-endian fixed-pattern transcode kernels.
//
namespace xstd::impl::utf::kernel {
	using u8x8      = xvec<uint8_t, 8>;
	using u8x16     = xvec<uint8_t, 16>;
	using u16x4     = xvec<uint16_t, 4>;
	using u16x8     = xvec<uint16_t, 8>;
	using u16x16    = xvec<uint16_t, 16>;
	using u32x4     = xvec<uint32_t, 4>;
	using u32x16    = xvec<uint32_t, 16>;
	using byte_pack = std::tuple<u8x16, size_t, u8x16, size_t>;

	template<int... I, typename T, size_t N>
	FORCE_INLINE inline auto swizzle( xvec<T, N> a, xvec<T, N> b ) {
		return a.shuffle( b, std::integer_sequence<int, I...>{} );
	}
	template<int... I, typename T, size_t N>
	FORCE_INLINE inline auto swizzle( xvec<T, N> a ) {
		return swizzle<I...>( a, a );
	}

	FORCE_INLINE inline u8x16 load_u8x16( const uint8_t* src ) { return u8x16::load( src ); }
	FORCE_INLINE inline u16x8 load_u16x8( const uint16_t* src ) { return u16x8::load( src ); }
	FORCE_INLINE inline u32x4 load_u32x4( const uint32_t* src ) { return u32x4::load( src ); }
	FORCE_INLINE inline void store_u16x8( uint16_t* dst, u16x8 value ) { store_misaligned( dst, value ); }
	FORCE_INLINE inline void store_u16x16( uint16_t* dst, u16x16 value ) { store_misaligned( dst, value ); }
	FORCE_INLINE inline void store_u32x4( uint32_t* dst, u32x4 value ) { store_misaligned( dst, value ); }
	FORCE_INLINE inline void store_u32x16( uint32_t* dst, u32x16 value ) { store_misaligned( dst, value ); }
	FORCE_INLINE inline void store_u8x16( uint8_t* dst, u8x16 value ) { store_misaligned( dst, value ); }

	FORCE_INLINE inline u8x16 combine_u8x8( u8x8 low, u8x8 high ) { return swizzle<0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15>( low, high ); }
#if !ARM64_TARGET
	FORCE_INLINE inline std::pair<u8x8, u8x8> split_u8x16( u8x16 value ) { return { value.slice<0, 8>(), value.slice<8, 8>() }; }
#endif
	FORCE_INLINE inline u16x8 combine_u16x4( u16x4 low, u16x4 high ) { return swizzle<0, 1, 2, 3, 4, 5, 6, 7>( low, high ); }

	FORCE_INLINE inline void store_utf8_2x16( u8x16 lead, u8x16 tail, uint8_t* dst ) {
		store_misaligned( dst, swizzle<0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23, 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31>( lead, tail ) );
	}
	FORCE_INLINE inline void store_utf8_3x8( u8x8 lead, u8x8 middle, u8x8 tail, uint8_t* dst ) {
		const auto lm = swizzle<0, 8, 1, 9, 2, 10, 3, 11, 4, 12, 5, 13, 6, 14, 7, 15>( lead, middle );
		const auto tt = swizzle<0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7>( tail );
		store_u8x16( dst, swizzle<0, 1, 16, 2, 3, 17, 4, 5, 18, 6, 7, 19, 8, 9, 20, 10>( lm, tt ) );
		store_misaligned( dst + 16, swizzle<11, 21, 12, 13, 22, 14, 15, 23>( lm, tt ) );
	}
	FORCE_INLINE inline void store_utf8_3x16( u8x16 lead, u8x16 middle, u8x16 tail, uint8_t* dst ) {
#if ARM64_TARGET
		vst3q_u8( dst, ( uint8x16x3_t{ { bit_cast<uint8x16_t>( lead._nat ), bit_cast<uint8x16_t>( middle._nat ), bit_cast<uint8x16_t>( tail._nat ) } } ) );
#else
		const auto [ lead_lo, lead_hi ]     = split_u8x16( lead );
		const auto [ middle_lo, middle_hi ] = split_u8x16( middle );
		const auto [ tail_lo, tail_hi ]     = split_u8x16( tail );
		store_utf8_3x8( lead_lo, middle_lo, tail_lo, dst );
		store_utf8_3x8( lead_hi, middle_hi, tail_hi, dst + 24 );
#endif
	}

#if AMD64_TARGET
	FORCE_INLINE inline u8x16 lookup_ssse3( u8x16 table, u8x16 indexes ) { return u8x16( std::in_place, bit_cast<u8x16::native_type>( _mm_shuffle_epi8( bit_cast<__m128i>( table._nat ), bit_cast<__m128i>( indexes._nat ) ) ) ); }
#endif

	// Lane i is table[indexes[i]] for indexes below 16; 0xff zero-fills.
	//
	FORCE_INLINE inline u8x16 lookup_u8x16( u8x16 table, u8x16 indexes ) {
#if ARM64_TARGET
		return u8x16( std::in_place, bit_cast<u8x16::native_type>( vqtbl1q_u8( bit_cast<uint8x16_t>( table._nat ), bit_cast<uint8x16_t>( indexes._nat ) ) ) );
#elif AMD64_TARGET
		return lookup_ssse3( table, indexes );
#else
		u8x16 out{};
		for ( size_t i = 0; i != 16; ++i )
			out[ i ] = indexes[ i ] < 16 ? table[ indexes[ i ] ] : 0;
		return out;
#endif
	}
	FORCE_INLINE inline u8x16 shuffle_u8x16( u8x16 input, const std::array<uint8_t, 16>& indexes ) { return lookup_u8x16( input, u8x16::load( indexes.data() ) ); }

	FORCE_INLINE inline uint32_t max_u16x8( u16x8 value ) { return vec::reduce_max( value ); }
	FORCE_INLINE inline uint32_t sum_u16x8( u16x8 value ) { return vec::reduce_add( value ); }

	// The [ascii, cont] and [lead3, lead2/mid] byte pairs for eight BMP non-surrogates.
	//
	FORCE_INLINE inline std::pair<u16x8, u16x8> zip_halves( u16x8 v ) {
		const auto t2 = ( v & 0x7f ) | ( ( v & 0x3f ) << 8 ) | 0x8000;
		const auto s3 = ( v >> 12 ) | ( ( v & 0x0fc0 ) << 2 ) | 0xc0e0;
		const auto s4 = s3 ^ vec::select( v <= 0x07ff, u16x8{}, u16x8::broadcast( 0x4000 ) );
		return { t2, s4 };
	}

	// Compact eight four-byte zip groups into two UTF-8 halves.
	//
	FORCE_INLINE inline byte_pack pack_zip_groups( u16x8 t2, u16x8 s4, u16x8::cmp_t one, u16x8::cmp_t one_or_two ) {
		const auto z0 = swizzle<0, 8, 1, 9, 2, 10, 3, 11>( t2, s4 );
		const auto z1 = swizzle<4, 12, 5, 13, 6, 14, 7, 15>( t2, s4 );
		constexpr u16x8 ONE_W{ 0x0001, 0x0004, 0x0010, 0x0040, 0x0100, 0x0400, 0x1000, 0x4000 };
		constexpr u16x8 TWO_W{ 0x0002, 0x0008, 0x0020, 0x0080, 0x0200, 0x0800, 0x2000, 0x8000 };
		const auto mask  = sum_u16x8( vec::select( one, ONE_W, u16x8{} ) | vec::select( one_or_two, TWO_W, u16x8{} ) );
		const auto& row0 = tables::UTF8_ONE_TWO_THREE_PACK[ mask & 0xff ];
		const auto& row1 = tables::UTF8_ONE_TWO_THREE_PACK[ mask >> 8 ];
		return { shuffle_u8x16( z0.reinterpret<uint8_t>(), row0.shuffle ), row0.written, shuffle_u8x16( z1.reinterpret<uint8_t>(), row1.shuffle ), row1.written };
	}

	// Pack eight BMP non-surrogates into two compact UTF-8 halves.
	//
	FORCE_INLINE inline byte_pack pack_utf16_1_2_3( u16x8 v ) {
		const auto [ t2, s4 ] = zip_halves( v );
		return pack_zip_groups( t2, s4, v <= 0x7f, v <= 0x07ff );
	}

	// As above, but each paired surrogate half writes two UTF-8 bytes. `prev`
	// supplies each lane's preceding unit (including a partner in the prior block).
	//
	FORCE_INLINE inline byte_pack pack_utf16_pairs( u16x8 v, u16x8 prev ) {
		const auto kind               = v & 0xfc00;
		const auto high               = kind == 0xd800;
		const auto low                = kind == 0xdc00;
		const auto [ bmp_t2, bmp_s4 ] = zip_halves( v );
		const auto u                  = ( v & 0x3ff ) + 0x40;
		const auto t2                 = vec::select( high, ( ( u << 6 ) & 0x3f00 ) | 0x8000, bmp_t2 );
		const auto s4                 = vec::select( high, ( u & 0x0700 ) | 0xf000, vec::select( low, ( ( prev & 3 ) << 12 ) | ( ( v << 2 ) & 0x0f00 ) | 0x8000, bmp_s4 ) );
		return pack_zip_groups( t2, s4, v <= 0x7f, ( v <= 0x07ff ) | high | low );
	}

	// Decode up to eight adjacent one- or two-byte sequences selected by indexes.
	//
	FORCE_INLINE inline u16x8 decode_utf8_1_2( u8x16 input, const std::array<uint8_t, 16>& indexes ) {
		const auto words = shuffle_u8x16( input, indexes ).reinterpret<uint16_t>();
		return ( words & 0x007f ) | ( ( words & 0x1f00 ) >> 2 );
	}

	// Decode four adjacent three-byte sequences.
	//
	FORCE_INLINE inline u16x4 decode_utf8_3x4( u8x16 input ) {
#if ARM64_TARGET
		constexpr uint8_t indexes[]{ 0, 2, 3, 5, 6, 8, 9, 11, 1, 1, 4, 4, 7, 7, 10, 10 };
		const auto permuted    = vqtbl1q_u8( bit_cast<uint8x16_t>( input._nat ), vld1q_u8( indexes ) );
		const auto low         = vget_low_u8( permuted );
		const auto middle      = vreinterpret_u16_u8( vget_high_u8( permuted ) );
		const auto lead        = vreinterpret_u16_u8( low );
		const auto middle_lead = vsli_n_u16( middle, lead, 6 );
		const auto tail        = vreinterpret_u16_u8( vrev16_u8( low ) );
		return u16x4( std::in_place, bit_cast<u16x4::native_type>( vsli_n_u16( tail, middle_lead, 6 ) ) );
#else
		const auto lead   = swizzle<0, 3, 6, 9>( input );
		const auto middle = swizzle<1, 4, 7, 10>( input );
		const auto tail   = swizzle<2, 5, 8, 11>( input );
		return ( vec::cast<uint16_t>( lead & 0x0f ) << 12 ) | ( vec::cast<uint16_t>( middle & 0x3f ) << 6 ) | vec::cast<uint16_t>( tail & 0x3f );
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
		const auto input = xvec<uint8_t, 64>::load( src );
		return { ( ( input & 0xc0 ) == 0x80 ).mask(), ( input >= 0xc0 ).mask(), ( input >= 0xe0 ).mask(), !( input >= 0xf0 ).is_zero() };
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
		const auto input = xvec<uint8_t, 64>::load( src );
		const auto four  = ( input >= 0xf0 ).mask();
		const auto plane = ( ( input & 0x07 ) != 0 ).mask();
		const auto next  = ( ( input & 0x30 ) != 0 ).mask();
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

	// Widen 64 ASCII bytes to UTF-16 or UTF-32.
	//
	template<typename U>
	FORCE_INLINE inline bool ascii_u8_to_units( const uint8_t* src, U* dst ) {
		const auto a = load_u8x16( src ), b = load_u8x16( src + 16 ), c = load_u8x16( src + 32 ), d = load_u8x16( src + 48 );
		if ( !( ( a | b | c | d ) > 0x7f ).is_zero() )
			return false;
		store_misaligned( dst, vec::cast<U>( a ) );
		store_misaligned( dst + 16, vec::cast<U>( b ) );
		store_misaligned( dst + 32, vec::cast<U>( c ) );
		store_misaligned( dst + 48, vec::cast<U>( d ) );
		return true;
	}

	FORCE_INLINE inline std::pair<u8x16, u8x16> deinterleave_utf8_2( u8x16 a, u8x16 b ) {
		return { swizzle<0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30>( a, b ), swizzle<1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31>( a, b ) };
	}
	FORCE_INLINE inline u16x16 decode_utf8_2x16( u8x16 leads, u8x16 tails ) { return ( vec::cast<uint16_t>( leads & 0x1f ) << 6 ) | vec::cast<uint16_t>( tails & 0x3f ); }

	// Convert 32 consecutive two-byte UTF-8 sequences.
	//
	template<typename U>
	FORCE_INLINE inline bool utf8_2x32_to_units( const uint8_t* src, U* dst ) {
		const auto [ lead0, tail0 ] = deinterleave_utf8_2( load_u8x16( src ), load_u8x16( src + 16 ) );
		const auto [ lead1, tail1 ] = deinterleave_utf8_2( load_u8x16( src + 32 ), load_u8x16( src + 48 ) );
		const auto range            = ( lead0 - 0x80 ) | ( lead1 - 0x80 );
		if ( !( range > 0x5f ).is_zero() )
			return false;
		store_misaligned( dst, vec::cast<U>( decode_utf8_2x16( lead0, tail0 ) ) );
		store_misaligned( dst + 16, vec::cast<U>( decode_utf8_2x16( lead1, tail1 ) ) );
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
		return { u8x16( std::in_place, bit_cast<u8x16::native_type>( lanes.val[ 0 ] ) ), u8x16( std::in_place, bit_cast<u8x16::native_type>( lanes.val[ 1 ] ) ), u8x16( std::in_place, bit_cast<u8x16::native_type>( lanes.val[ 2 ] ) ) };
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
	FORCE_INLINE inline bool valid_utf8_3x16( u8x16 leads, u8x16 middles, u8x16 tails ) { return ( ( leads - 0xe0 ) > 0x0f ).is_zero() && ( ( middles & 0xc0 ) != 0x80 ).is_zero() && ( ( tails & 0xc0 ) != 0x80 ).is_zero(); }

	// Decode 16 three-byte sequences split by load_utf8_3x16, trusting their shape.
	//
	FORCE_INLINE inline u16x16 decode_utf8_3x16( u8x16 leads, u8x16 middles, u8x16 tails ) { return ( vec::cast<uint16_t>( leads & 0x0f ) << 12 ) | ( vec::cast<uint16_t>( middles & 0x3f ) << 6 ) | vec::cast<uint16_t>( tails & 0x3f ); }

	// Convert 16 consecutive three-byte UTF-8 sequences.
	//
	template<typename U>
	FORCE_INLINE inline bool utf8_3x16_to_units( const uint8_t* src, U* dst ) {
		const auto [ leads, middles, tails ] = load_utf8_3x16( src );
		if ( !valid_utf8_3x16( leads, middles, tails ) )
			return false;
		store_misaligned( dst, vec::cast<U>( decode_utf8_3x16( leads, middles, tails ) ) );
		return true;
	}

	// Convert 16 consecutive four-byte UTF-8 sequences yielding supplementary codepoints.
	//
	template<typename U>
	FORCE_INLINE inline bool utf8_4x16_to_units( const uint8_t* src, U* dst ) {
		// Each dword holds one input sequence. Extract its four payloads
		// in place instead of shuffling them into separate byte vectors.
		//
		constexpr bool le = std::endian::native == std::endian::little;
		const auto words  = xvec<uint8_t, 64>::load( src ).reinterpret<uint32_t>();
		const auto lead   = words >> ( le ? 0 : 24 );
		if ( !( ( lead & 0xf0 ) != 0xf0 ).is_zero() )
			return false;
		const auto cp = ( ( lead & 0x07 ) << 18 ) | ( ( ( words >> ( le ? 8 : 16 ) ) & 0x3f ) << 12 ) | ( ( ( words >> ( le ? 16 : 8 ) ) & 0x3f ) << 6 ) | ( ( words >> ( le ? 24 : 0 ) ) & 0x3f );
		if ( !( cp <= 0xffff ).is_zero() )
			return false;
		if constexpr ( sizeof( U ) == 2 ) {
			const auto adjusted = cp - 0x10000;
			const auto hi       = ( adjusted >> 10 ) | 0xd800;
			const auto lo       = ( adjusted & 0x03ff ) | 0xdc00;
			const auto pairs    = ( hi << ( le ? 0 : 16 ) ) | ( lo << ( le ? 16 : 0 ) );
			store_misaligned( dst, pairs.template reinterpret<uint16_t>() );
		} else {
			store_misaligned( dst, cp );
		}
		return true;
	}

	FORCE_INLINE inline std::pair<u8x16, u8x16> pack_utf8_2x16( u16x8 a, u16x8 b ) {
		const auto lead = combine_u8x8( vec::cast<uint8_t>( ( a >> 6 ) | 0xc0 ), vec::cast<uint8_t>( ( b >> 6 ) | 0xc0 ) );
		const auto tail = combine_u8x8( vec::cast<uint8_t>( ( a & 0x3f ) | 0x80 ), vec::cast<uint8_t>( ( b & 0x3f ) | 0x80 ) );
		return { lead, tail };
	}
	FORCE_INLINE inline std::tuple<u8x16, u8x16, u8x16> pack_utf8_3x16( u16x8 a, u16x8 b ) {
		const auto lead   = combine_u8x8( vec::cast<uint8_t>( ( a >> 12 ) | 0xe0 ), vec::cast<uint8_t>( ( b >> 12 ) | 0xe0 ) );
		const auto middle = combine_u8x8( vec::cast<uint8_t>( ( ( a >> 6 ) & 0x3f ) | 0x80 ), vec::cast<uint8_t>( ( ( b >> 6 ) & 0x3f ) | 0x80 ) );
		const auto tail   = combine_u8x8( vec::cast<uint8_t>( ( a & 0x3f ) | 0x80 ), vec::cast<uint8_t>( ( b & 0x3f ) | 0x80 ) );
		return { lead, middle, tail };
	}
	FORCE_INLINE inline u8x16 pack_utf8_4x4( u32x4 cp ) {
		const auto lead   = ( cp >> 18 ) | 0xf0;
		const auto second = ( ( ( cp >> 12 ) & 0x3f ) | 0x80 ) << 8;
		const auto third  = ( ( ( cp >> 6 ) & 0x3f ) | 0x80 ) << 16;
		const auto tail   = ( ( cp & 0x3f ) | 0x80 ) << 24;
		return ( lead | second | third | tail ).reinterpret<uint8_t>();
	}

	// Convert 32 codepoints in U+0080..=U+07FF to two-byte UTF-8.
	//
	FORCE_INLINE inline bool utf16_2x32_to_utf8( const uint16_t* src, uint8_t* dst ) {
		const auto a = load_u16x8( src ), b = load_u16x8( src + 8 ), c = load_u16x8( src + 16 ), d = load_u16x8( src + 24 );
		const auto min = vec::reduce_min( vec::min( vec::min( a, b ), vec::min( c, d ) ) );
		const auto max = vec::reduce_max( vec::max( vec::max( a, b ), vec::max( c, d ) ) );
		if ( min < 0x80 || max > 0x07ff )
			return false;
		const auto [ lead0, tail0 ] = pack_utf8_2x16( a, b );
		const auto [ lead1, tail1 ] = pack_utf8_2x16( c, d );
		store_utf8_2x16( lead0, tail0, dst );
		store_utf8_2x16( lead1, tail1, dst + 32 );
		return true;
	}
	FORCE_INLINE inline size_t utf16_one_two_half_to_utf8( u16x8 input, uint8_t* dst ) {
		const auto ascii   = input <= 0x7f;
		const auto encoded = ( input >> 6 ) | ( ( input & 0x003f ) << 8 ) | 0x80c0;
		const auto pairs   = vec::select( ascii, input, encoded );
		const auto& row    = tables::UTF16_ONE_TWO[ ascii.mask() ];
		store_u8x16( dst, shuffle_u8x16( pairs.reinterpret<uint8_t>(), row.shuffle ) );
		return row.written;
	}
	FORCE_INLINE inline size_t utf16_3_to_utf8( u16x8 input, uint8_t* dst ) {
		const auto [ out0, written0, out1, written1 ] = pack_utf16_1_2_3( input );
		store_u8x16( dst, out0 );
		store_u8x16( dst + written0, out1 );
		return written0 + written1;
	}

	// Encode eight codepoints already known to occupy three UTF-8 bytes.
	//
	FORCE_INLINE inline void utf16_3x8_to_utf8( u16x8 input, uint8_t* dst ) {
		const auto lead   = vec::cast<uint8_t>( ( input >> 12 ) | 0xe0 );
		const auto middle = vec::cast<uint8_t>( ( ( input >> 6 ) & 0x3f ) | 0x80 );
		const auto tail   = vec::cast<uint8_t>( ( input & 0x3f ) | 0x80 );
		store_utf8_3x8( lead, middle, tail, dst );
	}
	FORCE_INLINE inline size_t utf16_bmp_half_to_utf8( u16x8 input, uint16_t max, uint8_t* dst ) {
		if ( max <= 0x7f ) {
			store_misaligned( dst, vec::cast<uint8_t>( input ) );
			return 8;
		}
		if ( max <= 0x07ff )
			return utf16_one_two_half_to_utf8( input, dst );
		if ( vec::reduce_min( input ) >= 0x0800 ) {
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
		const auto range     = vec::max( a - 0x0800, b - 0x0800 );
		const auto surrogate = ( ( a & 0xf800 ) == 0xd800 ) | ( ( b & 0xf800 ) == 0xd800 );
		if ( !( range > 0xf7ff ).is_zero() || !surrogate.is_zero() )
			return false;
		const auto [ lead, middle, tail ] = pack_utf8_3x16( a, b );
		store_utf8_3x16( lead, middle, tail, dst );
		return true;
	}

#if ARM64_TARGET
	NO_INLINE inline bool utf16_is_sparse_three( const uint16_t* src ) {
		const auto a = load_u16x8( src ), b = load_u16x8( src + 8 ), c = load_u16x8( src + 16 ), d = load_u16x8( src + 24 );
		const auto e = load_u16x8( src + 32 ), f = load_u16x8( src + 40 ), g = load_u16x8( src + 48 ), h = load_u16x8( src + 56 );
		const auto below_three = std::popcount( ( a < 0x0800 ).mask() ) + std::popcount( ( b < 0x0800 ).mask() ) + std::popcount( ( c < 0x0800 ).mask() ) + std::popcount( ( d < 0x0800 ).mask() ) + std::popcount( ( e < 0x0800 ).mask() ) +
								 std::popcount( ( f < 0x0800 ).mask() ) + std::popcount( ( g < 0x0800 ).mask() ) + std::popcount( ( h < 0x0800 ).mask() );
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
			if ( max >= 0xd800 && !( ( units & 0xf800 ) == 0xd800 ).is_zero() )
				break;
			if ( vec::reduce_min( units ) >= 0x0800 ) {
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
			const auto max = vec::reduce_max( vec::max( vec::max( vec::max( a, b ), vec::max( c, d ) ), vec::max( vec::max( e, f ), vec::max( g, h ) ) ) );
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
			const auto min = vec::reduce_min( vec::min( vec::min( vec::min( a, b ), vec::min( c, d ) ), vec::min( vec::min( e, f ), vec::min( g, h ) ) ) );
			const auto max = vec::reduce_max( vec::max( vec::max( vec::max( a, b ), vec::max( c, d ) ), vec::max( vec::max( e, f ), vec::max( g, h ) ) ) );
			if ( max <= 0x07ff ) {
				if ( min >= 0x80 )
					return { 0, 0 };
				const auto non_ascii = std::popcount( ( a > 0x7f ).mask() ) + std::popcount( ( b > 0x7f ).mask() ) + std::popcount( ( c > 0x7f ).mask() ) + std::popcount( ( d > 0x7f ).mask() ) + std::popcount( ( e > 0x7f ).mask() ) +
									   std::popcount( ( f > 0x7f ).mask() ) + std::popcount( ( g > 0x7f ).mask() ) + std::popcount( ( h > 0x7f ).mask() );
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
					store_misaligned( dst + o, vec::cast<uint8_t>( units ) );
					i += 8;
					o += 8;
					continue;
				}
				const auto next     = load_u16x8( src + i + 8 );
				const auto next_max = max_u16x8( next );
				if ( ( next_max & 0xff80 ) == 0 ) {
					store_u8x16( dst + o, combine_u8x8( vec::cast<uint8_t>( units ), vec::cast<uint8_t>( next ) ) );
					i += 16;
					o += 16;
					continue;
				}
				store_misaligned( dst + o, vec::cast<uint8_t>( units ) );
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
			if ( !( ( units & 0xf800 ) == 0xd800 ).is_zero() )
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
		const auto valid      = []( u16x4 hi, u16x4 lo ) { return ( ( hi & 0xfc00 ) == 0xd800 ) & ( ( lo & 0xfc00 ) == 0xdc00 ); };
		if ( !( ~( valid( ah, al ) & valid( bh, bl ) & valid( ch, cl ) & valid( dh, dl ) ) ).is_zero() )
			return false;
		const auto decode = []( u16x4 hi, u16x4 lo ) { return ( ( vec::cast<uint32_t>( hi ) - 0xd800 ) << 10 ) + ( vec::cast<uint32_t>( lo ) - 0xdc00 ) + 0x10000; };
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
		const auto min = vec::reduce_min( vec::min( vec::min( a, b ), vec::min( c, d ) ) );
		const auto max = vec::reduce_max( vec::max( vec::max( a, b ), vec::max( c, d ) ) );
		if ( min < 0x80 || max > 0x07ff )
			return false;
		const auto lo             = combine_u16x4( vec::cast<uint16_t>( a ), vec::cast<uint16_t>( b ) );
		const auto hi             = combine_u16x4( vec::cast<uint16_t>( c ), vec::cast<uint16_t>( d ) );
		const auto [ lead, tail ] = pack_utf8_2x16( lo, hi );
		store_utf8_2x16( lead, tail, dst );
		return true;
	}

	// Convert 16 UTF-32 codepoints in U+0800..=U+FFFF to UTF-8.
	//
	template<bool Strict>
	FORCE_INLINE inline bool utf32_3x16_to_utf8( const uint32_t* src, uint8_t* dst ) {
		const auto a = load_u32x4( src ), b = load_u32x4( src + 4 ), c = load_u32x4( src + 8 ), d = load_u32x4( src + 12 );
		const auto min = vec::reduce_min( vec::min( vec::min( a, b ), vec::min( c, d ) ) );
		const auto max = vec::reduce_max( vec::max( vec::max( a, b ), vec::max( c, d ) ) );
		if ( min < 0x0800 || max > 0xffff )
			return false;
		if constexpr ( Strict ) {
			if ( max >= 0xd800 && min <= 0xdfff ) {
				const auto surrogate = []( u32x4 v ) { return ( v ^ 0xd800 ) < 0x800; };
				if ( !( surrogate( a ) | surrogate( b ) | surrogate( c ) | surrogate( d ) ).is_zero() )
					return false;
			}
		}
		const auto lo                     = combine_u16x4( vec::cast<uint16_t>( a ), vec::cast<uint16_t>( b ) );
		const auto hi                     = combine_u16x4( vec::cast<uint16_t>( c ), vec::cast<uint16_t>( d ) );
		const auto [ lead, middle, tail ] = pack_utf8_3x16( lo, hi );
		store_utf8_3x16( lead, middle, tail, dst );
		return true;
	}

	// Convert 16 UTF-32 codepoints in U+10000..=U+10FFFF to UTF-8.
	//
	FORCE_INLINE inline bool utf32_4x16_to_utf8( const uint32_t* src, uint8_t* dst ) {
		const auto a = load_u32x4( src ), b = load_u32x4( src + 4 ), c = load_u32x4( src + 8 ), d = load_u32x4( src + 12 );
		const auto min = vec::reduce_min( vec::min( vec::min( a, b ), vec::min( c, d ) ) );
		const auto max = vec::reduce_max( vec::max( vec::max( a, b ), vec::max( c, d ) ) );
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
