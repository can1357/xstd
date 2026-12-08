#pragma once
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>
#include "utf/codec.hpp"
#include "utf/simd.hpp"
#include "utf/native.hpp"

namespace xstd::impl::utf {
	// Use the typed codec facade when constant evaluation disallows reinterpreting a view.
	//
	template<codec::encoding E, typename C>
	FORCE_INLINE inline constexpr uint32_t decode_units( std::span<const C>& src ) {
		if constexpr ( std::is_same_v<C, typename E::unit> ) {
			return E::decode( src );
		} else {
			std::basic_string_view<C> view{ src.data(), src.size() };
			uint32_t cp = codepoint_cvt<C, E::FOREIGN>::decode( view );
			src         = src.last( view.size() );
			return cp;
		}
	}

	template<codec::encoding E, typename C>
	FORCE_INLINE inline constexpr size_t encode_units( uint32_t cp, C* out ) {
		if constexpr ( std::is_same_v<C, typename E::unit> ) {
			return E::encode( cp, out );
		} else {
			C* end = out;
			codepoint_cvt<C, E::FOREIGN>::encode( cp, end );
			return size_t( end - out );
		}
	}

	template<typename U>
	FORCE_INLINE inline size_t ascii_len( std::span<const U> src, size_t limit ) {
		auto ignore = []( auto, size_t ) {};
		if ( limit >= lane_ops::TRANS_WIDE )
			return lane_ops::ascii_run<U, lane_ops::TRANS_WIDE>( src, limit, ignore );
		if ( limit >= lane_ops::NARROW )
			return lane_ops::ascii_run<U, lane_ops::NARROW>( src, limit, ignore );
		return 0;
	}
}

namespace xstd::impl::utf::convert {
	// ASCII-only case transform applied while transcoding.
	//
	enum class ascii_case : uint8_t { preserve, lower, upper };

	FORCE_INLINE inline constexpr uint32_t base( ascii_case mode ) {
		switch ( mode ) {
			case ascii_case::lower: return 'A';
			case ascii_case::upper: return 'a';
			default: return UINT32_MAX;
		}
	}

	// Cross-width unit bridge; a no-op at machine level for equal widths.
	//
	template<typename T, typename F>
	FORCE_INLINE inline constexpr T bridge( F unit ) {
		return T( uint32_t( unit ) );
	}

	// Transcode as much input as fits, leaving the first unwritten codepoint unread.
	// SIMD may use the output after the written prefix as scratch. The identical
	// encoding / preserve shortcut copies raw units, even across a codepoint boundary.
	//
	template<codec::encoding F, codec::encoding T, typename C1, typename C2>
	inline constexpr std::pair<size_t, size_t> transcode_into_impl( std::span<const C1> src, std::span<C2> dst, ascii_case mode ) {
		using U                  = typename F::unit;
		using V                  = typename T::unit;
		constexpr bool same      = codec::same_encoding<F, T>();
		constexpr bool simd_ok   = !F::FOREIGN && !T::FOREIGN && std::is_same_v<C1, U> && std::is_same_v<C2, V>;
		const bool fold          = mode != ascii_case::preserve;
		const uint32_t fold_base = base( mode );
		if constexpr ( same ) {
			if ( !fold ) {
				size_t n = std::min( src.size(), dst.size() );
				if ( n != 0 ) {
					if ( std::is_constant_evaluated() ) {
						for ( size_t i = 0; i != n; ++i )
							dst[ i ] = bridge<C2>( U( src[ i ] ) );
					} else {
						std::memcpy( dst.data(), src.data(), n * sizeof( U ) );
					}
				}
				return { n, n };
			}
		} else if constexpr ( simd_ok ) {
			if ( !std::is_constant_evaluated() && !fold )
				if ( auto result = native::transcode<F, T, false>( src, dst ) )
					return *result;
		}

		size_t i = 0, o = 0;
		while ( i < src.size() ) {
			if constexpr ( simd_ok ) {
				if ( !std::is_constant_evaluated() ) {
					auto store = [ & ]( auto vector, size_t at ) {
						auto out = unit::cast<V>( vector );
						if ( fold )
							out = unit::fold_case( out, fold_base );
						xstd::simd::unchecked_store( out, dst.data() + o + at, out.size() );
					};
					size_t limit = std::min( src.size() - i, dst.size() - o );
					size_t n     = 0;
					if ( limit >= lane_ops::TRANS_WIDE )
						n = lane_ops::ascii_run<U, lane_ops::TRANS_WIDE>( src.subspan( i ), limit, store );
					else if ( limit >= lane_ops::NARROW )
						n = lane_ops::ascii_run<U, lane_ops::NARROW>( src.subspan( i ), limit, store );
					i += n;
					o += n;
					if ( i == src.size() )
						break;
				}
			}

			if constexpr ( same ) {
				// Preserve each encoded run, including truncated tails; only ASCII leads fold.
				//
				U front    = U( src[ i ] );
				size_t len = std::min( F::run_length( front ), src.size() - i );
				if ( dst.size() - o < len )
					break;
				uint32_t lead = front;
				if ( fold ) {
					uint32_t raw = F::FOREIGN ? unit::swap_bytes( front ) : front;
					if ( raw - fold_base <= 25 ) {
						U folded = U( raw ^ 0x20 );
						lead     = F::FOREIGN ? unit::swap_bytes( folded ) : folded;
					}
				}
				dst[ o ] = C2( lead );
				for ( size_t k = 1; k < len; ++k )
					dst[ o + k ] = bridge<C2>( U( src[ i + k ] ) );
				i += len;
				o += len;
			} else {
				auto rest   = src.subspan( i );
				uint32_t cp = decode_units<F>( rest );
				if ( fold )
					cp = unit::fold_case_scalar( cp, fold_base );
				if ( dst.size() - o < T::encoded_length( cp ) )
					break;
				o += encode_units<T>( cp, dst.data() + o );
				i = src.size() - rest.size();
			}
		}
		return { i, o };
	}

	template<codec::encoding F, codec::encoding T>
	inline constexpr std::pair<size_t, size_t> transcode_into( std::span<const typename F::unit> src, std::span<typename T::unit> dst, ascii_case mode ) {
		return transcode_into_impl<F, T>( src, dst, mode );
	}

	// Transcode all input into freshly allocated storage.
	//
	template<codec::encoding F, codec::encoding T, typename Container = std::vector<typename T::unit>>
	inline Container transcode_with_case( std::span<const typename F::unit> src, ascii_case mode ) {
		// Unit-preserving pairs already have an exact bound, even for malformed runs.
		//
		size_t capacity = src.size();
		if constexpr ( !codec::unit_preserving<F, T>() )
			capacity *= T::MAX_UNITS;
		Container out( capacity, typename Container::value_type{} );
		auto [ read, written ] = transcode_into<F, T>( src, { reinterpret_cast<typename T::unit*>( out.data() ), out.size() }, mode );
		assume( read == src.size() );
		shrink_resize( out, written );
		return out;
	}

	template<codec::encoding F, codec::encoding T, typename Container = std::vector<typename T::unit>>
	inline Container transcode( std::span<const typename F::unit> src ) {
		return transcode_with_case<F, T, Container>( src, ascii_case::preserve );
	}

	// Count the output units without materializing the transcoding.
	//
	template<codec::encoding F, codec::encoding T, typename C>
	inline constexpr size_t transcoded_len_impl( std::span<const C> src ) {
		if constexpr ( codec::unit_preserving<F, T>() ) {
			return src.size();
		} else {
			size_t n = 0, i = 0;
			while ( i < src.size() ) {
				if constexpr ( !F::FOREIGN && std::is_same_v<C, typename F::unit> ) {
					if ( !std::is_constant_evaluated() ) {
						size_t c = ascii_len( src.subspan( i ), src.size() - i );
						i += c;
						n += c;
						if ( i == src.size() )
							break;
					}
				}
				auto rest = src.subspan( i );
				n += T::encoded_length( decode_units<F>( rest ) );
				i = src.size() - rest.size();
			}
			return n;
		}
	}

	template<codec::encoding F, codec::encoding T>
	inline constexpr size_t transcoded_len( std::span<const typename F::unit> src ) {
		return transcoded_len_impl<F, T>( src );
	}
}

namespace xstd::impl::utf::compare {
	// Fold ASCII uppercase when comparing case-insensitively.
	//
	FORCE_INLINE inline constexpr uint32_t fold( uint32_t cp, bool caseless ) { return caseless ? unit::fold_case_scalar( cp, 'A' ) : cp; }

	template<typename U>
	FORCE_INLINE inline bool raw_equal( std::span<const U> a, std::span<const U> b ) {
		return a.size() == b.size() && ( a.empty() || std::memcmp( a.data(), b.data(), a.size_bytes() ) == 0 );
	}

	// Keep the permissive scalar check separate from the SIMD stream so the
	// decoder loop does not carry the transcode path's live vector state.
	//
	NO_INLINE inline bool preserves_surrogate_pairs( std::span<const uint8_t> src, std::span<const uint16_t> dst ) {
		while ( !src.empty() ) {
			const auto cp = codec::utf8::decode( src );
			if ( cp - 0xd800 <= 0x7ff || cp > 0x10ffff )
				return false;
		}
		for ( size_t k = 0; k < dst.size(); ) {
			const auto u = dst[ k ];
			if ( ( u & 0xf800 ) == 0xd800 ) {
				if ( u >= 0xdc00 || k + 1 >= dst.size() || ( dst[ k + 1 ] & 0xfc00 ) != 0xdc00 )
					return false;
				k += 2;
			} else {
				++k;
			}
		}
		return true;
	}

	// Transcode a native UTF-8 prefix into UTF-16 and accept a raw match only if
	// every surrogate in the output is a pair from one supplementary codepoint.
	// A miss is inconclusive: permissive inputs can encode equal codepoints differently.
	//
	template<codec::encoding F, codec::encoding T>
	FORCE_INLINE inline std::optional<std::pair<size_t, size_t>> transcode_equal_stream( std::span<const typename F::unit> src, std::span<const typename T::unit> target, bool caseless ) {
		if constexpr ( F::KIND != codec::kind::utf8 || T::KIND != codec::kind::utf16 ) {
			return std::nullopt;
		} else {
			using U = typename T::unit;
			U scratch[ 512 ];
			size_t total_read = 0, total_written = 0;
			while ( !src.empty() && !target.empty() ) {
				size_t capacity = std::min( std::size( scratch ), target.size() );
				auto result     = native::transcode<F, T, false>( src, { scratch, capacity } );
				if ( !result )
					return std::nullopt;
				auto [ read, written ] = *result;
				if ( read == 0 )
					break;
				std::span<const U> chunk{ scratch, written };
				auto target_chunk = target.first( written );
				if ( std::any_of( chunk.begin(), chunk.end(), []( U u ) { return ( u & 0xf800 ) == 0xd800; } ) && !preserves_surrogate_pairs( src.first( read ), chunk ) )
					return std::nullopt;
				if ( !( caseless ? lane_ops::raw_eq_ignore_ascii_case<U, lane_ops::CMP_WIDE>( chunk, target_chunk ) : raw_equal( chunk, target_chunk ) ) )
					return std::nullopt;
				total_read += read;
				total_written += written;
				src    = src.subspan( read );
				target = target.subspan( written );
			}
			if ( total_read != 0 )
				return std::pair{ total_read, total_written };
			return std::nullopt;
		}
	}

	template<size_t N, codec::encoding A, codec::encoding B>
	FORCE_INLINE inline lane_ops::cmp_step ascii_step( std::span<const typename A::unit> a, std::span<const typename B::unit> b, size_t limit, bool caseless, bool for_eq, size_t& advanced ) {
		if ( for_eq ) {
			if constexpr ( A::KIND == codec::kind::utf8 && B::KIND == codec::kind::utf16 )
				return lane_ops::ascii_eq_u8_u16<N>( a, b, limit, caseless, advanced );
			if constexpr ( A::KIND == codec::kind::utf16 && B::KIND == codec::kind::utf8 )
				return lane_ops::ascii_eq_u8_u16<N>( b, a, limit, caseless, advanced );
		}
		return lane_ops::ascii_cmp<typename A::unit, typename B::unit, N>( a, b, limit, caseless, for_eq, advanced );
	}

	// Compare by codepoint order. Equality callers only need any nonzero value on a miss.
	//
	template<codec::encoding A, codec::encoding B, typename C1, typename C2>
	inline constexpr int64_t compare_impl( std::span<const C1> a, std::span<const C2> b, bool caseless, bool for_eq ) {
		using U                     = typename A::unit;
		using V                     = typename B::unit;
		constexpr bool same         = codec::same_encoding<A, B>();
		constexpr bool native_order = !A::FOREIGN && !B::FOREIGN;
		constexpr bool unit_spans   = std::is_same_v<C1, U> && std::is_same_v<C2, V>;
		if constexpr ( same && unit_spans ) {
			// Equal raw units imply equal codepoints; a raw miss still has to decode.
			//
			if ( !std::is_constant_evaluated() && for_eq ) {
				bool equal = caseless && native_order ? lane_ops::raw_eq_ignore_ascii_case<U, lane_ops::CMP_WIDE>( a, b ) : raw_equal( a, b );
				if ( equal )
					return 0;
			}
		}

		for ( ;; ) {
			size_t limit = std::min( a.size(), b.size() );
			if ( limit == 0 )
				break;

			if constexpr ( native_order && unit_spans ) {
				if ( !std::is_constant_evaluated() ) {
					if ( limit >= lane_ops::NARROW ) {
						size_t adv = 0;
						auto step  = limit >= lane_ops::CMP_WIDE ? ascii_step<lane_ops::CMP_WIDE, A, B>( a, b, limit, caseless, for_eq, adv ) : ascii_step<lane_ops::NARROW, A, B>( a, b, limit, caseless, for_eq, adv );
						a          = a.subspan( adv );
						b          = b.subspan( adv );
						if ( step.kind == lane_ops::cmp_step::kind_t::diff )
							return step.diff;
						if ( step.kind == lane_ops::cmp_step::kind_t::equal )
							continue;
					}

					if ( for_eq ) {
						if constexpr ( A::KIND == codec::kind::utf8 && B::KIND == codec::kind::utf16 ) {
							if ( auto prefix = transcode_equal_stream<A, B>( a, b, caseless ) ) {
								a = a.subspan( prefix->first );
								b = b.subspan( prefix->second );
								continue;
							}
						} else if constexpr ( A::KIND == codec::kind::utf16 && B::KIND == codec::kind::utf8 ) {
							if ( auto prefix = transcode_equal_stream<B, A>( b, a, caseless ) ) {
								a = a.subspan( prefix->second );
								b = b.subspan( prefix->first );
								continue;
							}
						}
					}
				}
			}

			uint32_t c1 = U( a.front() ), c2 = V( b.front() );
			if ( native_order && c1 <= 0x7f && c2 <= 0x7f ) {
				if ( int64_t diff = int64_t( fold( c1, caseless ) ) - fold( c2, caseless ) )
					return diff;
				a = a.subspan( 1 );
				b = b.subspan( 1 );
				continue;
			}

			if constexpr ( same ) {
				// Skip identical encoded runs; order mismatches by decoded codepoint, not raw units.
				//
				size_t len     = A::run_length( U( c1 ) );
				bool truncated = limit < len;
				bool mismatch  = truncated || c1 != c2;
				if ( !truncated )
					for ( size_t k = 1; k < len; ++k )
						mismatch |= U( a[ k ] ) != V( b[ k ] );
				if ( !mismatch ) {
					a = a.subspan( len );
					b = b.subspan( len );
					continue;
				}
			}
			uint32_t cp1 = fold( decode_units<A>( a ), caseless );
			uint32_t cp2 = fold( decode_units<B>( b ), caseless );
			if ( cp1 != cp2 )
				return for_eq ? 1 : int64_t( cp1 ) - cp2;
		}

		// Even a remaining NUL makes a decoded sequence strictly longer.
		//
		return int( !a.empty() ) - int( !b.empty() );
	}

	FORCE_INLINE inline constexpr int order( int64_t diff ) { return int( diff > 0 ) - int( diff < 0 ); }

	template<codec::encoding A, codec::encoding B>
	inline constexpr int compare( std::span<const typename A::unit> a, std::span<const typename B::unit> b ) {
		return order( compare_impl<A, B>( a, b, false, false ) );
	}

	template<codec::encoding A, codec::encoding B>
	inline constexpr int compare_ignore_ascii_case( std::span<const typename A::unit> a, std::span<const typename B::unit> b ) {
		return order( compare_impl<A, B>( a, b, true, false ) );
	}

	template<codec::encoding A, codec::encoding B>
	inline constexpr bool equals( std::span<const typename A::unit> a, std::span<const typename B::unit> b ) {
		if constexpr ( codec::same_encoding<A, B>() && !A::FOREIGN && !B::FOREIGN )
			if ( !std::is_constant_evaluated() && lane_ops::raw_eq( a, b ) )
				return true;
		return compare_impl<A, B>( a, b, false, true ) == 0;
	}

	template<codec::encoding A, codec::encoding B>
	inline constexpr bool equals_ignore_ascii_case( std::span<const typename A::unit> a, std::span<const typename B::unit> b ) {
		if constexpr ( codec::same_encoding<A, B>() && !A::FOREIGN && !B::FOREIGN )
			if ( !std::is_constant_evaluated() && lane_ops::raw_eq_ignore_ascii_case<typename A::unit, lane_ops::CMP_WIDE>( a, b ) )
				return true;
		return compare_impl<A, B>( a, b, true, true ) == 0;
	}
}

namespace xstd::impl::utf::offset {
	template<codec::encoding F, codec::encoding T, typename C>
	FORCE_INLINE inline constexpr bool walk_impl( std::span<const C> src, size_t& at, size_t& left, size_t stop ) {
		while ( at < stop ) {
			if constexpr ( !F::FOREIGN && std::is_same_v<C, typename F::unit> ) {
				if ( !std::is_constant_evaluated() && src[ at ] < 0x80 ) {
					// Every ASCII unit costs one destination unit.
					//
					size_t run = ascii_len( src.subspan( at ), std::min( stop - at, left ) );
					at += run;
					left -= run;
					if ( at == stop )
						break;
				}
			}
			auto rest   = src.subspan( at );
			uint32_t cp = decode_units<F>( rest );
			size_t next = src.size() - rest.size();
			size_t units;
			if constexpr ( codec::unit_preserving<F, T>() )
				units = next - at;
			else
				units = T::encoded_length( cp );
			if ( units > left )
				return true;
			left -= units;
			at = next;
		}
		return false;
	}

	// Decode to the block boundary or to the first codepoint that does not fit.
	//
	template<codec::encoding F, codec::encoding T>
	FORCE_INLINE inline constexpr bool walk( std::span<const typename F::unit> src, size_t& at, size_t& left, size_t stop ) {
		return walk_impl<F, T>( src, at, left, stop );
	}

	// Move back to the lead of a sequence straddling a stride block and refund its units.
	//
	FORCE_INLINE inline constexpr void rewind( size_t& at, size_t& left, size_t base, uint64_t demand, uint64_t prev_starts, uint64_t prev_units ) {
		if ( demand == 0 ) {
			at = base;
		} else {
			int lead = msb( prev_starts );
			at       = base - 64 + size_t( lead );
			left += popcnt( prev_units >> lead );
		}
	}

	// The fixed block and the rest of a four-byte sequence starting in its last byte.
	//
	inline constexpr size_t STRIDE_SPAN = 64 + 3;

	// Count fixed 64-byte blocks with continuity tracked across their boundaries.
	//
	template<codec::encoding T>
	FORCE_INLINE inline bool strides( std::span<const uint8_t> src, size_t& at, size_t& left ) {
		constexpr bool wide = T::KIND == codec::kind::utf16;
		size_t len = src.size(), base = at;
		uint64_t demand = 0, four_last = 0, plane_last = 0;
		uint64_t prev_starts = 0, prev_units = 0;
		while ( len - base >= STRIDE_SPAN ) {
			auto [ cont, leads, three, has4 ] = kernel::classify_block_u8x64( src.data() + base );
			auto [ four, plane, next ]        = has4 || ( wide && four_last != 0 ) ? kernel::utf8_four_u8x64( src.data() + base ) : std::tuple{ uint64_t( 0 ), uint64_t( 0 ), uint64_t( 0 ) };
			if ( ( ( leads << 1 ) | ( three << 2 ) | ( four << 3 ) | demand ) != cont ) {
				rewind( at, left, base, demand, prev_starts, prev_units );
				if ( walk<codec::utf8, T>( src, at, left, base + 64 ) )
					return true;
				base   = at;
				demand = four_last = plane_last = 0;
				continue;
			}
			uint64_t starts = ~cont;
			// One bit per output unit; the second UTF-16 unit is marked on the second byte.
			//
			uint64_t units = wide ? starts | ( plane << 1 ) | plane_last | ( ( ( four << 1 ) | four_last ) & next ) : starts;
			size_t count   = popcnt( units );
			if ( count > left ) {
				uint32_t selected = kernel::nth_set_bit( units, uint32_t( left ) );
				at                = base + selected - ( ( ~starts >> selected ) & 1 );
				return true;
			}
			left -= count;
			demand      = ( leads >> 63 ) | ( three >> 62 ) | ( four >> 61 );
			four_last   = four >> 63;
			plane_last  = plane >> 63;
			prev_starts = starts;
			prev_units  = units;
			base += 64;
		}
		rewind( at, left, base, demand, prev_starts, prev_units );
		return false;
	}

	// Count boundary-anchored 64-byte windows, excluding a sequence spilling past a window.
	// The last window overlaps its predecessor; a truncated input tail is left to the codec.
	//
	template<codec::encoding T>
	FORCE_INLINE inline bool windows( std::span<const uint8_t> src, size_t& at, size_t& left ) {
		constexpr bool wide = T::KIND == codec::kind::utf16;
		size_t len          = src.size();
		while ( len >= 64 && at < len ) {
			size_t base                       = std::min( at, len - 64 );
			uint64_t live                     = ~uint64_t( 0 ) << ( at - base );
			auto [ cont, leads, three, has4 ] = kernel::classify_block_u8x64( src.data() + base );
			auto [ four, plane, next ]        = has4 ? kernel::utf8_four_u8x64( src.data() + base ) : std::tuple{ uint64_t( 0 ), uint64_t( 0 ), uint64_t( 0 ) };
			leads &= live;
			three &= live;
			four &= live;
			plane &= live;
			if ( ( ( leads << 1 ) | ( three << 2 ) | ( four << 3 ) ) != ( cont & live ) ) {
				if ( walk<codec::utf8, T>( src, at, left, base + 64 ) )
					return true;
				continue;
			}
			uint64_t starts  = ~cont & live;
			bool spill       = ( ( leads >> 63 ) | ( three >> 62 ) | ( four >> 61 ) ) != 0;
			size_t end       = spill ? size_t( msb( starts ) ) : 64;
			uint64_t counted = lane_ops::low_bits( end );
			uint64_t pairs   = wide ? ( plane << 1 ) | ( ( four << 1 ) & next ) : 0;
			uint64_t units   = ( starts | pairs ) & counted;
			size_t count     = popcnt( units );
			if ( count > left ) {
				uint32_t selected = kernel::nth_set_bit( units, uint32_t( left ) );
				at                = base + selected - ( ( ~starts >> selected ) & 1 );
				return true;
			}
			left -= count;
			at = base + end;
			if ( spill && base + 64 == len )
				break;
		}
		return false;
	}

	// Map a destination unit index back to the source codepoint that holds it.
	//
	template<codec::encoding F, codec::encoding T, typename C>
	inline constexpr size_t unit_offset_impl( std::span<const C> src, size_t n ) {
		if constexpr ( codec::unit_preserving<F, T>() && F::KIND == codec::kind::utf32 ) {
			return std::min( n, src.size() );
		} else {
			size_t at = 0, left = n;
			if constexpr ( F::KIND == codec::kind::utf8 && !codec::unit_preserving<F, T>() && std::is_same_v<C, typename F::unit> ) {
				if ( !std::is_constant_evaluated() && ( strides<T>( src, at, left ) || windows<T>( src, at, left ) ) )
					return at;
			}
			walk_impl<F, T>( src, at, left, src.size() );
			return at;
		}
	}

	template<codec::encoding F, codec::encoding T>
	inline constexpr size_t unit_offset( std::span<const typename F::unit> src, size_t n ) {
		return unit_offset_impl<F, T>( src, n );
	}
}

namespace xstd {
	// Byte order marks recognized at the head of a raw byte stream.
	//
	enum class utf_bom { utf8, utf16le, utf16be, utf32le, utf32be, none };
}

namespace xstd::impl::utf::bytes {
	template<typename U>
	FORCE_INLINE inline constexpr U read_native( const uint8_t* data ) {
		if ( std::is_constant_evaluated() ) {
			uint8_t bytes[ sizeof( U ) ]{};
			std::copy_n( data, sizeof( U ), bytes );
			return std::bit_cast<U>( bytes );
		}
		U word;
		std::memcpy( &word, data, sizeof( word ) );
		return word;
	}

	// Probe UTF-32 before UTF-16: a UTF-32 LE BOM begins with the UTF-16 LE mark.
	//
	inline constexpr std::pair<utf_bom, size_t> detect_bom( std::span<const uint8_t> data ) {
		constexpr bool little = std::endian::native == std::endian::little;
		if ( data.size() >= 3 && data[ 0 ] == 0xef && data[ 1 ] == 0xbb && data[ 2 ] == 0xbf )
			return { utf_bom::utf8, 3 };
		if ( data.size() >= 4 ) {
			uint32_t word = read_native<uint32_t>( data.data() );
			if ( word == 0xfeff )
				return { little ? utf_bom::utf32le : utf_bom::utf32be, 4 };
			if ( word == unit::swap_bytes( uint32_t( 0xfeff ) ) )
				return { little ? utf_bom::utf32be : utf_bom::utf32le, 4 };
		}
		if ( data.size() >= 2 ) {
			uint16_t word = read_native<uint16_t>( data.data() );
			if ( word == 0xfeff )
				return { little ? utf_bom::utf16le : utf_bom::utf16be, 2 };
			if ( word == unit::swap_bytes( uint16_t( 0xfeff ) ) )
				return { little ? utf_bom::utf16be : utf_bom::utf16le, 2 };
		}
		return { utf_bom::none, 0 };
	}

	// Gather aligned, native-order units from potentially unaligned bytes and drop partial units.
	//
	template<codec::encoding F, codec::encoding T, typename C>
	inline std::basic_string<C> units( std::span<const uint8_t> data ) {
		using U  = typename F::unit;
		size_t n = data.size() / sizeof( U );
		if ( n == 0 )
			return {};
		auto src = std::make_unique_for_overwrite<U[]>( n );
		std::memcpy( src.get(), data.data(), n * sizeof( U ) );
		return convert::transcode<F, T, std::basic_string<C>>( { src.get(), n } );
	}

	template<codec::encoding T, typename C>
	inline std::basic_string<C> from_bytes( std::span<const uint8_t> data ) {
		constexpr bool little = std::endian::native == std::endian::little;
		auto [ bom, skip ]    = detect_bom( data );
		auto body             = data.subspan( skip );
		switch ( bom ) {
			case utf_bom::utf16le: return units<codec::utf16<!little>, T, C>( body );
			case utf_bom::utf16be: return units<codec::utf16<little>, T, C>( body );
			case utf_bom::utf32le: return units<codec::utf32<!little>, T, C>( body );
			case utf_bom::utf32be: return units<codec::utf32<little>, T, C>( body );
			case utf_bom::utf8:
			case utf_bom::none: return convert::transcode<codec::utf8, T, std::basic_string<C>>( body );
		}
		unreachable();
	}
}

namespace xstd::impl::utf {
	template<codec::encoding E, typename C>
	FORCE_INLINE inline std::span<const typename E::unit> view_units( std::basic_string_view<C> view ) {
		static_assert( sizeof( C ) == sizeof( typename E::unit ) );
		return unit::as_units<typename E::unit>( std::span<const C>{ view.data(), view.size() } );
	}

	template<typename Enc1, typename Enc2, bool Caseless, bool ForEquality, String S1, String S2>
	inline constexpr int compare_text( S1&& a, S2&& b ) {
		using A = typename utf_encoding_for<Enc1, S1>::encoding;
		using B = typename utf_encoding_for<Enc2, S2>::encoding;
		string_view_t<S1> av{ a };
		string_view_t<S2> bv{ b };
		if ( std::is_constant_evaluated() ) {
			auto d = compare::compare_impl<A, B>( std::span{ av.data(), av.size() }, std::span{ bv.data(), bv.size() }, Caseless, ForEquality );
			return compare::order( d );
		}
		auto au = view_units<A>( av );
		auto bu = view_units<B>( bv );
		if constexpr ( ForEquality ) {
			if constexpr ( Caseless )
				return !compare::equals_ignore_ascii_case<A, B>( au, bu );
			else
				return !compare::equals<A, B>( au, bu );
		} else if constexpr ( Caseless ) {
			return compare::compare_ignore_ascii_case<A, B>( au, bu );
		} else {
			return compare::compare<A, B>( au, bu );
		}
	}
}

namespace xstd {
	struct utf_convert_result {
		size_t read, written;
	};

	// Transcode into the provided span; counts are expressed in each encoding's units.
	// The output span bounds the write even when callers use the legacy NoOutputConstraints flag.
	//
	template<typename To, typename From, bool NoOutputConstraints = false, bool ToUpper = false, bool ToLower = false>
	inline constexpr utf_convert_result utf_convert( std::basic_string_view<typename utf_encoding<From>::unit_type> view, std::span<typename utf_encoding<To>::unit_type> output ) {
		using F = typename utf_encoding<From>::encoding;
		using T = typename utf_encoding<To>::encoding;
		using namespace impl::utf;
		constexpr auto mode = ToLower ? convert::ascii_case::lower : ToUpper ? convert::ascii_case::upper : convert::ascii_case::preserve;
		std::pair<size_t, size_t> result;
		if ( std::is_constant_evaluated() ) {
			result = convert::transcode_into_impl<F, T>( std::span{ view.data(), view.size() }, output, mode );
		} else {
			std::span<typename T::unit> dst{ reinterpret_cast<typename T::unit*>( output.data() ), output.size() };
			result = convert::transcode_into<F, T>( view_units<F>( view ), dst, mode );
		}
		return { result.first, result.second };
	}

	template<typename To, typename Enc = void, Char From> requires std::is_void_v<Enc>
	inline constexpr utf_convert_result utf_convert( std::basic_string_view<From> view, std::span<typename utf_encoding<To>::unit_type> output ) {
		return utf_convert<To, From, false>( view, output );
	}

	// Convert to an owned string, preserving raw units for identical encodings.
	//
	template<typename To, typename Enc = void, String S>
	inline std::basic_string<typename utf_encoding<To>::unit_type> utf_convert( S&& in ) {
		using F = typename utf_encoding_for<Enc, S>::encoding;
		using T = typename utf_encoding<To>::encoding;
		using C = typename utf_encoding<To>::unit_type;
		if constexpr ( impl::utf::codec::same_encoding<F, T>() && std::is_same_v<C, string_unit_t<S>> ) {
			return std::basic_string<C>{ std::forward<S>( in ) };
		} else {
			return impl::utf::convert::transcode<F, T, std::basic_string<C>>( impl::utf::view_units<F>( string_view_t<S>{ in } ) );
		}
	}

	template<typename To, String S>
	inline std::basic_string<typename utf_encoding<To>::unit_type> utf_convert( S&& in, foreign_endianness_t ) {
		return utf_convert<To, codepoint_cvt<string_unit_t<S>, true>>( std::forward<S>( in ) );
	}

	// Compare decoded codepoints in order; the insensitive variants fold ASCII only.
	//
	template<typename Enc1 = void, typename Enc2 = void, String S1, String S2>
	PURE_FN inline constexpr int utf_compare( S1&& a, S2&& b ) {
		return impl::utf::compare_text<Enc1, Enc2, false, false>( std::forward<S1>( a ), std::forward<S2>( b ) );
	}

	template<typename Enc1 = void, typename Enc2 = void, String S1, String S2>
	PURE_FN inline constexpr int utf_icompare( S1&& a, S2&& b ) {
		return impl::utf::compare_text<Enc1, Enc2, true, false>( std::forward<S1>( a ), std::forward<S2>( b ) );
	}

	template<typename Enc1 = void, typename Enc2 = void, String S1, String S2>
	PURE_FN inline constexpr bool utf_cmpeq( S1&& a, S2&& b ) {
		return impl::utf::compare_text<Enc1, Enc2, false, true>( std::forward<S1>( a ), std::forward<S2>( b ) ) == 0;
	}

	template<typename Enc1 = void, typename Enc2 = void, String S1, String S2>
	PURE_FN inline constexpr bool utf_icmpeq( S1&& a, S2&& b ) {
		return impl::utf::compare_text<Enc1, Enc2, true, true>( std::forward<S1>( a ), std::forward<S2>( b ) ) == 0;
	}

	// Count the units a source would occupy once transcoded to To.
	//
	template<typename To, typename Enc = void, String S>
	PURE_FN inline constexpr size_t utf_length( S&& in ) {
		using F = typename utf_encoding_for<Enc, S>::encoding;
		using T = typename utf_encoding<To>::encoding;
		string_view_t<S> view{ in };
		if ( std::is_constant_evaluated() )
			return impl::utf::convert::transcoded_len_impl<F, T>( std::span{ view.data(), view.size() } );
		return impl::utf::convert::transcoded_len<F, T>( impl::utf::view_units<F>( view ) );
	}

	// Round destination unit n down to its source codepoint boundary, or the end of the source.
	//
	template<typename To, typename Enc = void, String S>
	PURE_FN inline constexpr size_t utf_offset( S&& in, size_t n ) {
		using F = typename utf_encoding_for<Enc, S>::encoding;
		using T = typename utf_encoding<To>::encoding;
		string_view_t<S> view{ in };
		if ( std::is_constant_evaluated() )
			return impl::utf::offset::unit_offset_impl<F, T>( std::span{ view.data(), view.size() }, n );
		return impl::utf::offset::unit_offset<F, T>( impl::utf::view_units<F>( view ), n );
	}

	// Identify a BOM and the number of bytes to skip (zero if absent).
	//
	inline constexpr std::pair<utf_bom, size_t> utf_detect_bom( std::span<const uint8_t> data ) { return impl::utf::bytes::detect_bom( data ); }

	// Transcode a byte stream, defaulting to UTF-8 when there is no BOM.
	//
	template<typename To>
	inline std::basic_string<typename utf_encoding<To>::unit_type> utf_convert( std::span<const uint8_t> data ) {
		return impl::utf::bytes::from_bytes<typename utf_encoding<To>::encoding, typename utf_encoding<To>::unit_type>( data );
	}
}
