#pragma once
#include "../intrinsics.hpp"

#if ARM64_TARGET
	#include "tables.hpp"
	#include <algorithm>
	#include <optional>
	#include <span>
	#include <utility>
	#if MS_COMPILER
		#include <arm64_neon.h>
	#else
		#include <arm_neon.h>
	#endif

namespace xstd::impl::utf::neon {
	// Narrows 64 ASCII units with one horizontal test for the whole block.
	//
	FORCE_INLINE inline bool narrow_ascii64( const uint16_t* src, uint8_t* dst ) {
		auto a    = vld1q_u16( src );
		auto b    = vld1q_u16( src + 8 );
		auto c    = vld1q_u16( src + 16 );
		auto d    = vld1q_u16( src + 24 );
		auto e    = vld1q_u16( src + 32 );
		auto f    = vld1q_u16( src + 40 );
		auto g    = vld1q_u16( src + 48 );
		auto h    = vld1q_u16( src + 56 );
		auto bits = vorrq_u16( vorrq_u16( vorrq_u16( a, b ), vorrq_u16( c, d ) ), vorrq_u16( vorrq_u16( e, f ), vorrq_u16( g, h ) ) );
		if ( vmaxvq_u16( bits ) >= 0x80 )
			return false;
		auto narrow = []( uint16x8_t a, uint16x8_t b ) { return vuzp1q_u8( vreinterpretq_u8_u16( a ), vreinterpretq_u8_u16( b ) ); };
		vst1q_u8( dst, narrow( a, b ) );
		vst1q_u8( dst + 16, narrow( c, d ) );
		vst1q_u8( dst + 32, narrow( e, f ) );
		vst1q_u8( dst + 48, narrow( g, h ) );
		return true;
	}

	// Compacts sixteen one/two-byte lanes from their lead/trailing byte planes.
	//
	FORCE_INLINE inline size_t short16( uint8x16_t first, uint8x16_t tail, uint8x16_t ascii, uint8_t* dst ) {
		static constexpr uint8_t weights[] = { 1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128 };
		auto bits                          = vandq_u8( ascii, vld1q_u8( weights ) );
		bits                               = vpaddq_u8( bits, bits );
		bits                               = vpaddq_u8( bits, bits );
		bits                               = vpaddq_u8( bits, bits );
		auto mask                          = vgetq_lane_u16( vreinterpretq_u16_u8( bits ), 0 );
		const auto& a                      = tables::UTF16_ONE_TWO[ uint8_t( mask ) ];
		const auto& b                      = tables::UTF16_ONE_TWO[ mask >> 8 ];
		vst1q_u8( dst, vqtbl1q_u8( vzip1q_u8( first, tail ), vld1q_u8( a.shuffle.data() ) ) );
		vst1q_u8( dst + a.written, vqtbl1q_u8( vzip2q_u8( first, tail ), vld1q_u8( b.shuffle.data() ) ) );
		return size_t( a.written ) + b.written;
	}

	// Compacts four groups of four input lanes, using the generic layout
	// [ascii, tail, three-byte lead, two-byte lead / middle byte].
	//
	FORCE_INLINE inline size_t mixed16( uint8x16_t lo, uint8x16_t tail, uint8x16_t lead3, uint8x16_t head, uint8x16_t ascii, uint8x16_t one_two, uint8_t* dst ) {
		// Fold two width flags per lane into one table index per four lanes.
		static constexpr uint8_t weights[] = { 1, 4, 16, 64, 1, 4, 16, 64, 1, 4, 16, 64, 1, 4, 16, 64 };
		auto weight                        = vld1q_u8( weights );
		auto bits                          = vorrq_u8( vandq_u8( ascii, weight ), vandq_u8( one_two, vshlq_n_u8( weight, 1 ) ) );
		bits                               = vpaddq_u8( bits, bits );
		bits                               = vpaddq_u8( bits, bits );
		auto mask                          = vgetq_lane_u32( vreinterpretq_u32_u8( bits ), 0 );
		auto at                            = vreinterpretq_u16_u8( vzip1q_u8( lo, tail ) );
		auto bt                            = vreinterpretq_u16_u8( vzip2q_u8( lo, tail ) );
		auto ah                            = vreinterpretq_u16_u8( vzip1q_u8( lead3, head ) );
		auto bh                            = vreinterpretq_u16_u8( vzip2q_u8( lead3, head ) );
		uint16x8_t chunks[]                = { vzip1q_u16( at, ah ), vzip2q_u16( at, ah ), vzip1q_u16( bt, bh ), vzip2q_u16( bt, bh ) };
		size_t n                           = 0;
		for ( auto chunk : chunks ) {
			const auto& row = tables::UTF8_ONE_TWO_THREE_PACK[ uint8_t( mask ) ];
			vst1q_u8( dst + n, vqtbl1q_u8( vreinterpretq_u8_u16( chunk ), vld1q_u8( row.shuffle.data() ) ) );
			n += row.written;
			mask >>= 8;
		}
		return n;
	}

	// Encodes mixed BMP lanes, optionally interspersed with surrogates.
	// A pair contributes two bytes from each unit. partners holds the
	// high/low masks and the preceding unit's low byte in every lane.
	//
	FORCE_INLINE inline size_t pack16( uint8x16_t lo, uint8x16_t hi, std::optional<std::tuple<uint8x16_t, uint8x16_t, uint8x16_t>> partners, uint8_t* dst ) {
		auto ascii       = vceqq_u8( vorrq_u8( hi, vshrq_n_u8( lo, 7 ) ), vdupq_n_u8( 0 ) );
		auto short_lanes = vcltq_u8( hi, vdupq_n_u8( 8 ) );
		auto one_two     = short_lanes;
		auto head_bits   = vsriq_n_u8( vshlq_n_u8( hi, 2 ), lo, 6 );
		auto head        = vorrq_u8( vdupq_n_u8( 0x80 ), vorrq_u8( vandq_u8( head_bits, vdupq_n_u8( 0x3f ) ), vandq_u8( short_lanes, vdupq_n_u8( 0x40 ) ) ) );
		auto tail        = vorrq_u8( vdupq_n_u8( 0x80 ), vandq_u8( lo, vdupq_n_u8( 0x3f ) ) );
		if ( partners ) {
			const auto& [ high, low, prev ] = *partners;
			one_two                         = vorrq_u8( short_lanes, vorrq_u8( high, low ) );
			// Adding U+10000 adds 0x40 to the high surrogate's payload.
			// Propagate the carry when its low byte is >= 0xc0.
			auto top = vsubq_u8( vsubq_u8( hi, vdupq_n_u8( 0xd8 ) ), vcgeq_u8( lo, vdupq_n_u8( 0xc0 ) ) );
			auto h1  = vorrq_u8( top, vdupq_n_u8( 0xf0 ) );
			auto h2  = vorrq_u8( vshrq_n_u8( vaddq_u8( lo, vdupq_n_u8( 0x40 ) ), 2 ), vdupq_n_u8( 0x80 ) );
			auto l1  = vorrq_u8( vorrq_u8( vandq_u8( head_bits, vdupq_n_u8( 0xf ) ), vandq_u8( vshlq_n_u8( prev, 4 ), vdupq_n_u8( 0x30 ) ) ), vdupq_n_u8( 0x80 ) );
			head     = vbslq_u8( high, h1, vbslq_u8( low, l1, head ) );
			tail     = vbslq_u8( high, h2, tail );
		}
		if ( partners && vminvq_u8( one_two ) != 0 )
			return short16( vbslq_u8( ascii, lo, head ), tail, ascii, dst );
		auto lead3 = vorrq_u8( vdupq_n_u8( 0xe0 ), vshrq_n_u8( hi, 4 ) );
		if ( partners && vmaxvq_u8( one_two ) == 0 ) {
			vst3q_u8( dst, ( uint8x16x3_t{ { lead3, head, tail } } ) );
			return 48;
		}
		return mixed16( lo, tail, lead3, head, ascii, one_two, dst );
	}

	// Encodes lanes below the surrogate range. The high byte classifies
	// all sixteen at once; fixed-width runs bypass table packing.
	//
	FORCE_INLINE inline size_t bmp16( uint8x16_t lo, uint8x16_t hi, uint8_t max, uint8_t* dst ) {
		auto shifted = vsriq_n_u8( vshlq_n_u8( hi, 2 ), lo, 6 );
		auto tail    = vorrq_u8( vdupq_n_u8( 0x80 ), vandq_u8( lo, vdupq_n_u8( 0x3f ) ) );
		if ( max < 8 ) {
			auto ascii = vceqq_u8( vorrq_u8( hi, vshrq_n_u8( lo, 7 ) ), vdupq_n_u8( 0 ) );
			if ( vminvq_u8( ascii ) != 0 ) {
				vst1q_u8( dst, lo );
				return 16;
			}
			auto head = vorrq_u8( vdupq_n_u8( 0xc0 ), shifted );
			return short16( vbslq_u8( ascii, lo, head ), tail, ascii, dst );
		}
		if ( vminvq_u8( hi ) >= 8 ) {
			auto lead = vorrq_u8( vdupq_n_u8( 0xe0 ), vshrq_n_u8( hi, 4 ) );
			auto mid  = vorrq_u8( vdupq_n_u8( 0x80 ), vandq_u8( shifted, vdupq_n_u8( 0x3f ) ) );
			vst3q_u8( dst, ( uint8x16x3_t{ { lead, mid, tail } } ) );
			return 48;
		}
		return pack16( lo, hi, std::nullopt, dst );
	}

	// Streams wide ASCII blocks or a mix of BMP characters and surrogate pairs.
	// Unsupported input remains unread for the caller's exact scalar fallback.
	//
	inline std::pair<size_t, size_t> utf16_to_utf8_prefix( std::span<const uint16_t> src, std::span<uint8_t> dst ) {
		auto s         = src.data();
		auto d         = dst.data();
		size_t i       = 0;
		auto ascii_end = std::min( src.size(), dst.size() );
		while ( ascii_end - i >= 64 && narrow_ascii64( s + i, d + i ) )
			i += 64;
		size_t o       = i;
		auto prev_lo   = vdupq_n_u8( 0 );
		auto prev_high = vdupq_n_u8( 0 );
		while ( src.size() - i >= 16 && dst.size() - o >= 52 ) {
			auto ab  = vld2q_u8( reinterpret_cast<const uint8_t*>( s + i ) );
			auto lo  = ab.val[ 0 ];
			auto hi  = ab.val[ 1 ];
			auto max = vmaxvq_u8( hi );
			if ( max < 0xd8 ) {
				if ( vgetq_lane_u8( prev_high, 15 ) != 0 )
					break;
				o += bmp16( lo, hi, max, d + o );
				prev_high = vdupq_n_u8( 0 );
			} else {
				auto kind = vshrq_n_u8( hi, 2 );
				auto high = vceqq_u8( kind, vdupq_n_u8( 0x36 ) );
				auto low  = vceqq_u8( kind, vdupq_n_u8( 0x37 ) );
				// Every low must follow a high, including across block boundaries.
				if ( vmaxvq_u8( veorq_u8( low, vextq_u8( prev_high, high, 15 ) ) ) != 0 )
					break;
				auto preceding_lo = vextq_u8( prev_lo, lo, 15 );
				o += pack16( lo, hi, std::tuple{ high, low, preceding_lo }, d + o );
				prev_high = high;
			}
			i += 16;
			prev_lo = lo;
		}
		// The next iteration validates a high half in the last lane. Never
		// publish that half if the loop has exited before validating it.
		if ( vgetq_lane_u8( prev_high, 15 ) != 0 ) {
			--i;
			o -= 2;
		}
		return { i, o };
	}
}
#else
namespace xstd::impl::utf::neon {}
#endif
