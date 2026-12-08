#pragma once
#include "native_decode.hpp"
#include "neon.hpp"
#include <algorithm>
#include <bit>
#include <optional>
#include <span>
#include <utility>

namespace xstd::impl::utf::native {
	// Concatenate two truncating-narrowed eight-unit vectors into 16 bytes.
	//
	FORCE_INLINE inline xstd::simd::vec<uint8_t, 16> narrow_16( xstd::simd::vec<uint16_t, 8> a, xstd::simd::vec<uint16_t, 8> b ) { return xstd::simd::cat( xstd::simd_cast<uint8_t>( a ), xstd::simd_cast<uint8_t>( b ) ); }
	FORCE_INLINE inline xstd::simd::vec<uint8_t, 16> narrow32_16( xstd::simd::vec<uint32_t, 8> a, xstd::simd::vec<uint32_t, 8> b ) { return xstd::simd::cat( xstd::simd_cast<uint8_t>( a ), xstd::simd_cast<uint8_t>( b ) ); }

	// Reduce both halves with one vector-to-scalar transfer, low maximum first.
	//
	FORCE_INLINE inline uint32_t max_pair_16( xstd::simd::vec<uint16_t, 8> left, xstd::simd::vec<uint16_t, 8> right ) {
#if ARM64_TARGET
		const auto pair_max  = vpmaxq_u16( xstd::simd_to_native<uint16x8_t>( left ), xstd::simd_to_native<uint16x8_t>( right ) );
		const auto quad_max  = vpmaxq_u16( pair_max, pair_max );
		const auto octet_max = vpmaxq_u16( quad_max, quad_max );
		return vgetq_lane_u32( vreinterpretq_u32_u16( octet_max ), 0 );
#else
		return uint32_t( xstd::simd::reduce_max( left ) ) | ( uint32_t( xstd::simd::reduce_max( right ) ) << 16 );
#endif
	}
	FORCE_INLINE inline uint64_t max_pair_32( xstd::simd::vec<uint32_t, 8> a, xstd::simd::vec<uint32_t, 8> b ) {
#if ARM64_TARGET
		const auto pa = vpmaxq_u32( xstd::simd_to_native<uint32x4_t>( xstd::simd_slice<0, 4>( a ) ), xstd::simd_to_native<uint32x4_t>( xstd::simd_slice<4, 4>( a ) ) );
		const auto pb = vpmaxq_u32( xstd::simd_to_native<uint32x4_t>( xstd::simd_slice<0, 4>( b ) ), xstd::simd_to_native<uint32x4_t>( xstd::simd_slice<4, 4>( b ) ) );
		const auto q  = vpmaxq_u32( pa, pb );
		return vgetq_lane_u64( vreinterpretq_u64_u32( vpmaxq_u32( q, q ) ), 0 );
#else
		return uint64_t( xstd::simd::reduce_max( a ) ) | ( uint64_t( xstd::simd::reduce_max( b ) ) << 32 );
#endif
	}

	// Transfer both ASCII lane masks together, with the left half in the low bits.
	//
	FORCE_INLINE inline size_t ascii_pair_mask( xstd::simd::vec<uint16_t, 8> a, xstd::simd::vec<uint16_t, 8> b ) {
		return xstd::simd::cat( xstd::simd::mask<uint8_t, 8>( a <= uint16_t( 0x7f ) ), xstd::simd::mask<uint8_t, 8>( b <= uint16_t( 0x7f ) ) ).to_ullong();
	}

	// Packs sixteen units of all widths, accepting only paired surrogates or
	// replacing lone halves in lossy mode. A final high surrogate stays unread.
	template<bool Lossy>
	FORCE_INLINE inline std::optional<std::pair<size_t, size_t>> mixed_pairs( xstd::simd::vec<uint16_t, 8> v0, xstd::simd::vec<uint16_t, 8> v1, std::span<uint8_t> dst ) {
		using V            = xstd::simd::vec<uint16_t, 8>;
		using prev_indices = std::integer_sequence<int, 7, 8, 9, 10, 11, 12, 13, 14>;
		const auto prev0   = xstd::simd_shuffle( V{}, v0, prev_indices{} );
		const auto prev1   = xstd::simd_shuffle( v0, v1, prev_indices{} );
		const auto high    = []( V v ) { return ( v & uint16_t( 0xfc00 ) ) == uint16_t( 0xd800 ); };
		const auto low     = []( V v ) { return ( v & uint16_t( 0xfc00 ) ) == uint16_t( 0xdc00 ); };
		const size_t cut   = ( v1[ 7 ] & 0xfc00 ) == 0xd800;
		if constexpr ( Lossy ) {
			using next_indices = std::integer_sequence<int, 1, 2, 3, 4, 5, 6, 7, 8>;
			const auto next0   = xstd::simd_shuffle( v0, v1, next_indices{} );
			// The low sentinel keeps a final high in the two-byte scratch class.
			const auto next1  = xstd::simd_shuffle( v1, V{ static_cast<typename V::value_type>( 0xdc00 ) }, next_indices{} );
			const auto repair = [ & ]( V v, V prev, V next ) {
				const auto bad = ( low( v ) & !high( prev ) ) | ( high( v ) & !low( next ) );
				return xstd::simd::select( bad, V{ static_cast<typename V::value_type>( 0xfffd ) }, v );
			};
			v0 = repair( v0, prev0, next0 );
			v1 = repair( v1, prev1, next1 );
		} else if ( !xstd::simd::none_of( ( ( low( v0 ) ^ high( prev0 ) ) | ( low( v1 ) ^ high( prev1 ) ) ) ) ) {
			return std::nullopt;
		}
		const auto [ p0, n0, p1, n1 ] = kernel::pack_utf16_pairs( v0, prev0 );
		const auto [ p2, n2, p3, n3 ] = kernel::pack_utf16_pairs( v1, prev1 );
		// Each group takes up to 12 bytes; the fourth scratch store ends by byte 52.
		st( dst, 0, p0 );
		st( dst, n0, p1 );
		st( dst, n0 + n1, p2 );
		st( dst, n0 + n1 + n2, p3 );
		return std::pair{ 16 - cut, n0 + n1 + n2 + n3 - 2 * cut };
	}

	// Replaces lone surrogates in registers rather than restarting the strict
	// kernel at each one. The first block starts with an error.
	//
	inline std::optional<std::pair<size_t, size_t>> repair_utf16( std::span<const uint16_t> src, std::span<uint8_t> out ) {
		size_t i = 0, o = 0;
		while ( src.size() - i >= 16 && out.size() - o >= 52 ) {
			const auto v0 = ld<uint16_t, 8>( src, i );
			const auto v1 = ld<uint16_t, 8>( src, i + 8 );
			if ( i != 0 && xstd::simd::none_of( ( ( ( v0 & uint16_t( 0xf800 ) ) == uint16_t( 0xd800 ) ) | ( ( v1 & uint16_t( 0xf800 ) ) == uint16_t( 0xd800 ) ) ) ) )
				break;
			const auto [ read, written ] = *mixed_pairs<true>( v0, v1, out.subspan( o ) );
			i += read;
			o += written;
		}
		if ( i != 0 )
			return std::pair{ i, o };
		return std::nullopt;
	}

	// Finish UTF-16 a character at a time, stopping before a lone surrogate
	// (including a trailing high surrogate) or when output space runs out.
	//
	FORCE_INLINE inline std::pair<size_t, size_t> strict_finish( std::span<const uint16_t> src, std::span<uint8_t> dst, size_t i, size_t o ) {
		while ( i < src.size() ) {
			const uint16_t unit = src[ i ];
			uint32_t code       = unit;
			size_t units        = 1;
			switch ( unit & 0xfc00 ) {
				case 0xd800:
					if ( src.size() - i < 2 || ( src[ i + 1 ] & 0xfc00 ) != 0xdc00 )
						return { i, o };
					code  = 0x10000 + ( ( uint32_t( unit & 0x3ff ) << 10 ) | ( src[ i + 1 ] & 0x3ff ) );
					units = 2;
					break;
				case 0xdc00: return { i, o };
			}
			if ( dst.size() - o < codec::utf8::encoded_length( code ) )
				break;
			o += codec::utf8::encode( code, dst.data() + o );
			i += units;
		}
		return { i, o };
	}

	// Classify sixteen UTF-16 units at a time, then stream pure-width runs
	// through fixed-block kernels. Only the surrogate paths differ in strict mode.
	//
	template<bool Strict>
	FORCE_INLINE inline std::pair<size_t, size_t> utf16_to_utf8( std::span<const uint16_t> src, std::span<uint8_t> dst ) {
#if ARM64_TARGET
		if constexpr ( Strict && std::endian::native == std::endian::little ) {
			const auto [ i, o ] = neon::utf16_to_utf8_prefix( src, dst );
			return strict_finish( src, dst, i, o );
		}
#endif
		std::optional<std::pair<size_t, size_t>> accelerated;
#if AMD64_TARGET
		accelerated = x86::utf16_to_utf8_prefix( src.data(), src.size(), dst.data(), dst.size() );
#endif
		auto [ i, o ]      = accelerated ? *accelerated : kernel::utf16_fast_prefix( src.data(), src.size(), dst.data(), dst.size() );
		uint32_t ascii_run = 0;
		while ( src.size() - i >= 16 && dst.size() - o >= 64 ) {
			const auto v0       = ld<uint16_t, 8>( src, i );
			const auto v1       = ld<uint16_t, 8>( src, i + 8 );
			const uint32_t both = max_pair_16( v0, v1 );
			if ( ( both & 0xff80'ff80 ) == 0 ) {
				st( dst, o, narrow_16( v0, v1 ) );
				i += 16;
				o += 16;
				// Try the wider probe only after two consecutive ASCII windows.
				if ( ++ascii_run >= 2 ) {
#if ARM64_TARGET
					if constexpr ( std::endian::native == std::endian::little ) {
						while ( src.size() - i >= 64 && dst.size() - o >= 64 && neon::narrow_ascii64( src.data() + i, dst.data() + o ) ) {
							i += 64;
							o += 64;
						}
					} else
#endif
					{
						while ( src.size() - i >= ASCII_WIDE && dst.size() - o >= ASCII_WIDE ) {
							const auto wide = ld<uint16_t, ASCII_WIDE>( src, i );
							if ( xstd::simd::reduce_max( wide ) > 0x7f )
								break;
							st( dst, o, xstd::simd_cast<uint8_t>( wide ) );
							i += ASCII_WIDE;
							o += ASCII_WIDE;
						}
					}
				}
				continue;
			}
			ascii_run         = 0;
			const uint32_t x0 = both & 0xffff, x1 = both >> 16;
			if ( ( both & 0xf800'f800 ) == 0 ) {
				if ( x0 <= 0x7f ) {
					const auto [ b1, w1 ] = pack_utf16_1_2( v1, ( v1 <= uint16_t( 0x7f ) ).to_ullong() );
					st( dst, o, xstd::simd_cast<uint8_t>( v0 ) );
					st( dst, o + 8, b1 );
					i += 16;
					o += 8 + w1;
					continue;
				}
				if ( x1 <= 0x7f ) {
					const auto [ b0, w0 ] = pack_utf16_1_2( v0, ( v0 <= uint16_t( 0x7f ) ).to_ullong() );
					st( dst, o, b0 );
					st( dst, o + w0, xstd::simd_cast<uint8_t>( v1 ) );
					i += 16;
					o += w0 + 8;
					continue;
				}
				const size_t pair = ascii_pair_mask( v0, v1 );
				if ( pair == 0 ) {
					st( dst, o, pack_2( v0 ) );
					st( dst, o + 16, pack_2( v1 ) );
					i += 16;
					o += 32;
					while ( src.size() - i >= 32 && dst.size() - o >= 64 && kernel::utf16_2x32_to_utf8( src.data() + i, dst.data() + o ) ) {
						i += 32;
						o += 64;
					}
					continue;
				}
				const auto [ b0, w0 ] = pack_utf16_1_2( v0, pair & 0xff );
				const auto [ b1, w1 ] = pack_utf16_1_2( v1, pair >> 8 );
				st( dst, o, b0 );
				st( dst, o + w0, b1 );
				i += 16;
				o += w0 + w1;
				// A mixed one/two-byte streak skips outer reclassification.
				while ( src.size() - i >= 16 && dst.size() - o >= 64 ) {
					const auto u0 = ld<uint16_t, 8>( src, i );
					const auto u1 = ld<uint16_t, 8>( src, i + 8 );
					if ( ( max_pair_16( u0, u1 ) & 0xf800'f800 ) != 0 )
						break;
					const size_t mask     = ascii_pair_mask( u0, u1 );
					const auto [ p0, n0 ] = pack_utf16_1_2( u0, mask & 0xff );
					const auto [ p1, n1 ] = pack_utf16_1_2( u1, mask >> 8 );
					st( dst, o, p0 );
					st( dst, o + n0, p1 );
					i += 16;
					o += n0 + n1;
				}
				continue;
			}
			const bool has_surrogate = std::max( x0, x1 ) >= 0xd800 && !xstd::simd::none_of( ( ( ( v0 & uint16_t( 0xf800 ) ) == uint16_t( 0xd800 ) ) | ( ( v1 & uint16_t( 0xf800 ) ) == uint16_t( 0xd800 ) ) ) );
			if ( !has_surrogate ) {
				if ( xstd::simd::reduce_min( xstd::simd::min( v0, v1 ) ) >= 0x800 ) {
					// The first fixed block converts this already-proven window.
					while ( src.size() - i >= 16 && dst.size() - o >= 48 && kernel::utf16_3x16_to_utf8( src.data() + i, dst.data() + o ) ) {
						i += 16;
						o += 48;
					}
					continue;
				}
				if ( x0 <= 0x7f ) {
					const auto [ lo, a, hi, b ] = pack_utf16_1_2_3( v1 );
					st( dst, o, xstd::simd_cast<uint8_t>( v0 ) );
					st( dst, o + 8, lo );
					st( dst, o + 8 + a, hi );
					i += 16;
					o += 8 + a + b;
					continue;
				}
				// Mixed window: encode only the low half and reclassify the rest.
				if ( x0 <= 0x7ff ) {
					const auto [ b0, w0 ] = pack_utf16_1_2( v0, ( v0 <= uint16_t( 0x7f ) ).to_ullong() );
					st( dst, o, b0 );
					i += 8;
					o += w0;
					continue;
				}
				const auto [ lo, a, hi, b ] = pack_utf16_1_2_3( v0 );
				st( dst, o, lo );
				st( dst, o + a, hi );
				i += 8;
				o += a + b;
				if ( a + b >= 23 ) {
					while ( src.size() - i >= 16 && dst.size() - o >= 48 && kernel::utf16_3x16_to_utf8( src.data() + i, dst.data() + o ) ) {
						i += 16;
						o += 48;
					}
				}
				continue;
			}
			// Leave the surrogates at the start of the next window if the low half is clean.
			if ( xstd::simd::none_of( ( ( v0 & uint16_t( 0xf800 ) ) == uint16_t( 0xd800 ) ) ) ) {
				if ( x0 <= 0x7ff ) {
					const auto [ b0, w0 ] = pack_utf16_1_2( v0, ( v0 <= uint16_t( 0x7f ) ).to_ullong() );
					st( dst, o, b0 );
					i += 8;
					o += w0;
					continue;
				}
				const auto [ lo, a, hi, b ] = pack_utf16_1_2_3( v0 );
				st( dst, o, lo );
				st( dst, o + a, hi );
				i += 8;
				o += a + b;
				continue;
			}
			const auto hi4 = xstd::simd_shuffle( v0, v0, std::integer_sequence<int, 0, 2, 4, 6>{} );
			const auto lo4 = xstd::simd_shuffle( v0, v0, std::integer_sequence<int, 1, 3, 5, 7>{} );
			if ( ( ( ( hi4 & uint16_t( 0xfc00 ) ) == uint16_t( 0xd800 ) ) & ( ( lo4 & uint16_t( 0xfc00 ) ) == uint16_t( 0xdc00 ) ) ).to_ullong() == 0xf ) {
				const auto cp = ( ( xstd::simd_cast<uint32_t>( hi4 ) - uint16_t( 0xd800 ) ) << 10 ) + ( xstd::simd_cast<uint32_t>( lo4 ) - uint16_t( 0xdc00 ) ) + uint32_t( 0x10000 );
				st( dst, o, pack_4( cp ) );
				i += 8;
				o += 16;
				while ( src.size() - i >= 32 && dst.size() - o >= 64 && kernel::utf16_4x16_to_utf8( src.data() + i, dst.data() + o ) ) {
					i += 32;
					o += 64;
				}
				continue;
			}
			if ( const auto packed = mixed_pairs<false>( v0, v1, dst.subspan( o ) ) ) {
				i += packed->first;
				o += packed->second;
				continue;
			}
			if constexpr ( Strict )
				return strict_finish( src, dst, i, o );
			if ( !scalar_step<codec::utf16<>, codec::utf8>( src, dst, i, o ) )
				return { i, o };
		}
		if constexpr ( Strict )
			return strict_finish( src, dst, i, o );
		return scalar_finish<codec::utf16<>, codec::utf8>( src, dst, i, o );
	}

	// UTF-32 has the same flat classification loop. In permissive mode BMP
	// surrogate codepoints take the ordinary three-byte path.
	//
	template<bool Strict>
	FORCE_INLINE inline std::pair<size_t, size_t> utf32_to_utf8( std::span<const uint32_t> src, std::span<uint8_t> dst ) {
		std::optional<std::pair<size_t, size_t>> accelerated;
#if AMD64_TARGET
		accelerated = x86::utf32_to_utf8_prefix<Strict>( src.data(), src.size(), dst.data(), dst.size() );
#endif
		auto [ i, o ] = accelerated.value_or( std::pair<size_t, size_t>{ 0, 0 } );
		while ( src.size() - i >= 16 && dst.size() - o >= 64 ) {
			const auto v0       = ld<uint32_t, 8>( src, i );
			const auto v1       = ld<uint32_t, 8>( src, i + 8 );
			const uint64_t both = max_pair_32( v0, v1 );
			if ( ( both & 0xffff'ff80'ffff'ff80ull ) == 0 ) {
				st( dst, o, narrow32_16( v0, v1 ) );
				i += 16;
				o += 16;
				// Confirm one more ASCII window before probing the wide blocks.
				if ( src.size() - i >= 16 && dst.size() - o >= 16 ) {
					const auto u0 = ld<uint32_t, 8>( src, i );
					const auto u1 = ld<uint32_t, 8>( src, i + 8 );
					if ( ( max_pair_32( u0, u1 ) & 0xffff'ff80'ffff'ff80ull ) == 0 ) {
						st( dst, o, narrow32_16( u0, u1 ) );
						i += 16;
						o += 16;
						while ( src.size() - i >= ASCII_WIDE && dst.size() - o >= ASCII_WIDE ) {
							const auto wide = ld<uint32_t, ASCII_WIDE>( src, i );
							if ( !xstd::simd::none_of( ( wide > uint32_t( 0x7f ) ) ) )
								break;
							st( dst, o, xstd::simd_cast<uint8_t>( wide ) );
							i += ASCII_WIDE;
							o += ASCII_WIDE;
						}
					}
				}
				continue;
			}
			const uint32_t x0 = uint32_t( both ), x1 = uint32_t( both >> 32 );
			if constexpr ( Strict ) {
				if ( std::max( x0, x1 ) >= 0xd800 ) {
					const auto surrogate = []( xstd::simd::vec<uint32_t, 8> v ) { return ( v ^ uint32_t( 0xd800 ) ) < uint32_t( 0x800 ); };
					if ( std::max( x0, x1 ) > 0x10ffff || !xstd::simd::none_of( ( surrogate( v0 ) | surrogate( v1 ) ) ) )
						break;
				}
			}
			if ( x0 <= 0x7f ) {
				// Flush the ASCII low half without table work.
				st( dst, o, xstd::simd_cast<uint8_t>( v0 ) );
				i += 8;
				o += 8;
				if ( x1 <= 0x7ff ) {
					const auto n1         = xstd::simd_cast<uint16_t>( v1 );
					const auto [ b1, w1 ] = pack_utf16_1_2( n1, ( n1 <= uint16_t( 0x7f ) ).to_ullong() );
					st( dst, o, b1 );
					i += 8;
					o += w1;
					continue;
				}
				if ( x1 <= 0xffff ) {
					const auto [ lo, a, hi, b ] = pack_utf16_1_2_3( xstd::simd_cast<uint16_t>( v1 ) );
					st( dst, o, lo );
					st( dst, o + a, hi );
					i += 8;
					o += a + b;
				}
				// Leave a supplementary value for the next window's four-byte tier.
				continue;
			}
			if ( x1 <= 0x7f && x0 <= 0x7ff ) {
				const auto n0         = xstd::simd_cast<uint16_t>( v0 );
				const auto [ b0, w0 ] = pack_utf16_1_2( n0, ( n0 <= uint16_t( 0x7f ) ).to_ullong() );
				st( dst, o, b0 );
				st( dst, o + w0, xstd::simd_cast<uint8_t>( v1 ) );
				i += 16;
				o += w0 + 8;
				continue;
			}
			if ( ( both & 0xffff'f800'ffff'f800ull ) == 0 ) {
				const auto n0 = xstd::simd_cast<uint16_t>( v0 );
				const auto n1 = xstd::simd_cast<uint16_t>( v1 );
				const auto m0 = ( n0 <= uint16_t( 0x7f ) ).to_ullong(), m1 = ( n1 <= uint16_t( 0x7f ) ).to_ullong();
				if ( ( m0 | m1 ) == 0 ) {
					st( dst, o, pack_2( n0 ) );
					st( dst, o + 16, pack_2( n1 ) );
					i += 16;
					o += 32;
					while ( src.size() - i >= 16 && dst.size() - o >= 32 && kernel::utf32_2x16_to_utf8( src.data() + i, dst.data() + o ) ) {
						i += 16;
						o += 32;
					}
					continue;
				}
				const auto [ b0, w0 ] = pack_utf16_1_2( n0, m0 );
				const auto [ b1, w1 ] = pack_utf16_1_2( n1, m1 );
				st( dst, o, b0 );
				st( dst, o + w0, b1 );
				i += 16;
				o += w0 + w1;
				continue;
			}
			if ( ( both & 0xffff'0000'ffff'0000ull ) == 0 ) {
				if ( xstd::simd::reduce_min( xstd::simd::min( v0, v1 ) ) >= 0x800 ) {
					while ( src.size() - i >= 16 && dst.size() - o >= 48 && kernel::utf32_3x16_to_utf8<Strict>( src.data() + i, dst.data() + o ) ) {
						i += 16;
						o += 48;
					}
					continue;
				}
				o += kernel::utf16_block_to_utf8( xstd::simd_cast<uint16_t>( v0 ), xstd::simd_cast<uint16_t>( v1 ), uint16_t( x0 ), uint16_t( x1 ), dst.data() + o );
				i += 16;
				continue;
			}
			if ( std::max( x0, x1 ) <= 0x10ffff && xstd::simd::reduce_min( xstd::simd::min( v0, v1 ) ) >= 0x10000 ) {
				st( dst, o, pack_4( xstd::simd_slice<0, 4>( v0 ) ) );
				st( dst, o + 16, pack_4( xstd::simd_slice<4, 4>( v0 ) ) );
				st( dst, o + 32, pack_4( xstd::simd_slice<0, 4>( v1 ) ) );
				st( dst, o + 48, pack_4( xstd::simd_slice<4, 4>( v1 ) ) );
				i += 16;
				o += 64;
				while ( src.size() - i >= 16 && dst.size() - o >= 64 && kernel::utf32_4x16_to_utf8( src.data() + i, dst.data() + o ) ) {
					i += 16;
					o += 64;
				}
				continue;
			}
			// Widths cross the BMP boundary. Take the low half through the width
			// table, or one permissive scalar step if a lane exceeds U+10FFFF.
			if ( x0 <= 0x10ffff ) {
				const auto [ lo, lo_n ] = pack_utf8_1_2_3_4( xstd::simd_slice<0, 4>( v0 ) );
				const auto [ hi, hi_n ] = pack_utf8_1_2_3_4( xstd::simd_slice<4, 4>( v0 ) );
				st( dst, o, lo );
				st( dst, o + lo_n, hi );
				i += 8;
				o += lo_n + hi_n;
				continue;
			}
			if ( !scalar_step<codec::utf32<>, codec::utf8>( src, dst, i, o ) )
				return { i, o };
		}
		if constexpr ( Strict ) {
			while ( i < src.size() ) {
				const uint32_t cp = src[ i ];
				if ( cp > 0x10ffff || ( cp ^ 0xd800 ) < 0x800 || dst.size() - o < codec::utf8::encoded_length( cp ) )
					break;
				o += codec::utf8::encode( cp, dst.data() + o );
				++i;
			}
			return { i, o };
		}
		return scalar_finish<codec::utf32<>, codec::utf8>( src, dst, i, o );
	}

	// Dispatch a native-endian pair. Sealed encoding kinds fix both unit types.
	//
	template<codec::encoding F, codec::encoding T, bool Strict>
	FORCE_INLINE inline std::optional<std::pair<size_t, size_t>> transcode_impl( std::span<const typename F::unit> src, std::span<typename T::unit> dst ) {
		using codec::kind;
		static_assert( !Strict || ( ( F::KIND == kind::utf16 || F::KIND == kind::utf32 ) && T::KIND == kind::utf8 ), "strict kernels encode UTF-16 or UTF-32 to UTF-8" );
		if constexpr ( F::KIND == kind::utf8 && T::KIND == kind::utf16 )
			return utf8_to_utf16( src, dst );
		else if constexpr ( F::KIND == kind::utf8 && T::KIND == kind::utf32 )
			return utf8_to_utf32( src, dst );
		else if constexpr ( F::KIND == kind::utf16 && T::KIND == kind::utf8 )
			return utf16_to_utf8<Strict>( src, dst );
		else if constexpr ( F::KIND == kind::utf16 && T::KIND == kind::utf32 )
			return utf16_to_utf32( src, dst );
		else if constexpr ( F::KIND == kind::utf32 && T::KIND == kind::utf8 )
			return utf32_to_utf8<Strict>( src, dst );
		else if constexpr ( F::KIND == kind::utf32 && T::KIND == kind::utf16 )
			return utf32_to_utf16( src, dst );
		else
			return std::nullopt;
	}

#if AMD64_TARGET
	template<codec::encoding F, codec::encoding T, bool Strict>
	XSTD_UTF_TARGET( "avx2,bmi2,avx512f,avx512bw,avx512vl,avx512vbmi,avx512vbmi2" )
	inline std::optional<std::pair<size_t, size_t>> wide512( std::span<const typename F::unit> src, std::span<typename T::unit> dst ) {
		return transcode_impl<F, T, Strict>( src, dst );
	}
#endif

	// Native cross-width pairs use the widest supported driver. Same-kind and
	// byte-swapped pairs are left to the generic converter.
	//
	template<codec::encoding F, codec::encoding T, bool Strict>
	FORCE_INLINE inline std::optional<std::pair<size_t, size_t>> transcode( std::span<const typename F::unit> src, std::span<typename T::unit> dst ) {
		if constexpr ( F::FOREIGN || T::FOREIGN )
			return std::nullopt;
		else {
#if AMD64_TARGET
			if ( x86::available_vl() )
				return wide512<F, T, Strict>( src, dst );
#endif
			return transcode_impl<F, T, Strict>( src, dst );
		}
	}
}
