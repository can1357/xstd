#pragma once
#include "../intrinsics.hpp"

#if AMD64_TARGET
	#include "tables.hpp"
	#include <algorithm>
	#include <optional>
	#include <utility>
	#include <immintrin.h>
	#if MS_COMPILER
		#include <intrin.h>
		#define XSTD_UTF_TARGET( features )
		#define XSTD_UTF_DISPATCH NO_INLINE
	#else
		#define XSTD_UTF_TARGET( features ) __attribute__( ( target( features ) ) )
		#define XSTD_UTF_DISPATCH
	#endif

namespace xstd::impl::utf::x86 {
	using progress       = std::pair<size_t, size_t>;
	using classification = std::tuple<uint64_t, uint64_t, uint64_t, bool>;

	constexpr std::array<uint8_t, 64> byte_indexes() {
		std::array<uint8_t, 64> indexes{};
		for ( size_t i = 0; i != indexes.size(); ++i )
			indexes[ i ] = uint8_t( i );
		return indexes;
	}
	inline constexpr auto BYTE_INDEXES = byte_indexes();
	inline std::atomic<uint8_t> AVAILABLE{ 0 };

	// Cache states: unknown, unavailable, base kernels, base kernels plus VL.
	//
	NO_INLINE inline uint8_t detect_available() {
		uint8_t detected = 1;
	#if MS_COMPILER
		int regs[ 4 ];
		__cpuidex( regs, 0, 0 );
		if ( regs[ 0 ] >= 7 ) {
			__cpuidex( regs, 1, 0 );
			constexpr unsigned os_avx = ( 1u << 27 ) | ( 1u << 28 );
			if ( ( unsigned( regs[ 2 ] ) & os_avx ) == os_avx && ( _xgetbv( 0 ) & 0xe6 ) == 0xe6 ) {
				__cpuidex( regs, 7, 0 );
				constexpr unsigned ebx = ( 1u << 5 ) | ( 1u << 8 ) | ( 1u << 16 ) | ( 1u << 30 );
				constexpr unsigned ecx = ( 1u << 1 ) | ( 1u << 6 );
				if ( ( unsigned( regs[ 1 ] ) & ebx ) == ebx && ( unsigned( regs[ 2 ] ) & ecx ) == ecx )
					detected = ( unsigned( regs[ 1 ] ) & ( 1u << 31 ) ) ? 3 : 2;
			}
		}
	#else
		if ( __builtin_cpu_supports( "avx2" ) && __builtin_cpu_supports( "bmi2" ) && __builtin_cpu_supports( "avx512f" ) && __builtin_cpu_supports( "avx512bw" ) && __builtin_cpu_supports( "avx512vbmi" ) &&
			 __builtin_cpu_supports( "avx512vbmi2" ) )
			detected = __builtin_cpu_supports( "avx512vl" ) ? 3 : 2;
	#endif
		AVAILABLE.store( detected, std::memory_order_relaxed );
		return detected;
	}

	FORCE_INLINE inline uint8_t runtime_features() {
		if ( auto cached = AVAILABLE.load( std::memory_order_relaxed ) )
			return cached;
		return detect_available();
	}

	// Reports whether the AVX-512 VBMI2/BMI2 compaction kernels can run.
	//
	FORCE_INLINE inline bool available() {
	#if defined( __AVX2__ ) && defined( __BMI2__ ) && defined( __AVX512F__ ) && defined( __AVX512BW__ ) && defined( __AVX512VBMI__ ) && defined( __AVX512VBMI2__ )
		return true;
	#else
		return runtime_features() >= 2;
	#endif
	}

	// The native wide512 driver additionally enables AVX-512VL.
	//
	FORCE_INLINE inline bool available_vl() {
	#if defined( __AVX2__ ) && defined( __BMI2__ ) && defined( __AVX512F__ ) && defined( __AVX512BW__ ) && defined( __AVX512VBMI__ ) && defined( __AVX512VBMI2__ ) && defined( __AVX512VL__ )
		return true;
	#else
		return runtime_features() == 3;
	#endif
	}

	FORCE_INLINE
	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto load_u8x64( const uint8_t* src ) -> __m512i { return _mm512_loadu_si512( src ); }
	FORCE_INLINE
	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto load_u16x32( const uint16_t* src ) -> __m512i { return _mm512_loadu_si512( src ); }

	FORCE_INLINE
	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto load_u32x16( const uint32_t* src ) -> __m512i { return _mm512_loadu_si512( src ); }

	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto load_constant( const std::array<uint8_t, 64>& bytes ) -> __m512i { return _mm512_loadu_si512( bytes.data() ); }

	FORCE_INLINE
	inline auto low_mask32( size_t count ) -> uint32_t { return count >= 32 ? UINT32_MAX : ( uint32_t{ 1 } << count ) - 1; }

	FORCE_INLINE
	inline auto low_mask16( size_t count ) -> uint16_t { return count >= 16 ? UINT16_MAX : ( uint32_t{ 1 } << count ) - 1; }

	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto store_utf32_half( __m512i decoded, uint32_t* dst, size_t count ) -> void {
		auto low = _mm512_cvtepu16_epi32( _mm512_castsi512_si256( decoded ) );

		_mm512_mask_storeu_epi32( dst, low_mask16( count ), low );
		if ( count > 16 ) {
			auto high = _mm512_shuffle_i32x4( decoded, decoded, 0x4e );
			high      = _mm512_cvtepu16_epi32( _mm512_castsi512_si256( high ) );

			_mm512_mask_storeu_epi32( ( dst + 16 ), low_mask16( count - 16 ), high );
		}
	}

	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto decode_utf16_half( __m256i index_bytes, __m512i cleared, __m512i before_non_ascii, __m512i third_leads, bool has_three ) -> __m512i {
		auto indexes  = _mm512_cvtepu8_epi16( index_bytes );
		auto last     = _mm512_maskz_permutexvar_epi8( 0x5555'5555'5555'5555, indexes, cleared );
		auto previous = _mm512_add_epi16( indexes, _mm512_set1_epi16( -1 ) );
		auto second   = _mm512_slli_epi16( _mm512_maskz_permutexvar_epi8( 0x5555'5555'5555'5555, previous, before_non_ascii ), 6 );
		auto decoded  = _mm512_or_si512( last, second );
		if ( !has_three ) {
			return decoded;
		}
		previous   = _mm512_add_epi16( previous, _mm512_set1_epi16( -1 ) );
		auto third = _mm512_slli_epi16( _mm512_maskz_permutexvar_epi8( 0x5555'5555'5555'5555, previous, third_leads ), 12 );
		return _mm512_or_si512( decoded, third );
	}
	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto block_one_two_to_utf16( __m512i cleared, __m512i before_non_ascii, uint64_t ends, uint16_t* dst ) -> void {

		auto indexes  = _mm512_add_epi8( load_constant( BYTE_INDEXES ), _mm512_set1_epi8( -1 ) );
		auto previous = _mm512_permutexvar_epi8( indexes, before_non_ascii );
		auto low      = _mm512_or_si512( _mm512_cvtepu8_epi16( _mm512_castsi512_si256( cleared ) ), _mm512_slli_epi16( _mm512_cvtepu8_epi16( _mm512_castsi512_si256( previous ) ), 6 ) );
		auto low_mask = uint32_t( ends );

		_mm512_mask_compressstoreu_epi16( dst, low_mask, low );
		auto high_mask = uint32_t( ends >> 32 );
		if ( high_mask != 0 ) {
			auto cleared_high  = _mm512_shuffle_i32x4( cleared, cleared, 0x4e );
			auto previous_high = _mm512_shuffle_i32x4( previous, previous, 0x4e );
			auto high          = _mm512_or_si512( _mm512_cvtepu8_epi16( _mm512_castsi512_si256( cleared_high ) ), _mm512_slli_epi16( _mm512_cvtepu8_epi16( _mm512_castsi512_si256( previous_high ) ), 6 ) );
			_mm512_mask_compressstoreu_epi16( dst + std::popcount( low_mask ), high_mask, high );
		}
	}
	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto block_capped_one_two_to_utf16( __m512i cleared, __m512i before_non_ascii, uint64_t ends, uint16_t* dst ) -> void {

		auto indexes  = _mm512_maskz_compress_epi8( ends, load_constant( BYTE_INDEXES ) );
		indexes       = _mm512_cvtepu8_epi16( _mm512_castsi512_si256( indexes ) );
		auto last     = _mm512_maskz_permutexvar_epi8( 0x5555'5555'5555'5555, indexes, cleared );
		auto previous = _mm512_add_epi16( indexes, _mm512_set1_epi16( -1 ) );
		auto second   = _mm512_slli_epi16( _mm512_maskz_permutexvar_epi8( 0x5555'5555'5555'5555, previous, before_non_ascii ), 6 );

		_mm512_storeu_si512( dst, _mm512_or_si512( last, second ) );
	}

	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2,bmi2" )
	inline auto block_to_utf16( __m512i input, uint16_t* dst, uint64_t continuation, uint64_t leads, uint64_t three ) -> std::optional<progress> {
		auto complete = ( leads & ( uint64_t{ 1 } << 63 ) ) ? ( uint64_t{ 1 } << 63 ) - 1 : ( three & ( uint64_t{ 1 } << 62 ) ) ? ( uint64_t{ 1 } << 62 ) - 1 : UINT64_MAX;
		if ( ( continuation & complete ) != ( ( ( leads << 1 ) | ( three << 2 ) ) & complete ) ) {
			return std::nullopt;
		}
		uint64_t ends = ( ~continuation >> 1 ) & complete;
		if ( complete == UINT64_MAX ) {
			ends |= uint64_t{ 1 } << 63;
		}
		auto active_three = three & complete;
		auto total        = std::popcount( ends );
		auto capped       = active_three == 0 && total >= 33 && total <= 40;
		if ( capped ) {
			ends = _pdep_u64( uint64_t( UINT32_MAX ), ends );
		}
		size_t written        = std::popcount( ends );
		size_t consumed       = 64 - std::countl_zero( ends );
		auto not_ascii        = continuation | leads;
		auto non_ascii_tags   = _mm512_maskz_mov_epi8( not_ascii, _mm512_set1_epi8( -64 ) );
		auto cleared          = _mm512_andnot_si512( non_ascii_tags, input );
		auto before_non_ascii = _mm512_maskz_mov_epi8( not_ascii >> 1, cleared );
		if ( capped ) {

			block_capped_one_two_to_utf16( cleared, before_non_ascii, ends, dst );
			return progress{ consumed, written };
		}
		if ( active_three == 0 ) {

			block_one_two_to_utf16( cleared, before_non_ascii, ends, dst );
			return progress{ consumed, written };
		}

		auto indexes     = _mm512_maskz_compress_epi8( ends, load_constant( BYTE_INDEXES ) );
		auto third_leads = _mm512_maskz_mov_epi8( active_three, cleared );

		auto decoded = decode_utf16_half( _mm512_castsi512_si256( indexes ), cleared, before_non_ascii, third_leads, active_three != 0 );

		_mm512_mask_storeu_epi16( dst, low_mask32( written ), decoded );
		if ( written > 32 ) {
			// Swap the 256-bit halves so the remaining indexes can use the same
			// widening decoder without requiring AVX-512DQ extraction.
			auto high = _mm512_shuffle_i32x4( indexes, indexes, 0x4e );

			auto decoded = decode_utf16_half( _mm512_castsi512_si256( high ), cleared, before_non_ascii, third_leads, active_three != 0 );

			_mm512_mask_storeu_epi16( ( dst + 32 ), low_mask32( written - 32 ), decoded );
		}
		return progress{ consumed, written };
	}

	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto block_to_utf32( __m512i input, uint32_t* dst, uint64_t continuation, uint64_t leads, uint64_t three ) -> std::optional<progress> {
		auto complete = ( leads & ( uint64_t{ 1 } << 63 ) ) ? ( uint64_t{ 1 } << 63 ) - 1 : ( three & ( uint64_t{ 1 } << 62 ) ) ? ( uint64_t{ 1 } << 62 ) - 1 : UINT64_MAX;
		if ( ( continuation & complete ) != ( ( ( leads << 1 ) | ( three << 2 ) ) & complete ) ) {
			return std::nullopt;
		}
		uint64_t ends = ( ~continuation >> 1 ) & complete;
		if ( complete == UINT64_MAX ) {
			ends |= uint64_t{ 1 } << 63;
		}
		size_t written  = std::popcount( ends );
		size_t consumed = 64 - std::countl_zero( ends );

		auto indexes          = _mm512_maskz_compress_epi8( ends, load_constant( BYTE_INDEXES ) );
		auto not_ascii        = continuation | leads;
		auto non_ascii_tags   = _mm512_maskz_mov_epi8( not_ascii, _mm512_set1_epi8( -64 ) );
		auto cleared          = _mm512_andnot_si512( non_ascii_tags, input );
		auto before_non_ascii = _mm512_maskz_mov_epi8( not_ascii >> 1, cleared );
		auto third_leads      = _mm512_maskz_mov_epi8( three & complete, cleared );

		auto decoded = decode_utf16_half( _mm512_castsi512_si256( indexes ), cleared, before_non_ascii, third_leads, three != 0 );

		store_utf32_half( decoded, dst, std::min<size_t>( written, 32 ) );
		if ( written > 32 ) {
			auto high = _mm512_shuffle_i32x4( indexes, indexes, 0x4e );

			auto decoded = decode_utf16_half( _mm512_castsi512_si256( high ), cleared, before_non_ascii, third_leads, three != 0 );

			store_utf32_half( decoded, ( dst + 32 ), written - 32 );
		}
		return progress{ consumed, written };
	}

	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2,bmi2" )
	inline auto encode_utf16_one_two( __m512i input, uint32_t ascii, uint8_t* dst ) -> size_t {
		auto bits   = _mm512_ternarylogic_epi32( _mm512_slli_epi16( input, 8 ), _mm512_srli_epi16( input, 6 ), _mm512_set1_epi16( 0x3f3f ), 0xa8 );
		auto packed = _mm512_mask_add_epi16( input, ~ascii, bits, _mm512_set1_epi16( -32'576 ) );
		auto output = 0x5555'5555'5555'5555 | _pdep_u64( uint64_t( ~ascii ), 0xaaaa'aaaa'aaaa'aaaa );

		_mm512_storeu_si512( dst, _mm512_maskz_compress_epi8( output, packed ) );
		return 64 - std::popcount( ascii );
	}

	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2,bmi2" )
	inline auto encode_utf32_one_two( __m512i a, __m512i b, uint8_t* dst ) -> size_t {
		// Take the low word from each dword across both vectors, in source order.
		auto low_words = _mm512_set_epi64( 0x003e'003c'003a'0038, 0x0036'0034'0032'0030, 0x002e'002c'002a'0028, 0x0026'0024'0022'0020, 0x001e'001c'001a'0018, 0x0016'0014'0012'0010, 0x000e'000c'000a'0008, 0x0006'0004'0002'0000 );
		auto input     = _mm512_permutex2var_epi16( a, low_words, b );
		auto ascii     = _mm512_cmplt_epu16_mask( input, _mm512_set1_epi16( 0x80 ) );

		return encode_utf16_one_two( input, ascii, dst );
	}

	// Dword lanes containing a unit and its predecessor, with the predecessor
	// in the low word for `pmaddwd`.
	constexpr std::array<uint16_t, 32> pair_indexes( uint16_t first ) {
		std::array<uint16_t, 32> indexes{};
		for ( size_t i = 0; i != indexes.size(); ++i )
			indexes[ i ] = first + ( i + 1 ) / 2;
		return indexes;
	}

	// High six bits classify UTF-16 into two- and three-byte BMP scalars,
	// skipped high surrogates, and four-byte scalars completed by low surrogates.
	// ASCII is the sole exception in class zero.
	inline constexpr auto UTF16_WIDTH = [] {
		std::array<uint8_t, 64> widths{};
		widths.fill( 3 );
		widths[ 0 ] = widths[ 1 ] = 2;
		widths[ 0xd800 >> 10 ]    = 0;
		widths[ 0xdc00 >> 10 ]    = 4;
		return widths;
	}();
	inline constexpr int32_t TAG_TWO   = int32_t( 0x80c00000u );
	inline constexpr int32_t TAG_THREE = int32_t( 0x8080e000u );
	inline constexpr int32_t TAG_FOUR  = int32_t( 0x808080f0u );

	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline size_t store_tagged( __m512i input, __m512i tags, uint16_t ascii, uint8_t* dst );

	// Writes one half of a validated UTF-16 block, emitting pairs at their low
	// surrogate. The table gives a skipped high surrogate no output slots.
	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto encode_pair_half( __m512i words, uint16_t low, uint8_t* dst ) -> size_t {
		auto unit = _mm512_srli_epi32( words, 16 );
		// pmaddwd reads the pair as signed shorts: undo the signed surrogate
		// bases while adding 0x10000 to the two payloads.
		auto pair = _mm512_madd_epi16( words, _mm512_set1_epi32( 0x0001'0400 ) );

		auto classes   = _mm512_loadu_si512( UTF16_WIDTH.data() );
		auto width     = _mm512_permutexvar_epi8( _mm512_srli_epi32( unit, 10 ), classes );
		auto templates = _mm512_setr_epi32( 0, INT32_MIN, TAG_TWO, TAG_THREE, TAG_FOUR, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 );
		auto tags      = _mm512_permutexvar_epi32( width, templates );
		auto cp        = _mm512_mask_add_epi32( unit, low, pair, _mm512_set1_epi32( 0x10000 + 0x2800 * 1024 + 0x2400 ) );
		auto ascii     = _mm512_cmplt_epu32_mask( unit, _mm512_set1_epi32( 0x80 ) );
		tags           = _mm512_mask_mov_epi32( tags, ascii, _mm512_set1_epi32( INT32_MIN ) );

		return store_tagged( cp, tags, ascii, dst );
	}


	// Extracts six-bit payloads from each code point, right-aligned in a
	// dword. Tag sign bits select the live slots (including ASCII NUL).
	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto store_tagged( __m512i input, __m512i tags, uint16_t ascii, uint8_t* dst ) -> size_t {
		auto groups = _mm512_multishift_epi64_epi8( _mm512_set1_epi64( 0x2026'2c32'0006'0c12 ), input );
		// The four-byte lead uses only three bits, even for permissive UTF-32.
		auto packed = _mm512_ternarylogic_epi32( groups, _mm512_set1_epi32( 0x3f3f'3f07 ), tags, 0xea );
		packed      = _mm512_mask_slli_epi32( packed, ascii, input, 24 );
		auto keep   = _mm512_movepi8_mask( tags );

		_mm512_storeu_si512( dst, _mm512_maskz_compress_epi8( keep, packed ) );
		return std::popcount( keep );
	}

	template<bool Strict>
	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2,bmi2" )
	inline auto mixed_utf32_to_utf8( const uint32_t* src, uint8_t* dst ) -> std::optional<size_t> {

		auto input = load_u32x16( src );
		if constexpr ( Strict ) {
			auto from_surrogates = _mm512_sub_epi32( input, _mm512_set1_epi32( 0xd800 ) );
			auto invalid         = _mm512_cmplt_epu32_mask( from_surrogates, _mm512_set1_epi32( 0x800 ) ) | _mm512_cmpgt_epu32_mask( input, _mm512_set1_epi32( 0x10ffff ) );
			if ( invalid != 0 ) {
				return std::nullopt;
			}
		}
		auto ascii = _mm512_cmplt_epu32_mask( input, _mm512_set1_epi32( 0x80 ) );
		auto two   = _mm512_cmplt_epu32_mask( input, _mm512_set1_epi32( 0x800 ) );
		auto three = _mm512_cmplt_epu32_mask( input, _mm512_set1_epi32( 0x10000 ) );

		auto tags = _mm512_mask_mov_epi32( _mm512_set1_epi32( TAG_FOUR ), three, _mm512_set1_epi32( TAG_THREE ) );
		tags      = _mm512_mask_mov_epi32( tags, two, _mm512_set1_epi32( TAG_TWO ) );
		tags      = _mm512_mask_mov_epi32( tags, ascii, _mm512_set1_epi32( INT32_MIN ) );

		return store_tagged( input, tags, ascii, dst );
	}
	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2,bmi2" )
	XSTD_UTF_DISPATCH inline auto encode_utf16_prefix( const uint16_t* src, size_t len, uint8_t* dst, size_t dst_len ) -> progress {
		size_t consumed = 0, written = 0;
		while ( len - consumed >= 64 && dst_len - written >= 64 ) {

			auto first = load_u16x32( ( src + consumed ) );

			auto second   = load_u16x32( ( src + consumed + 32 ) );
			auto combined = _mm512_or_si512( first, second );
			if ( _mm512_cmplt_epu16_mask( combined, _mm512_set1_epi16( 0x0080 ) ) != UINT32_MAX ) {
				break;
			}

			{
				_mm256_storeu_si256( reinterpret_cast<__m256i*>( ( dst + written ) ), _mm512_cvtepi16_epi8( first ) );
				_mm256_storeu_si256( reinterpret_cast<__m256i*>( ( dst + written + 32 ) ), _mm512_cvtepi16_epi8( second ) );
			}
			consumed += 64;
			written += 64;
		}
		while ( len - consumed >= 64 && dst_len - written >= 128 ) {

			auto first = load_u16x32( ( src + consumed ) );

			auto second   = load_u16x32( ( src + consumed + 32 ) );
			auto combined = _mm512_or_si512( first, second );
			if ( _mm512_cmplt_epu16_mask( combined, _mm512_set1_epi16( 0x0800 ) ) != UINT32_MAX ) {
				break;
			}
			auto first_ascii  = _mm512_cmplt_epu16_mask( first, _mm512_set1_epi16( 0x0080 ) );
			auto second_ascii = _mm512_cmplt_epu16_mask( second, _mm512_set1_epi16( 0x0080 ) );

			auto first_written = encode_utf16_one_two( first, first_ascii, ( dst + written ) );

			auto second_written = encode_utf16_one_two( second, second_ascii, ( dst + written + first_written ) );
			consumed += 64;
			written += first_written + second_written;
		}
		auto previous    = _mm512_setzero_si512();
		uint32_t pending = 0;
		// The first half emits at most 49 bytes (a low surrogate in lane 0).
		// The second half can then write one full 64-byte scratch vector.
		while ( len - consumed >= 32 && dst_len - written >= 113 ) {

			auto input = load_u16x32( ( src + consumed ) );
			auto kind  = _mm512_and_si512( input, _mm512_set1_epi16( int16_t( 0xfc00 ) ) );
			auto high  = _mm512_cmpeq_epi16_mask( kind, _mm512_set1_epi16( int16_t( 0xd800 ) ) );
			auto low   = _mm512_cmpeq_epi16_mask( kind, _mm512_set1_epi16( int16_t( 0xdc00 ) ) );
			if ( low != ( ( high << 1 ) | pending ) ) {
				break;
			}
			// Emit pairs at the low surrogate, not the high. A leading low
			// gets its high from the previous register. Input loads always
			// advance 32 units, independent of the distribution of pairs.

			static constexpr auto first_indexes  = pair_indexes( 31 );
			static constexpr auto second_indexes = pair_indexes( 15 );
			auto first                           = _mm512_loadu_si512( first_indexes.data() );
			auto second                          = _mm512_loadu_si512( second_indexes.data() );
			auto a                               = _mm512_permutex2var_epi16( previous, first, input );
			auto b                               = _mm512_permutexvar_epi16( second, input );
			written += encode_pair_half( a, uint16_t( low ), dst + written );
			written += encode_pair_half( b, uint16_t( low >> 16 ), dst + written );
			previous = input;
			pending  = high >> 31;
			consumed += 32;
		}
		// A trailing high owns no output yet; retry it in the fallback.
		return { consumed - pending, written };
	}

	template<bool Strict>
	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2,bmi2" )
	XSTD_UTF_DISPATCH inline auto encode_utf32_prefix( const uint32_t* src, size_t len, uint8_t* dst, size_t dst_len ) -> progress {
		size_t consumed = 0, written = 0;
		while ( len - consumed >= 64 && dst_len - written >= 64 ) {

			auto a        = load_u32x16( ( src + consumed ) );
			auto b        = load_u32x16( ( src + consumed + 16 ) );
			auto c        = load_u32x16( ( src + consumed + 32 ) );
			auto d        = load_u32x16( ( src + consumed + 48 ) );
			auto combined = _mm512_or_si512( _mm512_or_si512( a, b ), _mm512_or_si512( c, d ) );
			if ( _mm512_cmplt_epu32_mask( combined, _mm512_set1_epi32( 0x0080 ) ) != UINT16_MAX ) {
				break;
			}

			{
				_mm_storeu_si128( reinterpret_cast<__m128i*>( ( dst + written ) ), _mm512_cvtepi32_epi8( a ) );
				_mm_storeu_si128( reinterpret_cast<__m128i*>( ( dst + written + 16 ) ), _mm512_cvtepi32_epi8( b ) );
				_mm_storeu_si128( reinterpret_cast<__m128i*>( ( dst + written + 32 ) ), _mm512_cvtepi32_epi8( c ) );
				_mm_storeu_si128( reinterpret_cast<__m128i*>( ( dst + written + 48 ) ), _mm512_cvtepi32_epi8( d ) );
			}
			consumed += 64;
			written += 64;
		}
		while ( len - consumed >= 64 && dst_len - written >= 128 ) {

			auto a        = load_u32x16( ( src + consumed ) );
			auto b        = load_u32x16( ( src + consumed + 16 ) );
			auto c        = load_u32x16( ( src + consumed + 32 ) );
			auto d        = load_u32x16( ( src + consumed + 48 ) );
			auto combined = _mm512_or_si512( _mm512_or_si512( a, b ), _mm512_or_si512( c, d ) );
			if ( _mm512_cmplt_epu32_mask( combined, _mm512_set1_epi32( 0x0800 ) ) != UINT16_MAX ) {
				break;
			}

			auto wa = encode_utf32_one_two( a, b, ( dst + written ) );
			auto wb = encode_utf32_one_two( c, d, ( dst + written + wa ) );
			consumed += 64;
			written += wa + wb;
		}
		while ( len - consumed >= 16 && dst_len - written >= 64 ) {

			auto block = mixed_utf32_to_utf8<Strict>( ( src + consumed ), ( dst + written ) );
			if ( !block )
				break;
			consumed += 16;
			written += *block;
		}
		return { consumed, written };
	}

	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto classify_masks( __m512i input ) -> std::tuple<uint64_t, uint64_t, uint64_t> {
		auto ascii        = _mm512_cmplt_epu8_mask( input, _mm512_set1_epi8( -128 ) );
		auto leads        = _mm512_cmpge_epu8_mask( input, _mm512_set1_epi8( -64 ) );
		auto continuation = ~( ascii | leads );
		auto three        = _mm512_cmpge_epu8_mask( input, _mm512_set1_epi8( -32 ) );
		return { continuation, leads, three };
	}

	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	inline auto classify_input( __m512i input ) -> classification {

		auto [ continuation, leads, three ] = classify_masks( input );
		auto has_four                       = _mm512_cmpgt_epu8_mask( input, _mm512_set1_epi8( -17 ) ) != 0;
		return { continuation, leads, three, has_four };
	}

	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	XSTD_UTF_DISPATCH inline auto classify( const uint8_t* src ) -> classification {

		auto input = load_u8x64( src );

		return classify_input( input );
	}

	template<bool Utf32>
	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2,bmi2" )
	XSTD_UTF_DISPATCH inline auto decode_utf8_prefix( const uint8_t* src, size_t len, uint8_t* dst, size_t dst_len ) -> progress {
		size_t consumed = 0, written = 0;
		auto input_limit = std::min( len, dst_len );
		while ( input_limit - consumed >= 64 ) {

			auto input = load_u8x64( ( src + consumed ) );

			auto [ continuation, leads, three ] = classify_masks( input );
			if ( continuation == 0 || ( three != 0 && _mm512_cmpgt_epu8_mask( input, _mm512_set1_epi8( -17 ) ) != 0 ) ) {
				break;
			}
			std::optional<progress> block;
			if constexpr ( Utf32 )
				block = block_to_utf32( input, reinterpret_cast<uint32_t*>( dst ) + written, continuation, leads, three );
			else
				block = block_to_utf16( input, reinterpret_cast<uint16_t*>( dst ) + written, continuation, leads, three );
			if ( !block )
				break;
			auto [ used, output ] = *block;
			if ( used == 0 ) {
				break;
			}
			consumed += used;
			written += output;
		}
		return { consumed, written };
	}

	// Keep the vector argument and its producer in the same target ABI. The
	// baseline wrappers never receive or pass a ZMM register.
	//
	template<typename U>
	XSTD_UTF_TARGET( "avx2,avx512f,avx512bw,avx512vbmi,avx512vbmi2" )
	XSTD_UTF_DISPATCH inline std::optional<progress> decode_block( const uint8_t* src, U* dst, uint64_t continuation, uint64_t leads, uint64_t three ) {
		auto input = load_u8x64( src );
		if constexpr ( sizeof( U ) == 2 )
			return block_to_utf16( input, dst, continuation, leads, three );
		else
			return block_to_utf32( input, dst, continuation, leads, three );
	}

	// Classifies one UTF-8 block when AVX-512 VBMI2 is available.
	//
	FORCE_INLINE inline std::optional<classification> classify_block( const uint8_t* src ) {
		if ( !available() )
			return std::nullopt;
		return classify( src );
	}

	// Decodes a maximal complete one-to-three-byte prefix to UTF-16.
	//
	FORCE_INLINE inline std::optional<progress> utf8_block_to_utf16( const uint8_t* src, uint16_t* dst, uint64_t continuation, uint64_t leads, uint64_t three ) {
		if ( !available() )
			return std::nullopt;
		return decode_block( src, dst, continuation, leads, three );
	}

	// Decodes one complete one-to-three-byte block to UTF-32.
	//
	FORCE_INLINE inline std::optional<size_t> utf8_block_to_utf32( const uint8_t* src, uint32_t* dst, uint64_t continuation, uint64_t leads, uint64_t three ) {
		if ( !available() )
			return std::nullopt;
		auto block = decode_block( src, dst, continuation, leads, three );
		if ( !block || block->first != 64 )
			return std::nullopt;
		return block->second;
	}

	// Decodes heterogeneous one-to-three-byte UTF-8 with one dispatch.
	//
	template<typename U>
	FORCE_INLINE inline std::optional<progress> utf8_mixed_prefix( const uint8_t* src, size_t len, U* dst, size_t dst_len ) {
		if ( !available() )
			return std::nullopt;
		return decode_utf8_prefix<sizeof( U ) == 4>( src, len, reinterpret_cast<uint8_t*>( dst ), dst_len );
	}

	// Encodes a well-formed UTF-16 prefix with one AVX-512 dispatch.
	//
	FORCE_INLINE inline std::optional<progress> utf16_to_utf8_prefix( const uint16_t* src, size_t len, uint8_t* dst, size_t dst_len ) {
		if ( !available() )
			return std::nullopt;
		return encode_utf16_prefix( src, len, dst, dst_len );
	}

	// Encodes a maximal in-range UTF-32 prefix with one AVX-512 dispatch.
	//
	template<bool Strict>
	FORCE_INLINE inline std::optional<progress> utf32_to_utf8_prefix( const uint32_t* src, size_t len, uint8_t* dst, size_t dst_len ) {
		if ( !available() )
			return std::nullopt;
		return encode_utf32_prefix<Strict>( src, len, dst, dst_len );
	}
}
	#undef XSTD_UTF_DISPATCH
#else
namespace xstd::impl::utf::x86 {}
#endif
