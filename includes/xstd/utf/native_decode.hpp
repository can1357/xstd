#pragma once
#include "codec.hpp"
#include "simd.hpp"
#include "kernel.hpp"
#include "tables.hpp"
#include "x86.hpp"

namespace xstd::impl::utf::native {
	inline constexpr size_t ASCII_EXPAND_16 = 16;
	inline constexpr size_t ASCII_EXPAND_32 = 16;
	inline constexpr size_t ASCII_WIDE      = 32;

	// Loads or stores N units at the given offset. The caller supplies the range.
	template<typename U, size_t N>
	FORCE_INLINE inline xstd::simd::vec<U, N> ld( std::span<const U> data, size_t at ) {
		return xstd::simd::unchecked_load<xstd::simd::vec<U, N>>( data.data() + at, N );
	}
	template<typename U, typename Abi>
	FORCE_INLINE inline void st( std::span<U> data, size_t at, const xstd::simd::basic_vec<U, Abi>& v ) {
		xstd::simd::unchecked_store( v, data.data() + at, v.size() );
	}
	using kernel::shuffle_u8x16;

	template<codec::encoding F, codec::encoding T>
	FORCE_INLINE inline bool scalar_step( std::span<const typename F::unit> src, std::span<typename T::unit> dst, size_t& read, size_t& written ) {
		auto rest = src.subspan( read );
		if ( rest.empty() )
			return false;
		const auto cp = F::decode( rest );
		if ( dst.size() - written < T::encoded_length( cp ) )
			return false;
		written += T::encode( cp, dst.data() + written );
		read = src.size() - rest.size();
		return true;
	}
	template<codec::encoding F, codec::encoding T>
	FORCE_INLINE inline std::pair<size_t, size_t> scalar_finish( std::span<const typename F::unit> src, std::span<typename T::unit> dst, size_t read, size_t written ) {
		while ( read < src.size() && scalar_step<F, T>( src, dst, read, written ) ) {
		}
		return { read, written };
	}

	template<size_t N, typename U>
	FORCE_INLINE inline std::optional<size_t> ascii_expand( std::span<const uint8_t> src, std::span<U> dst, size_t i, size_t o ) {
		if ( src.size() - i < N || dst.size() - o < N )
			return std::nullopt;
		const auto v = ld<uint8_t, N>( src, i );
		st( dst, o, xstd::simd_cast<U>( v ) );
		const auto non_ascii = ( v > uint8_t( 0x7f ) ).to_ullong();
		return non_ascii ? size_t( lsb( non_ascii ) ) : N;
	}

	// Bit p is set when byte p + 1 does not continue a sequence.
	FORCE_INLINE inline size_t utf8_eoc_index( xstd::simd::vec<uint8_t, 16> v ) {
		const auto cont = ( ( v >= uint8_t( 0x80 ) ) & ( v < uint8_t( 0xc0 ) ) ).to_ullong();
		return ( ~cont >> 1 ) & 0x0fff;
	}

	// Validates six one/two-byte sequences in a table-shuffled window.
	//
	FORCE_INLINE inline std::optional<xstd::simd::vec<uint16_t, 8>> decode_utf8_1_2_row( xstd::simd::vec<uint8_t, 16> v, const tables::utf8_one_two& row ) {
		const auto words       = xstd::simd_bit_cast<uint16_t>( shuffle_u8x16( v, row.shuffle ) );
		const auto low         = words & uint16_t( 0xff );
		const auto high        = words >> 8;
		const auto ascii       = high == uint16_t( 0 );
		const auto valid_ascii = low <= uint16_t( 0x7f );
		const auto valid_two   = ( high >= uint16_t( 0xc0 ) ) & ( high < uint16_t( 0xe0 ) ) & ( low >= uint16_t( 0x80 ) ) & ( low < uint16_t( 0xc0 ) );
		if ( !xstd::simd::all_of( xstd::simd::select( ascii, valid_ascii, valid_two ) ) )
			return std::nullopt;
		return ( words & uint16_t( 0x007f ) ) | ( ( words & uint16_t( 0x1f00 ) ) >> 2 );
	}
	FORCE_INLINE inline std::optional<std::pair<xstd::simd::vec<uint16_t, 8>, size_t>> decode_utf8_1_2( xstd::simd::vec<uint8_t, 16> v ) {
		const auto& row = tables::UTF8_ONE_TWO[ utf8_eoc_index( v ) ];
		if ( row.consumed ) {
			if ( const auto cp = decode_utf8_1_2_row( v, row ) )
				return std::pair{ *cp, size_t( row.consumed ) };
		}
		return std::nullopt;
	}

	// Validates four one-to-three-byte sequences in a table-shuffled window.
	template<bool Checked>
	FORCE_INLINE inline std::conditional_t<Checked, std::optional<xstd::simd::vec<uint32_t, 4>>, xstd::simd::vec<uint32_t, 4>> decode_1_2_3_words( xstd::simd::vec<uint32_t, 4> w ) {
		// Lanes are [last, mid, lead, 0]; zero-fill marks missing bytes.
		const auto b0      = w & uint32_t( 0xff );
		const auto b1      = ( w >> 8 ) & uint32_t( 0xff );
		const auto b2      = w >> 16;
		const auto has_mid = b1 != uint32_t( 0 );
		const auto has_hi  = b2 != uint32_t( 0 );
		if constexpr ( Checked ) {
			const auto cont0 = ( b0 >= uint32_t( 0x80 ) ) & ( b0 < uint32_t( 0xc0 ) );
			const auto cont1 = ( b1 >= uint32_t( 0x80 ) ) & ( b1 < uint32_t( 0xc0 ) );
			const auto lead2 = ( b1 >= uint32_t( 0xc0 ) ) & ( b1 < uint32_t( 0xe0 ) );
			const auto lead3 = ( b2 >= uint32_t( 0xe0 ) ) & ( b2 < uint32_t( 0xf0 ) );
			const auto valid = ( !has_hi | lead3 ) & ( !has_mid | ( has_hi & cont1 ) | ( !has_hi & lead2 ) ) & ( ( has_mid & cont0 ) | ( !has_mid & ( b0 <= uint32_t( 0x7f ) ) ) );
			if ( !xstd::simd::all_of( valid ) )
				return std::nullopt;
		}
		using v4            = xstd::simd::vec<uint32_t, 4>;
		const auto low_mask = xstd::simd::select( has_mid, v4{ static_cast<typename v4::value_type>( 0x3f ) }, v4{ static_cast<typename v4::value_type>( 0x7f ) } );
		const auto mid_mask = xstd::simd::select( has_hi, v4{ static_cast<typename v4::value_type>( 0x3f ) }, v4{ static_cast<typename v4::value_type>( 0x1f ) } );
		return ( b0 & low_mask ) | ( ( b1 & mid_mask ) << 6 ) | ( ( b2 & uint32_t( 0x0f ) ) << 12 );
	}
	FORCE_INLINE inline std::optional<xstd::simd::vec<uint32_t, 4>> decode_utf8_1_2_3_row( xstd::simd::vec<uint8_t, 16> v, const tables::utf8_one_two_three& row ) {
		return decode_1_2_3_words<true>( xstd::simd_bit_cast<uint32_t>( shuffle_u8x16( v, row.shuffle ) ) );
	}

	// Decodes four mixed one/two/three-byte sequences from a 16-byte window.
	//
	FORCE_INLINE inline std::optional<std::pair<xstd::simd::vec<uint32_t, 4>, size_t>> decode_utf8_1_2_3( xstd::simd::vec<uint8_t, 16> v ) {
		const auto& row = tables::UTF8_ONE_TWO_THREE[ utf8_eoc_index( v ) ];
		if ( row.consumed ) {
			if ( const auto cp = decode_utf8_1_2_3_row( v, row ) )
				return std::pair{ *cp, size_t( row.consumed ) };
		}
		return std::nullopt;
	}
	FORCE_INLINE inline std::optional<xstd::simd::vec<uint32_t, 4>> decode_utf8_4( xstd::simd::vec<uint8_t, 16> v ) {
		const auto lead = xstd::simd_shuffle( v, v, std::integer_sequence<int, 0, 4, 8, 12>{} );
		if ( !xstd::simd::none_of( ( lead < uint8_t( 0xf0 ) ) ) )
			return std::nullopt;
		const auto second = xstd::simd_shuffle( v, v, std::integer_sequence<int, 1, 5, 9, 13>{} );
		const auto third  = xstd::simd_shuffle( v, v, std::integer_sequence<int, 2, 6, 10, 14>{} );
		const auto fourth = xstd::simd_shuffle( v, v, std::integer_sequence<int, 3, 7, 11, 15>{} );
		const auto cp     = ( xstd::simd_cast<uint32_t>( lead & uint8_t( 0x07 ) ) << 18 ) | ( xstd::simd_cast<uint32_t>( second & uint8_t( 0x3f ) ) << 12 ) | ( xstd::simd_cast<uint32_t>( third & uint8_t( 0x3f ) ) << 6 ) |
							xstd::simd_cast<uint32_t>( fourth & uint8_t( 0x3f ) );
		if ( xstd::simd::none_of( ( cp <= uint32_t( 0xffff ) ) ) )
			return cp;
		return std::nullopt;
	}

	FORCE_INLINE inline xstd::simd::vec<uint8_t, 16> pack_2( xstd::simd::vec<uint16_t, 8> cp ) {
		return xstd::simd_bit_cast<uint8_t>( ( ( ( cp >> 6 ) | uint16_t( 0x00c0 ) ) | ( ( ( cp & uint16_t( 0x003f ) ) | uint16_t( 0x0080 ) ) << 8 ) ) );
	}
	FORCE_INLINE inline std::pair<xstd::simd::vec<uint8_t, 16>, size_t> pack_utf16_1_2( xstd::simd::vec<uint16_t, 8> v, size_t ascii_mask ) {
		const auto& row  = tables::UTF16_ONE_TWO[ ascii_mask ];
		const auto pairs = xstd::simd::select( v <= uint16_t( 0x7f ), v, xstd::simd_bit_cast<uint16_t>( pack_2( v ) ) );
		return { shuffle_u8x16( xstd::simd_bit_cast<uint8_t>( pairs ), row.shuffle ), row.written };
	}
	FORCE_INLINE inline xstd::simd::vec<uint8_t, 16> pack_4( xstd::simd::vec<uint32_t, 4> cp ) {
		const auto packed = ( ( cp >> 18 ) | uint32_t( 0xf0 ) ) | ( ( ( ( cp >> 12 ) & uint32_t( 0x3f ) ) | uint32_t( 0x80 ) ) << 8 ) | ( ( ( ( cp >> 6 ) & uint32_t( 0x3f ) ) | uint32_t( 0x80 ) ) << 16 ) |
							( ( ( cp & uint32_t( 0x3f ) ) | uint32_t( 0x80 ) ) << 24 );
		return xstd::simd_bit_cast<uint8_t>( packed );
	}

	// Interleaves four lane bits into the even positions of an 8-bit index.
	//
	FORCE_INLINE inline constexpr size_t spread_width_bits( size_t mask ) {
		mask = ( mask | ( mask << 2 ) ) & 0x33;
		return ( mask | ( mask << 1 ) ) & 0x55;
	}

	// Encodes four codepoints into compacted UTF-8 bytes. Callers exclude values
	// whose scalar encoding differs; surrogate halves encode as three bytes.
	FORCE_INLINE inline std::pair<xstd::simd::vec<uint8_t, 16>, size_t> pack_utf8_1_2_3_4( xstd::simd::vec<uint32_t, 4> cp ) {
		const auto above_ascii = cp > uint32_t( 0x7f );
		const auto above_two   = cp > uint32_t( 0x07ff );
		const auto above_three = cp > uint32_t( 0xffff );
		const auto ascii_bits  = above_ascii.to_ullong();
		const auto two_bits    = above_two.to_ullong();
		const auto three_bits  = above_three.to_ullong();
		// Per-lane width minus one in binary: bit 0 = a ^ b ^ c, bit 1 = b.
		const auto widths = spread_width_bits( ascii_bits ^ two_bits ^ three_bits ) | ( spread_width_bits( two_bits ) << 1 );
		const auto& row   = tables::UTF8_FOUR[ widths ];
		const auto two    = ( ( cp >> 6 ) | uint32_t( 0xc0 ) ) | ( ( ( cp & uint32_t( 0x3f ) ) | uint32_t( 0x80 ) ) << 8 );
		const auto three  = ( ( cp >> 12 ) | uint32_t( 0xe0 ) ) | ( ( ( ( cp >> 6 ) & uint32_t( 0x3f ) ) | uint32_t( 0x80 ) ) << 8 ) | ( ( ( cp & uint32_t( 0x3f ) ) | uint32_t( 0x80 ) ) << 16 );
		const auto words  = xstd::simd::select( above_two, xstd::simd::select( above_three, xstd::simd_bit_cast<uint32_t>( pack_4( cp ) ), three ), two );
		return { shuffle_u8x16( xstd::simd_bit_cast<uint8_t>( xstd::simd::select( above_ascii, words, cp ) ), row.shuffle ), row.written };
	}

	// Packs eight non-surrogate BMP units into two compacted UTF-8 halves.
	//
	FORCE_INLINE inline std::tuple<xstd::simd::vec<uint8_t, 16>, size_t, xstd::simd::vec<uint8_t, 16>, size_t> pack_utf16_1_2_3( xstd::simd::vec<uint16_t, 8> v ) { return kernel::pack_utf16_1_2_3( v ); }

	// Converts a 64-byte block with only the block-level structure check.
	// Continuations must exactly match the demands made by lead bytes. Every
	// window then uses unchecked arithmetic, including overlong and surrogate
	// forms whose permissive output is the same as in the scalar decoder.
	//
	template<typename U>
	FORCE_INLINE inline std::optional<std::pair<size_t, size_t>> utf8_block_unchecked( std::span<const uint8_t> src, std::span<U> dst, size_t at, size_t out, uint64_t cont, uint64_t leads, uint64_t three ) {
		// Demands past the block would be truncated by the shifts; re-window those sequences.
		if ( ( leads & ( uint64_t( 1 ) << 63 ) ) || ( three & 0xc000000000000000ULL ) )
			return std::nullopt;
		if ( ( ( leads << 1 ) | ( three << 2 ) ) != cont )
			return std::nullopt;
		const auto eoc = ~cont >> 1;
		size_t pos = 0, o = 0;
		while ( pos <= 48 ) {
			const auto slice = eoc >> pos;
			const auto w     = ld<uint8_t, 16>( src, at + pos );
			if ( ( slice & 0xffff ) == 0xffff ) {
				st( dst, out + o, xstd::simd_cast<U>( w ) );
				o += 16;
				pos += 16;
				continue;
			}
			if ( ( slice & 0x0fff ) == 0x0fff ) {
				// The trailing four lanes are scratch.
				st( dst, out + o, xstd::simd_cast<U>( w ) );
				o += 12;
				pos += 12;
				continue;
			}
			if ( ( slice & 0x0fff ) == 0x924 ) {
				st( dst, out + o, xstd::simd_cast<U>( kernel::decode_utf8_3x4( w ) ) );
				o += 4;
				pos += 12;
				continue;
			}
			const auto m     = slice & 0x0fff;
			const auto& wide = tables::UTF8_ONE_TWO_WIDE[ m ];
			if ( wide.written ) {
				st( dst, out + o, xstd::simd_cast<U>( kernel::decode_utf8_1_2( w, wide.lo ) ) );
				if ( wide.written > 8 )
					st( dst, out + o + 8, xstd::simd_cast<U>( kernel::decode_utf8_1_2( w, wide.hi ) ) );
				o += wide.written;
				pos += 64 - std::countl_zero( m );
				continue;
			}
			const auto& row = tables::UTF8_ONE_TWO_THREE[ m ];
			if ( !row.consumed )
				break;
			const auto cp = decode_1_2_3_words<false>( xstd::simd_bit_cast<uint32_t>( shuffle_u8x16( w, row.shuffle ) ) );
			st( dst, out + o, xstd::simd_cast<U>( cp ) );
			o += 4;
			pos += row.consumed;
		}
		if ( pos )
			return std::pair{ pos, o };
		return std::nullopt;
	}
	// Streams 64-byte blocks. The compactor can leave a straddling sequence
	// for the next block; invalid structure falls back to checked windows.
	//
	template<typename U>
	FORCE_INLINE inline bool utf8_blocks( std::span<const uint8_t> src, std::span<U> dst, size_t& i, size_t& o ) {
		constexpr bool to16 = std::is_same_v<U, uint16_t>;
		bool advanced       = false;
#if AMD64_TARGET
		const auto prefix = x86::utf8_mixed_prefix( src.data() + i, src.size() - i, dst.data() + o, dst.size() - o );
		if ( prefix ) {
			i += prefix->first;
			o += prefix->second;
			advanced |= prefix->first != 0;
		}
#endif
		while ( src.size() - i >= 64 && dst.size() - o >= 64 ) {
			const auto [ cont, leads, three, has4 ] = kernel::classify_block_u8x64( src.data() + i );
			if ( has4 )
				break;
			if ( !cont ) {
				// No continuations: ASCII copies wide; lead-only garbage falls back.
				const auto v = ld<uint8_t, 64>( src, i );
				if ( !xstd::simd::none_of( ( v >= uint8_t( 0x80 ) ) ) )
					break;
				st( dst, o, xstd::simd_cast<U>( v ) );
				i += 64;
				o += 64;
				advanced = true;
				continue;
			}
			const auto eoc = ~cont >> 1;
			if ( cont == 0xaaaaaaaaaaaaaaaaULL ) {
				// Stream homogeneous two-byte runs in 32-codepoint batches.
				bool ran = false;
				while ( src.size() - i >= 64 && dst.size() - o >= 32 && kernel::utf8_2x32_to_units( src.data() + i, dst.data() + o ) ) {
					i += 64;
					o += 32;
					ran = true;
				}
				if ( !ran )
					break;
				advanced = true;
				continue;
			}
			if ( ( eoc & 0xffffffffffffULL ) == 0x924924924924ULL ) {
				// Stream homogeneous three-byte runs in 16-codepoint batches.
				bool ran = false;
				while ( src.size() - i >= 48 && dst.size() - o >= 16 && kernel::utf8_3x16_to_units( src.data() + i, dst.data() + o ) ) {
					i += 48;
					o += 16;
					ran = true;
				}
				if ( !ran )
					break;
				advanced = true;
				continue;
			}
			if constexpr ( to16 ) {
				if ( const auto block = kernel::utf8_block_to_utf16( src.data() + i, dst.data() + o, cont, leads, three ) ) {
					i += block->first;
					o += block->second;
					advanced = true;
					continue;
				}
			} else {
				if ( const auto written = kernel::utf8_block_to_utf32( src.data() + i, dst.data() + o, cont, leads, three ) ) {
					i += 64;
					o += *written;
					advanced = true;
					continue;
				}
			}
			// Validate once before attempting unchecked windows.
			const auto block = utf8_block_unchecked( src, dst, i, o, cont, leads, three );
			if ( block ) {
				i += block->first;
				o += block->second;
				advanced = true;
				continue;
			}
			size_t pos = 0;
			while ( pos <= 48 ) {
				const auto slice = eoc >> pos;
				const auto w     = ld<uint8_t, 16>( src, i + pos );
				if ( ( slice & 0xffff ) == 0xffff ) {
					if ( !xstd::simd::none_of( ( w >= uint8_t( 0x80 ) ) ) )
						break;
					st( dst, o, xstd::simd_cast<U>( w ) );
					o += 16;
					pos += 16;
					continue;
				}
				if ( ( slice & 0x0fff ) == 0x0fff ) {
					// Without the block identity, endpoints alone do not prove ASCII.
					if ( ( w >= uint8_t( 0x80 ) ).to_ullong() & 0x0fff )
						break;
					st( dst, o, xstd::simd_cast<U>( w ) );
					o += 12;
					pos += 12;
					continue;
				}
				if ( ( slice & 0x0fff ) == 0x924 ) {
					const auto a = xstd::simd_shuffle( w, w, std::integer_sequence<int, 0, 3, 6, 9>{} );
					if ( !xstd::simd::none_of( ( ( a < uint8_t( 0xe0 ) ) | ( a >= uint8_t( 0xf0 ) ) ) ) )
						break;
					st( dst, o, xstd::simd_cast<U>( kernel::decode_utf8_3x4( w ) ) );
					o += 4;
					pos += 12;
					continue;
				}
				if ( ( slice & 0xffff ) == 0xaaaa ) {
					const auto lead = xstd::simd_shuffle( w, w, std::integer_sequence<int, 0, 2, 4, 6, 8, 10, 12, 14>{} );
					if ( !xstd::simd::none_of( ( ( lead < uint8_t( 0xc0 ) ) | ( lead >= uint8_t( 0xe0 ) ) ) ) )
						break;
					const auto tail = xstd::simd_shuffle( w, w, std::integer_sequence<int, 1, 3, 5, 7, 9, 11, 13, 15>{} );
					const auto cp   = ( xstd::simd_cast<U>( lead & uint8_t( 0x1f ) ) << 6 ) | xstd::simd_cast<U>( tail & uint8_t( 0x3f ) );
					st( dst, o, cp );
					o += 8;
					pos += 16;
					continue;
				}
				const auto m    = slice & 0x0fff;
				const auto& two = tables::UTF8_ONE_TWO[ m ];
				if ( two.consumed ) {
					const auto cp = decode_utf8_1_2_row( w, two );
					if ( !cp )
						break;
					st( dst, o, xstd::simd_cast<U>( *cp ) );
					o += 6;
					pos += two.consumed;
					continue;
				}
				const auto& row = tables::UTF8_ONE_TWO_THREE[ m ];
				if ( !row.consumed )
					break;
				const auto cp = decode_utf8_1_2_3_row( w, row );
				if ( !cp )
					break;
				st( dst, o, xstd::simd_cast<U>( *cp ) );
				o += 4;
				pos += row.consumed;
			}
			if ( !pos )
				break;
			i += pos;
			advanced = true;
		}
		return advanced;
	}
	// Streams 16-byte windows, including tails and malformed blocks. Three
	// consecutive ASCII windows return control to the caller's wide copy path.
	//
	template<typename U>
	FORCE_INLINE inline bool utf8_mixed( std::span<const uint8_t> src, std::span<U> dst, size_t& i, size_t& o ) {
		bool advanced          = utf8_blocks( src, dst, i, o );
		unsigned ascii_windows = 0;
		while ( src.size() - i >= 16 && dst.size() - o >= 16 ) {
			const auto v = ld<uint8_t, 16>( src, i );
			if ( xstd::simd::none_of( ( v > uint8_t( 0x7f ) ) ) ) {
				if ( ++ascii_windows >= 3 )
					break;
				st( dst, o, xstd::simd_cast<U>( v ) );
				i += 16;
				o += 16;
			} else if ( const auto two = decode_utf8_1_2( v ) ) {
				ascii_windows = 0;
				st( dst, o, xstd::simd_cast<U>( two->first ) );
				i += two->second;
				o += 6;
			} else if ( const auto three = decode_utf8_1_2_3( v ) ) {
				ascii_windows = 0;
				st( dst, o, xstd::simd_cast<U>( three->first ) );
				i += three->second;
				o += 4;
			} else {
				break;
			}
			advanced = true;
		}
		return advanced;
	}
	template<typename U>
	FORCE_INLINE inline std::pair<size_t, size_t> utf8_to_wide( std::span<const uint8_t> src, std::span<U> dst ) {
		constexpr bool to16         = std::is_same_v<U, uint16_t>;
		constexpr size_t four_units = to16 ? 8 : 4;
		size_t i = 0, o = 0;
		while ( i < src.size() ) {
			const auto lead = src[ i ];
			if ( lead <= 0x7f ) {
				if ( src.size() - i >= 64 && dst.size() - o >= 64 && kernel::ascii_u8_to_units( src.data() + i, dst.data() + o ) ) {
					i += 64;
					o += 64;
					const auto widened = kernel::ascii_u8_to_units_prefix( src.data() + i, dst.data() + o, std::min( src.size() - i, dst.size() - o ) );
					i += widened;
					o += widened;
					continue;
				}
				const auto n = ascii_expand<to16 ? ASCII_EXPAND_16 : ASCII_EXPAND_32>( src, dst, i, o );
				if ( n && *n ) {
					i += *n;
					o += *n;
					continue;
				}
				if constexpr ( to16 ) {
					if ( src.size() - i >= 16 && dst.size() - o >= 16 ) {
						const auto v = ld<uint8_t, 16>( src, i );
						if ( xstd::simd::none_of( ( v > uint8_t( 0x7f ) ) ) ) {
							st( dst, o, xstd::simd_cast<U>( v ) );
							i += 16;
							o += 16;
							continue;
						}
					}
				}
				// Flush an ASCII tail and fall directly into the mixed streamer.
				if ( src.size() - i >= 8 && dst.size() - o >= 8 ) {
					const auto v = ld<uint8_t, 8>( src, i );
					if ( xstd::simd::none_of( ( v > uint8_t( 0x7f ) ) ) ) {
						st( dst, o, xstd::simd_cast<U>( v ) );
						i += 8;
						o += 8;
					}
				}
				if ( utf8_mixed( src, dst, i, o ) )
					continue;
			} else if ( lead < 0xe0 ) {
				if ( utf8_mixed( src, dst, i, o ) )
					continue;
			} else if ( lead < 0xf0 ) {
				if ( utf8_mixed( src, dst, i, o ) )
					continue;
				if ( src.size() - i >= 48 && dst.size() - o >= 16 && kernel::utf8_3x16_to_units( src.data() + i, dst.data() + o ) ) {
					i += 48;
					o += 16;
					continue;
				}
			} else {
				if ( src.size() - i >= 64 && dst.size() - o >= four_units * 4 && kernel::utf8_4x16_to_units( src.data() + i, dst.data() + o ) ) {
					i += 64;
					o += four_units * 4;
					continue;
				}
				if ( src.size() - i >= 16 && dst.size() - o >= four_units ) {
					if ( const auto cp = decode_utf8_4( ld<uint8_t, 16>( src, i ) ) ) {
						if constexpr ( to16 ) {
							const auto adjusted = *cp - uint32_t( 0x10000 );
							const auto hi       = xstd::simd_cast<uint16_t>( adjusted >> 10 ) | uint16_t( 0xd800 );
							const auto lo       = ( xstd::simd_cast<uint16_t>( adjusted ) & uint16_t( 0x03ff ) ) | uint16_t( 0xdc00 );
							st( dst, o, xstd::simd_shuffle( hi, lo, std::integer_sequence<int, 0, 4, 1, 5, 2, 6, 3, 7>{} ) );
						} else {
							st( dst, o, *cp );
						}
						i += 16;
						o += four_units;
						continue;
					}
				}
			}
			if ( !scalar_step<codec::utf8, unit::native_t<U>>( src, dst, i, o ) )
				break;
		}
		return { i, o };
	}
	FORCE_INLINE inline std::pair<size_t, size_t> utf8_to_utf16( std::span<const uint8_t> src, std::span<uint16_t> dst ) { return utf8_to_wide( src, dst ); }
	FORCE_INLINE inline std::pair<size_t, size_t> utf8_to_utf32( std::span<const uint8_t> src, std::span<uint32_t> dst ) { return utf8_to_wide( src, dst ); }
	FORCE_INLINE inline std::pair<size_t, size_t> utf16_to_utf32( std::span<const uint16_t> src, std::span<uint32_t> dst ) {
		size_t i = 0, o = 0;
		while ( src.size() - i >= 16 && dst.size() - o >= 16 ) {
			const auto v = ld<uint16_t, 16>( src, i );
			if ( !xstd::simd::none_of( ( ( v & uint16_t( 0xfc00 ) ) == uint16_t( 0xd800 ) ) ) )
				break;
			st( dst, o, xstd::simd_cast<uint32_t>( v ) );
			i += 16;
			o += 16;
		}
		return scalar_finish<codec::utf16<>, codec::utf32<>>( src, dst, i, o );
	}
	FORCE_INLINE inline std::pair<size_t, size_t> utf32_to_utf16( std::span<const uint32_t> src, std::span<uint16_t> dst ) {
		size_t i = 0, o = 0;
		while ( src.size() - i >= 16 && dst.size() - o >= 16 ) {
			const auto v = ld<uint32_t, 16>( src, i );
			if ( !xstd::simd::none_of( ( v > uint32_t( 0xffff ) ) ) )
				break;
			st( dst, o, xstd::simd_cast<uint16_t>( v ) );
			i += 16;
			o += 16;
		}
		return scalar_finish<codec::utf32<>, codec::utf16<>>( src, dst, i, o );
	}

	// Dispatch by encoding kind already fixes the unit primitive and count.
	//
	template<typename U, typename T>
	FORCE_INLINE inline constexpr std::span<const U> as_units( std::span<const T> slice ) {
		return { reinterpret_cast<const U*>( slice.data() ), slice.size() };
	}
	template<typename U, typename T>
	FORCE_INLINE inline constexpr std::span<U> as_units_mut( std::span<T> slice ) {
		return { reinterpret_cast<U*>( slice.data() ), slice.size() };
	}
}
