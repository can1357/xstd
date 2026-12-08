#pragma once
#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <utility>
#include "codec.hpp"
#include "kernel.hpp"

namespace xstd::impl::utf::lane_ops {
	// Wide transcode lane count: four NEON registers on ARM and two
	// register-resident x86 widening groups on Sapphire Rapids.
	//
#if ARM64_TARGET || AMD64_TARGET
	inline constexpr size_t TRANS_WIDE = 64;
#else
	inline constexpr size_t TRANS_WIDE = 16;
#endif
	inline constexpr size_t CMP_WIDE = 16;
	inline constexpr size_t NARROW   = 8;

	// One uint64_t holds the bitmask of a scanner block's matches.
	//
	inline constexpr size_t BLOCK = 64;

	// Mask of the low n bits, n <= 64.
	//
	FORCE_INLINE inline constexpr uint64_t low_bits( size_t n ) { return n >= BLOCK ? ~uint64_t( 0 ) : ( uint64_t( 1 ) << n ) - 1; }

	// Bit i is set when pred holds for lane i. Pred sees one quarter at a
	// time so AArch64 compares one group at a time and packs it with vpaddq.
	template<typename U, typename F>
	FORCE_INLINE inline uint64_t bits64( xstd::simd::vec<U, 64> block, F&& pred ) {
		const auto quarters = xstd::simd::chunk<16>( block );
#if ARM64_TARGET
		auto bytes = [ & ]( const auto& quarter ) {
			const auto signed_bytes = -xstd::simd::mask<uint8_t, 16>( pred( quarter ) );
			return xstd::simd_to_native<uint8x16_t>( signed_bytes );
		};
		const auto m0 = bytes( quarters[ 0 ] );
		const auto m1 = bytes( quarters[ 1 ] );
		const auto m2 = bytes( quarters[ 2 ] );
		const auto m3 = bytes( quarters[ 3 ] );
		return kernel::bitmask64( m0, m1, m2, m3 );
#else
		uint64_t bits = pred( quarters[ 0 ] ).to_ullong();
		bits |= uint64_t( pred( quarters[ 1 ] ).to_ullong() ) << 16;
		bits |= uint64_t( pred( quarters[ 2 ] ).to_ullong() ) << 32;
		bits |= uint64_t( pred( quarters[ 3 ] ).to_ullong() ) << 48;
		return bits;
#endif
	}

	// bits64 for sixteen lanes.
	template<typename U, typename F>
	FORCE_INLINE inline uint64_t bits16( xstd::simd::vec<U, 16> v, F&& pred ) {
#if ARM64_TARGET
		auto mask       = -xstd::simd::mask<uint8_t, 16>( pred( v ) );
		const auto zero = vdupq_n_u8( 0 );
		return kernel::bitmask64( xstd::simd_to_native<uint8x16_t>( mask ), zero, zero, zero );
#else
		return pred( v ).to_ullong();
#endif
	}

	// Short windows occur at most once per scan; keep their tail handling
	// out of the hot block loop.
	//
	template<typename U, typename F>
	NO_INLINE inline uint64_t short_bits( std::span<const U> units, F&& pred ) {
		const size_t n = units.size();
		if ( n < 16 ) {
			std::array<U, 16> padded{};
			std::copy( units.begin(), units.end(), padded.begin() );
			return bits16( xstd::simd::unchecked_load<xstd::simd::vec<U, 16>>( padded ), pred ) & low_bits( n );
		}
		uint64_t bits = 0;
		size_t at     = 0;
		while ( at + 16 <= n ) {
			bits |= bits16( xstd::simd::unchecked_load<xstd::simd::vec<U, 16>>( units.data() + at, 16 ), pred ) << at;
			at += 16;
		}
		if ( at < n ) {
			// Overlapping lanes repeat bits already set.
			//
			bits |= bits16( xstd::simd::unchecked_load<xstd::simd::vec<U, 16>>( units.data() + n - 16, 16 ), pred ) << ( n - 16 );
		}
		return bits;
	}

	// Up to BLOCK units classified into one 64-bit mask, bit i for unit i.
	//
	template<typename U>
	struct window_view {
		enum class kind_t : uint8_t { block, short_ };
		kind_t kind;
		union {
			xstd::simd::vec<U, BLOCK> block;
			std::span<const U> units;
		};

		FORCE_INLINE explicit window_view( xstd::simd::vec<U, BLOCK> v ) : kind( kind_t::block ), block( v ) {}
		FORCE_INLINE explicit window_view( std::span<const U> v ) : kind( kind_t::short_ ), units( v ) {}

		// Bits outside a short window are always clear.
		//
		template<typename F>
		FORCE_INLINE uint64_t bits( F&& pred ) const {
			if ( kind == kind_t::block )
				return bits64( block, pred );
			return short_bits( units, pred );
		}

		// A whole block ORs its quarters before a single reduction.
		//
		template<typename F>
		FORCE_INLINE bool any( F&& pred ) const {
			if ( kind == kind_t::block ) {
				const auto [ a, b, c, d ] = xstd::simd::chunk<16>( block );
				return xstd::simd::any_of( pred( a ) | pred( b ) | pred( c ) | pred( d ) );
			}
			return bits( pred ) != 0;
		}
	};

	// The window holding data[at..] and its origin. At a short tail, reuse
	// the last whole block when possible; callers shift by at - origin.
	// Requires at < data.size().
	//
	template<typename U>
	FORCE_INLINE inline std::pair<window_view<U>, size_t> window( std::span<const U> data, size_t at ) {
		const size_t len = data.size();
		assume( at < len );
		if ( len - at >= BLOCK )
			return { window_view<U>( xstd::simd::unchecked_load<xstd::simd::vec<U, BLOCK>>( data.data() + at, BLOCK ) ), at };
		if ( len >= BLOCK )
			return { window_view<U>( xstd::simd::unchecked_load<xstd::simd::vec<U, BLOCK>>( data.data() + len - BLOCK, BLOCK ) ), len - BLOCK };
		return { window_view<U>( data.subspan( at ) ), at };
	}

	// Streams N-lane windows of data[..limit] while they are ASCII. The
	// callback also sees the first non-ASCII window: anything past the
	// returned count is scratch the caller must overwrite or discard.
	//
	template<typename U, size_t N, typename F>
	FORCE_INLINE inline size_t ascii_run( std::span<const U> data, size_t limit, F&& f ) {
		const size_t len = data.size();
		assume( N <= limit && limit <= len );
		size_t i = 0;
		for ( ;; ) {
			const auto v   = xstd::simd::unchecked_load<xstd::simd::vec<U, N>>( data.data() + i, N );
			const auto bad = unit::non_ascii_index( v );
			f( v, i );
			if ( bad )
				return i + *bad;
			i += N;
			if ( i + N > limit ) {
				if ( i == limit )
					return i;
				i = limit - N;
			}
		}
	}

	// Raw unit equality. The non-x86 loop folds four 64-byte XOR/OR trees
	// into one reduction, with a single exit branch for each 256-byte block.
	//
	template<typename U>
	inline bool raw_eq( std::span<const U> left, std::span<const U> right ) {
		if ( left.size() != right.size() )
			return false;
		const size_t byte_len = left.size_bytes();
		const auto* a         = reinterpret_cast<const uint8_t*>( left.data() );
		const auto* b         = reinterpret_cast<const uint8_t*>( right.data() );
#if AMD64_TARGET
		// libc's memcmp is runtime-multiversioned, unlike a fixed baseline loop.
		//
		return byte_len == 0 || std::memcmp( a, b, byte_len ) == 0;
#else
		auto diff     = [ & ]<size_t N>( size_t offset ) { return xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, N>>( a + offset, N ) ^ xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, N>>( b + offset, N ); };
		size_t offset = 0;
		while ( byte_len - offset >= 256 ) {
			const auto difference = ( diff.template operator()<64>( offset ) | diff.template operator()<64>( offset + 64 ) ) | ( diff.template operator()<64>( offset + 128 ) | diff.template operator()<64>( offset + 192 ) );
			if ( !xstd::simd_zero_bits( difference ) )
				return false;
			offset += 256;
		}
		while ( byte_len - offset >= 128 ) {
			const auto difference = diff.template operator()<64>( offset ) | diff.template operator()<64>( offset + 64 );
			if ( !xstd::simd_zero_bits( difference ) )
				return false;
			offset += 128;
		}
		while ( byte_len - offset >= 16 ) {
			if ( !xstd::simd_zero_bits( diff.template operator()<16>( offset ) ) )
				return false;
			offset += 16;
		}
		if ( offset == byte_len )
			return true;
		if ( byte_len >= 16 )
			return xstd::simd_zero_bits( diff.template operator()<16>( byte_len - 16 ) );
		return std::memcmp( a + offset, b + offset, byte_len - offset ) == 0;
#endif
	}

	// Complete native same-encoding equality shortcut, folding only ASCII
	// uppercase units and leaving all non-ASCII units unchanged.
	//
	template<typename U, size_t N>
	FORCE_INLINE inline bool raw_eq_ignore_ascii_case( std::span<const U> a, std::span<const U> b ) {
		const size_t len = a.size();
		if ( len != b.size() )
			return false;
		if ( len < N ) {
			for ( size_t i = 0; i != len; ++i )
				if ( unit::fold_case_scalar( unit::to_u32( a[ i ] ), 'A' ) != unit::fold_case_scalar( unit::to_u32( b[ i ] ), 'A' ) )
					return false;
			return true;
		}

		size_t i = 0;
		for ( ;; ) {
			const auto va = unit::fold_case( xstd::simd::unchecked_load<xstd::simd::vec<U, N>>( a.data() + i, N ), 'A' );
			const auto vb = unit::fold_case( xstd::simd::unchecked_load<xstd::simd::vec<U, N>>( b.data() + i, N ), 'A' );
			if ( !xstd::simd::all_of( va == vb ) )
				return false;
			i += N;
			if ( i + N > len ) {
				if ( i == len )
					return true;
				i = len - N;
			}
		}
	}

	// Outcome of an ASCII comparison sweep: resume scalar, equal through
	// limit, or the folded difference (1 for an equality-only mismatch).
	//
	struct cmp_step {
		enum class kind_t : uint8_t { non_ascii, equal, diff };
		kind_t kind;
		int64_t diff = 0;
	};

	// Native UTF-8/UTF-16 equality needs to widen only the narrower operand.
	//
	template<size_t N>
	FORCE_INLINE inline cmp_step ascii_eq_u8_u16( std::span<const uint8_t> a, std::span<const uint16_t> b, size_t limit, bool caseless, size_t& advanced ) {
		const size_t len_a = a.size(), len_b = b.size();
		assume( N <= limit && limit <= len_a && limit <= len_b );
		size_t i = 0;
		cmp_step step;
		for ( ;; ) {
			auto va = xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, N>>( a.data() + i, N );
			auto vb = xstd::simd::unchecked_load<xstd::simd::vec<uint16_t, N>>( b.data() + i, N );
			if ( unit::non_ascii_index( va ) || unit::non_ascii_index( vb ) ) {
				step = { cmp_step::kind_t::non_ascii };
				break;
			}
			if ( caseless ) {
				va = unit::fold_case( va, 'A' );
				vb = unit::fold_case( vb, 'A' );
			}
			if ( !xstd::simd::none_of( ( unit::cast<uint16_t>( va ) != vb ) ) ) {
				step = { cmp_step::kind_t::diff, 1 };
				break;
			}
			i += N;
			if ( i + N > limit ) {
				if ( i == limit ) {
					step = { cmp_step::kind_t::equal };
					break;
				}
				i = limit - N;
			}
		}
		advanced = i;
		return step;
	}

	// Compares both ASCII inputs in N-lane windows widened to uint32_t.
	// Stores the number of confirmed-equal leading units in advanced.
	//
	template<typename A, typename B, size_t N>
	FORCE_INLINE inline cmp_step ascii_cmp( std::span<const A> a, std::span<const B> b, size_t limit, bool caseless, bool for_eq, size_t& advanced ) {
		const size_t len_a = a.size(), len_b = b.size();
		assume( N <= limit && limit <= len_a && limit <= len_b );
		size_t i = 0;
		cmp_step step;
		for ( ;; ) {
			auto va = unit::widen( xstd::simd::unchecked_load<xstd::simd::vec<A, N>>( a.data() + i, N ) );
			auto vb = unit::widen( xstd::simd::unchecked_load<xstd::simd::vec<B, N>>( b.data() + i, N ) );
			if ( !xstd::simd::none_of( ( ( va | vb ) > uint32_t( 0x7f ) ) ) ) {
				step = { cmp_step::kind_t::non_ascii };
				break;
			}
			if ( caseless ) {
				va = unit::fold_case( va, 'A' );
				vb = unit::fold_case( vb, 'A' );
			}
			const auto ne = va != vb;
			if ( !xstd::simd::none_of( ne ) ) {
				if ( for_eq ) {
					step = { cmp_step::kind_t::diff, 1 };
				} else {
					const size_t p = lsb( ne.to_ullong() );
					step           = { cmp_step::kind_t::diff, int64_t( va[ p ] ) - int64_t( vb[ p ] ) };
				}
				break;
			}
			i += N;
			if ( i + N > limit ) {
				if ( i == limit ) {
					step = { cmp_step::kind_t::equal };
					break;
				}
				i = limit - N;
			}
		}
		advanced = i;
		return step;
	}

	template<bool Foreign, typename U>
	FORCE_INLINE inline constexpr U native_units( U v ) {
		if constexpr ( Foreign )
			return unit::swap_bytes( v );
		return v;
	}

	template<typename U, size_t N, bool Foreign = false>
	FORCE_INLINE inline size_t plain_prefix_n( std::span<const U> data ) {
		size_t i = 0;
		while ( i + N <= data.size() ) {
			const auto v = native_units<Foreign>( xstd::simd::unchecked_load<xstd::simd::vec<U, N>>( data.data() + i, N ) );
			if ( auto p = unit::non_plain_index( v ) )
				return i + *p;
			i += N;
		}
		// Sweep any remaining full narrow windows, then overlap the last load.
		while ( i + CMP_WIDE <= data.size() ) {
			const auto v = native_units<Foreign>( xstd::simd::unchecked_load<xstd::simd::vec<U, CMP_WIDE>>( data.data() + i, CMP_WIDE ) );
			if ( auto p = unit::non_plain_index( v ) )
				return i + *p;
			i += CMP_WIDE;
		}
		if ( i < data.size() && data.size() >= CMP_WIDE ) {
			const size_t start = data.size() - CMP_WIDE;
			const auto v       = native_units<Foreign>( xstd::simd::unchecked_load<xstd::simd::vec<U, CMP_WIDE>>( data.data() + start, CMP_WIDE ) );
			const auto p       = unit::non_plain_index( v );
			return p ? start + *p : data.size();
		}
		while ( i < data.size() && unit::to_u32( native_units<Foreign>( data[ i ] ) ) - 0x20u <= 0x5e )
			++i;
		return i;
	}

	// Longest prefix of printable, single-cell ASCII (0x20..=0x7E).
	//
	template<typename U, bool Foreign = false>
	inline size_t plain_prefix( std::span<const U> data ) {
		// A head-unit check avoids vector setup on non-ASCII text.
		//
		if ( data.empty() || unit::to_u32( native_units<Foreign>( data.front() ) ) - 0x20u > 0x5e )
			return 0;
		if constexpr ( sizeof( U ) == 1 ) {
			// A single-register probe catches short ASCII spans without
			// narrowing the stride of the long-run loop.
			if ( data.size() >= CMP_WIDE ) {
				const auto v = xstd::simd::unchecked_load<xstd::simd::vec<U, CMP_WIDE>>( data.data(), CMP_WIDE );
				if ( auto p = unit::non_plain_index( v ) )
					return *p;
			}
			return plain_prefix_n<U, TRANS_WIDE, Foreign>( data );
		} else {
			return plain_prefix_n<U, 16, Foreign>( data );
		}
	}
}

namespace xstd {
	// Length in code units of the leading printable ASCII run.
	//
	template<typename Enc = void, String S>
	inline size_t utf_plain_prefix( S&& text ) {
		using E = typename utf_encoding_for<Enc, S>::encoding;
		using C = string_unit_t<S>;
		const string_view_t<S> view{ text };
		const auto units = impl::utf::unit::as_units<typename E::unit>( std::span<const C>{ view.data(), view.size() } );
		return impl::utf::lane_ops::plain_prefix<typename E::unit, E::FOREIGN>( units );
	}
}
