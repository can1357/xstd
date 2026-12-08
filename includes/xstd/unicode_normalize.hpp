#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include "utf/normalize_data.hpp"
#include "utf/props_data.hpp"
#include "utf/simd.hpp"

namespace xstd {
	// Unicode 17 canonical and compatibility normalization forms.
	//
	enum class normalization_form { nfc, nfd, nfkc, nfkd };

	// Minimum UTF-8 byte capacity needed by the allocation-free operation.
	//
	struct normalization_error {
		size_t required_capacity;
	};
}

namespace xstd::impl::utf::normalize {
	using form = normalization_form;

	inline constexpr uint64_t CCC_MASK                     = 0xff;
	inline constexpr uint64_t NFD_NO_BIT                   = 1ull << 8;
	inline constexpr uint64_t NFC_MAYBE_BIT                = 1ull << 9;
	inline constexpr uint64_t NFC_NO_BIT                   = 1ull << 10;
	inline constexpr uint32_t DECOMPOSITION_SHIFT          = 11;
	inline constexpr uint64_t DECOMPOSITION_MASK           = 0x07ff;
	inline constexpr uint64_t DECOMPOSITION_ORDER_BIT      = 1ull << 22;
	inline constexpr uint32_t COMPOSITION_SHIFT            = 23;
	inline constexpr uint64_t COMPOSITION_MASK             = 0x01ff;
	inline constexpr uint64_t NFKD_NO_BIT                  = 1ull << 32;
	inline constexpr uint64_t NFKC_MAYBE_BIT               = 1ull << 33;
	inline constexpr uint64_t NFKC_NO_BIT                  = 1ull << 34;
	inline constexpr uint32_t NFKD_DECOMPOSITION_SHIFT     = 35;
	inline constexpr uint64_t NFKD_DECOMPOSITION_MASK      = 0x0fff;
	inline constexpr uint64_t NFKD_DECOMPOSITION_ORDER_BIT = 1ull << 47;
	inline constexpr size_t ORDER_STACK                    = 16;
	inline constexpr uint64_t CODEPOINT_MASK               = ( 1ull << 21 ) - 1;

	inline constexpr uint32_t S_BASE = 0xac00, L_BASE = 0x1100, V_BASE = 0x1161, T_BASE = 0x11a7;
	inline constexpr uint32_t L_COUNT = 19, V_COUNT = 21, T_COUNT = 28;
	inline constexpr uint32_t N_COUNT = V_COUNT * T_COUNT, S_COUNT = L_COUNT * N_COUNT;

	static_assert( NORMALIZATION_UNICODE_VERSION == props::UNICODE_VERSION );

	// Whether the form ends with canonical composition or uses compatibility decomposition.
	//
	constexpr bool is_composed( form f ) { return f == form::nfc || f == form::nfkc; }
	constexpr bool is_compat( form f ) { return f == form::nfkc || f == form::nfkd; }

	struct scan_result {
		bool normalized;
		size_t nfd_len;
		bool decompose;
		bool reorder;
		bool shrinks;
		bool stack_order;
	};

	FORCE_INLINE inline uint64_t normalization_word( uint32_t cp ) {
		const size_t block = NORMALIZATION_STAGE1[ cp >> NORMALIZATION_SHIFT ];
		return NORMALIZATION_STAGE2[ ( block << NORMALIZATION_SHIFT ) | ( cp & NORMALIZATION_MASK ) ];
	}

	FORCE_INLINE inline constexpr uint8_t combining_class( uint64_t word ) { return uint8_t( word & CCC_MASK ); }

	FORCE_INLINE inline std::span<const uint32_t> decomposition( uint64_t word ) {
		const auto index = ( word >> DECOMPOSITION_SHIFT ) & DECOMPOSITION_MASK;
		if ( index == 0 )
			return {};
		const auto record = DECOMPOSITION_RECORDS[ index ];
		return { DECOMPOSITION_CHARS.data() + ( record >> 3 ), size_t( record & 7 ) };
	}

	FORCE_INLINE inline std::span<const uint32_t> nfkd_decomposition( uint64_t word ) {
		const auto index = ( word >> NFKD_DECOMPOSITION_SHIFT ) & NFKD_DECOMPOSITION_MASK;
		if ( index == 0 )
			return {};
		const auto record = NFKD_DECOMPOSITION_RECORDS[ index ];
		return { NFKD_DECOMPOSITION_CHARS.data() + ( record >> 5 ), size_t( record & 31 ) };
	}

	FORCE_INLINE inline constexpr bool is_hangul_syllable( uint32_t cp ) { return cp - S_BASE < S_COUNT; }

	// Canonical decomposition for NFC/NFD, full compatibility decomposition for NFKC/NFKD.
	//
	FORCE_INLINE inline std::span<const uint32_t> normalization_decomposition( uint64_t word, bool compat ) { return compat ? nfkd_decomposition( word ) : decomposition( word ); }

	template<typename F>
	FORCE_INLINE inline void for_each_decomposed( uint32_t cp, uint64_t word, bool compat, F&& emit ) {
		if ( is_hangul_syllable( cp ) ) {
			const auto index = cp - S_BASE;
			emit( L_BASE + index / N_COUNT );
			emit( V_BASE + index % N_COUNT / T_COUNT );
			if ( const auto trailing = index % T_COUNT )
				emit( T_BASE + trailing );
		} else if ( const auto mapped = normalization_decomposition( word, compat ); !mapped.empty() ) {
			for ( auto part : mapped )
				emit( part );
		} else {
			emit( cp );
		}
	}

	FORCE_INLINE inline constexpr size_t utf8_len( uint32_t cp ) { return cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4; }

	FORCE_INLINE inline size_t decomposed_utf8_len( uint32_t cp, uint64_t word, bool compat ) {
		if ( !is_hangul_syllable( cp ) && normalization_decomposition( word, compat ).empty() )
			return utf8_len( cp );
		size_t len = 0;
		for_each_decomposed( cp, word, compat, [ & ]( uint32_t part ) { len += utf8_len( part ); } );
		return len;
	}

	// Input is well-formed UTF-8, like Rust's str.
	//
	FORCE_INLINE inline std::pair<uint32_t, size_t> decode_utf8( const uint8_t* input, size_t at ) {
		const uint32_t first = input[ at ];
		if ( first < 0x80 )
			return { first, 1 };
		if ( first < 0xe0 )
			return { ( ( first & 0x1f ) << 6 ) | ( input[ at + 1 ] & 0x3f ), 2 };
		if ( first < 0xf0 ) {
			return { ( ( first & 0x0f ) << 12 ) | ( ( input[ at + 1 ] & 0x3f ) << 6 ) | ( input[ at + 2 ] & 0x3f ), 3 };
		}
		return { ( ( first & 7 ) << 18 ) | ( ( input[ at + 1 ] & 0x3f ) << 12 ) | ( ( input[ at + 2 ] & 0x3f ) << 6 ) | ( input[ at + 3 ] & 0x3f ), 4 };
	}

	FORCE_INLINE inline size_t encode_utf8( uint32_t cp, uint8_t* output ) {
		const size_t len = utf8_len( cp );
		switch ( len ) {
			case 1: output[ 0 ] = uint8_t( cp ); break;
			case 2:
				output[ 0 ] = uint8_t( 0xc0 | ( cp >> 6 ) );
				output[ 1 ] = uint8_t( 0x80 | ( cp & 0x3f ) );
				break;
			case 3:
				output[ 0 ] = uint8_t( 0xe0 | ( cp >> 12 ) );
				output[ 1 ] = uint8_t( 0x80 | ( ( cp >> 6 ) & 0x3f ) );
				output[ 2 ] = uint8_t( 0x80 | ( cp & 0x3f ) );
				break;
			case 4:
				output[ 0 ] = uint8_t( 0xf0 | ( cp >> 18 ) );
				output[ 1 ] = uint8_t( 0x80 | ( ( cp >> 12 ) & 0x3f ) );
				output[ 2 ] = uint8_t( 0x80 | ( ( cp >> 6 ) & 0x3f ) );
				output[ 3 ] = uint8_t( 0x80 | ( cp & 0x3f ) );
				break;
		}
		return len;
	}

	FORCE_INLINE inline size_t write_decomposition( uint32_t cp, uint64_t word, bool compat, uint8_t* output ) {
		size_t written = 0;
		for_each_decomposed( cp, word, compat, [ & ]( uint32_t part ) { written += encode_utf8( part, output + written ); } );
		return written;
	}

	FORCE_INLINE inline uint64_t non_ascii_mask( xstd::simd::vec<uint8_t, 64> chunk ) { return xstd::simd_sign_bits( chunk ); }
	FORCE_INLINE inline uint32_t non_ascii_mask_narrow( xstd::simd::vec<uint8_t, 16> chunk ) { return xstd::simd_sign_bits( chunk ); }

	inline size_t ascii_prefix( std::span<const uint8_t> input ) {
		if ( input.empty() || input[ 0 ] >= 0x80 )
			return 0;
		const auto* data = input.data();
		size_t at        = 0;
		if ( input.size() >= 16 ) {
			if ( auto mask = non_ascii_mask_narrow( xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, 16>>( data, 16 ) ) )
				return std::countr_zero( mask );
			at = 16;
		}
		while ( input.size() - at >= 256 ) {
			if ( auto m = non_ascii_mask( xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, 64>>( data + at, 64 ) ) )
				return at + std::countr_zero( m );
			if ( auto m = non_ascii_mask( xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, 64>>( data + at + 64, 64 ) ) )
				return at + 64 + std::countr_zero( m );
			if ( auto m = non_ascii_mask( xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, 64>>( data + at + 128, 64 ) ) )
				return at + 128 + std::countr_zero( m );
			if ( auto m = non_ascii_mask( xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, 64>>( data + at + 192, 64 ) ) )
				return at + 192 + std::countr_zero( m );
			at += 256;
		}
		while ( input.size() - at >= 64 ) {
			if ( auto mask = non_ascii_mask( xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, 64>>( data + at, 64 ) ) )
				return at + std::countr_zero( mask );
			at += 64;
		}
		while ( input.size() - at >= 16 ) {
			if ( auto mask = non_ascii_mask_narrow( xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, 16>>( data + at, 16 ) ) )
				return at + std::countr_zero( mask );
			at += 16;
		}
		while ( at < input.size() && input[ at ] < 0x80 )
			++at;
		return at;
	}

	FORCE_INLINE inline size_t ascii_suffix( std::span<const uint8_t> input ) {
		if ( input.empty() || input.back() >= 0x80 )
			return 0;
		if ( input.size() >= 64 ) {
			return std::countl_zero( non_ascii_mask( xstd::simd::unchecked_load<xstd::simd::vec<uint8_t, 64>>( input.data() + input.size() - 64, 64 ) ) );
		}
		size_t at = input.size();
		while ( at != 0 && input[ at - 1 ] < 0x80 )
			--at;
		return input.size() - at;
	}

	FORCE_INLINE inline constexpr std::optional<uint32_t> compose_hangul( uint32_t first, uint32_t second ) {
		if ( first - L_BASE < L_COUNT && second - V_BASE < V_COUNT ) {
			return S_BASE + ( first - L_BASE ) * N_COUNT + ( second - V_BASE ) * T_COUNT;
		}
		if ( first - S_BASE < S_COUNT && ( first - S_BASE ) % T_COUNT == 0 && second - ( T_BASE + 1 ) < T_COUNT - 1 ) {
			return first + second - T_BASE;
		}
		return std::nullopt;
	}

	inline std::optional<uint32_t> compose_pair( uint32_t first, uint32_t second ) {
		if ( auto composite = compose_hangul( first, second ) )
			return composite;
		const auto group = ( normalization_word( first ) >> COMPOSITION_SHIFT ) & COMPOSITION_MASK;
		if ( group == 0 )
			return std::nullopt;
		const auto* begin = COMPOSITION_PAIRS.data() + COMPOSITION_OFFSETS[ group ];
		const auto* end   = COMPOSITION_PAIRS.data() + COMPOSITION_OFFSETS[ group + 1 ];
		if ( end - begin <= 8 ) {
			for ( ; begin != end; ++begin ) {
				const auto candidate = *begin >> 21;
				if ( candidate == second )
					return uint32_t( *begin & CODEPOINT_MASK );
				if ( candidate > second )
					break;
			}
			return std::nullopt;
		}
		// Keep the iteration count dependent only on the group size, and
		// select the new base without branching on the lookup key.
		//
		size_t base = 0, size = size_t( end - begin );
		while ( size > 1 ) {
			const auto half      = size / 2;
			const auto candidate = uint32_t( begin[ base + half ] >> 21 );
			base += half & -size_t( candidate <= second );
			size -= half;
		}
		const auto packed = begin[ base ];
		if ( uint32_t( packed >> 21 ) == second )
			return uint32_t( packed & CODEPOINT_MASK );
		return std::nullopt;
	}

	inline std::pair<size_t, bool> decomposition_workspace( std::span<const uint8_t> bytes, bool compat ) {
		const auto no_bit = compat ? NFKD_NO_BIT : NFD_NO_BIT;
		size_t at = 0, required = 0;
		bool shrinks = false;
		while ( at < bytes.size() ) {
			if ( const size_t ascii = ascii_prefix( bytes.subspan( at ) ) ) {
				required += ascii;
				at += ascii;
				if ( at == bytes.size() )
					break;
			}
			const auto [ cp, width ]  = decode_utf8( bytes.data(), at );
			const auto word           = normalization_word( cp );
			const auto decomposed_len = ( word & no_bit ) ? decomposed_utf8_len( cp, word, compat ) : width;
			required += decomposed_len;
			shrinks |= decomposed_len < width;
			at += width;
		}
		return { required, shrinks };
	}

	inline scan_result scan( std::string_view input, form f ) {
		const std::span bytes{ reinterpret_cast<const uint8_t*>( input.data() ), input.size() };
		const bool composed = is_composed( f ), compat = is_compat( f );
		const auto no_bit    = compat ? NFKD_NO_BIT : NFD_NO_BIT;
		const auto order_bit = compat ? NFKD_DECOMPOSITION_ORDER_BIT : DECOMPOSITION_ORDER_BIT;
		scan_result result{ true, 0, false, false, false, true };
		size_t at = 0, segment_len = 0;
		bool starter_risky = false;
		uint8_t last_ccc   = 0;
		while ( at < bytes.size() ) {
			if ( const size_t ascii = ascii_prefix( bytes.subspan( at ) ) ) {
				if ( !composed )
					result.nfd_len += ascii;
				at += ascii;
				starter_risky = false;
				last_ccc      = 0;
				segment_len   = 1;
				if ( at == bytes.size() )
					break;
			}
			const auto [ cp, width ] = decode_utf8( bytes.data(), at );
			const auto word          = normalization_word( cp );
			const auto ccc           = combining_class( word );
			if ( ccc == 0 )
				segment_len = 1;
			else
				result.stack_order &= ++segment_len <= ORDER_STACK;
			if ( !composed ) {
				const auto decomposed_len = ( word & no_bit ) ? decomposed_utf8_len( cp, word, compat ) : width;
				result.nfd_len += decomposed_len;
				result.shrinks |= decomposed_len < width;
			}
			if ( ccc != 0 && last_ccc > ccc ) {
				result.normalized = false;
				result.reorder    = true;
			}
			if ( !composed ) {
				const bool decomposes = ( word & no_bit ) != 0;
				result.decompose |= decomposes;
				result.reorder |= decomposes && ( word & order_bit );
				result.normalized &= !decomposes;
			} else {
				const bool excluded = ( word & ( compat ? NFKC_NO_BIT : NFC_NO_BIT ) ) != 0;
				const bool maybe    = ( word & ( compat ? NFKC_MAYBE_BIT : NFC_MAYBE_BIT ) ) != 0;
				result.normalized &= !excluded && !maybe;
				result.decompose |= excluded;
				result.reorder |= excluded && ( word & order_bit );
				if ( maybe && starter_risky ) {
					result.decompose = true;
					result.reorder   = true;
				}
				if ( ccc == 0 )
					starter_risky = !normalization_decomposition( word, compat ).empty();
			}
			last_ccc = ccc;
			at += width;
		}
		if ( composed ) {
			if ( result.decompose )
				std::tie( result.nfd_len, result.shrinks ) = decomposition_workspace( bytes, compat );
			else
				result.nfd_len = bytes.size();
		}
		return result;
	}

	inline size_t shrink_decompositions( std::span<uint8_t> input, bool compat ) {
		auto* bytes               = input.data();
		const size_t original_len = input.size();
		size_t read = 0, write = 0;
		while ( read < original_len ) {
			if ( const size_t ascii = ascii_prefix( { bytes + read, original_len - read } ) ) {
				if ( read != write )
					std::memmove( bytes + write, bytes + read, ascii );
				read += ascii;
				write += ascii;
				continue;
			}
			const auto [ cp, width ]  = decode_utf8( bytes, read );
			const auto word           = normalization_word( cp );
			const auto decomposed_len = decomposed_utf8_len( cp, word, compat );
			if ( decomposed_len < width ) {
				write += write_decomposition( cp, word, compat, bytes + write );
			} else {
				if ( read != write )
					std::memmove( bytes + write, bytes + read, width );
				write += width;
			}
			read += width;
		}
		return write;
	}

	FORCE_INLINE inline constexpr size_t previous_char_start( std::span<const uint8_t> bytes ) {
		size_t start = bytes.size() - 1;
		while ( ( bytes[ start ] & 0xc0 ) == 0x80 )
			--start;
		return start;
	}

	inline void expand_decompositions( std::string& input, size_t source_len, size_t required, bool compat ) {
		size_t read = source_len, write = required;
		// std::string requires writable bytes to be within size(), not just capacity().
		//
		input.resize( required );
		auto* output = reinterpret_cast<uint8_t*>( input.data() );
		while ( read != 0 ) {
			if ( const size_t ascii = ascii_suffix( { output, read } ) ) {
				read -= ascii;
				write -= ascii;
				std::memmove( output + write, output + read, ascii );
				continue;
			}
			const size_t start       = previous_char_start( { output, read } );
			const auto [ cp, width ] = decode_utf8( output, start );
			const auto word          = normalization_word( cp );
			write -= decomposed_utf8_len( cp, word, compat );
			// Every remaining mapping is non-shrinking, so unprocessed input stays intact.
			if ( is_hangul_syllable( cp ) || !normalization_decomposition( word, compat ).empty() ) {
				write_decomposition( cp, word, compat, output + write );
			} else {
				std::memmove( output + write, output + start, width );
			}
			read = start;
		}
	}

	inline void decompose_in_place( std::string& input, size_t required, bool shrinks, bool compat ) {
		size_t source_len = input.size();
		if ( shrinks )
			source_len = shrink_decompositions( { reinterpret_cast<uint8_t*>( input.data() ), source_len }, compat );
		expand_decompositions( input, source_len, required, compat );
	}

	inline void canonical_order( std::span<uint8_t> bytes ) {
		size_t at = 0, marks_start = 0;
		uint8_t previous_ccc = 0;
		while ( at < bytes.size() ) {
			if ( const size_t ascii = ascii_prefix( bytes.subspan( at ) ) ) {
				at += ascii;
				marks_start  = at;
				previous_ccc = 0;
				continue;
			}
			const auto [ cp, width ] = decode_utf8( bytes.data(), at );
			const auto ccc           = combining_class( normalization_word( cp ) );
			const auto next          = at + width;
			if ( ccc == 0 ) {
				marks_start  = next;
				previous_ccc = 0;
			} else if ( ccc < previous_ccc ) {
				size_t insert = marks_start;
				while ( insert < at ) {
					const auto [ prior, prior_width ] = decode_utf8( bytes.data(), insert );
					if ( combining_class( normalization_word( prior ) ) > ccc )
						break;
					insert += prior_width;
				}
				// For byte rotations Rust stages the shorter side and moves
				// the other with memmove. The new mark is at most four bytes.
				//
				auto* first       = bytes.data() + insert;
				auto* middle      = bytes.data() + at;
				const size_t left = at - insert;
				uint8_t saved[ 4 ];
				if ( left <= width ) {
					std::memcpy( saved, first, left );
					std::memmove( first, middle, width );
					std::memcpy( first + width, saved, left );
				} else {
					std::memcpy( saved, middle, width );
					std::memmove( first + width, first, left );
					std::memcpy( first, saved, width );
				}
			} else {
				previous_ccc = ccc;
			}
			at = next;
		}
	}

	struct composition {
		size_t write = 0;
		std::optional<std::tuple<size_t, size_t, uint32_t>> starter;
		uint8_t last_ccc = 0;
	};

	FORCE_INLINE inline void emit_ascii( uint8_t* bytes, size_t source, size_t len, composition& state ) {
		std::memmove( bytes + state.write, bytes + source, len );
		state.write += len;
		state.starter.emplace( state.write - 1, 1, bytes[ state.write - 1 ] );
		state.last_ccc = 0;
	}

	inline void emit_composed( uint8_t* bytes, uint32_t cp, uint8_t ccc, std::optional<std::pair<size_t, size_t>> source, composition& state ) {
		if ( state.starter && ( state.last_ccc == 0 || state.last_ccc < ccc ) ) {
			const auto [ starter_at, starter_width, starter_cp ] = *state.starter;
			if ( const auto composite = compose_pair( starter_cp, cp ) ) {
				const auto composite_width = utf8_len( *composite );
				const auto tail_start      = starter_at + starter_width;
				if ( composite_width != starter_width ) {
					const auto new_tail = starter_at + composite_width;
					std::memmove( bytes + new_tail, bytes + tail_start, state.write - tail_start );
					state.write = state.write - starter_width + composite_width;
				}
				encode_utf8( *composite, bytes + starter_at );
				state.starter.emplace( starter_at, composite_width, *composite );
				return;
			}
		}
		size_t width;
		if ( source ) {
			width = source->second;
			std::memmove( bytes + state.write, bytes + source->first, width );
		} else {
			width = encode_utf8( cp, bytes + state.write );
		}
		if ( ccc == 0 )
			state.starter.emplace( state.write, width, cp );
		state.write += width;
		state.last_ccc = ccc;
	}

	inline void compose_in_place( std::string& input ) {
		auto* bytes            = reinterpret_cast<uint8_t*>( input.data() );
		const size_t input_len = input.size();
		size_t read            = 0;
		composition state;
		while ( read < input_len ) {
			if ( const size_t ascii = ascii_prefix( { bytes + read, input_len - read } ) ) {
				emit_ascii( bytes, read, ascii, state );
				read += ascii;
				continue;
			}
			const auto [ cp, width ] = decode_utf8( bytes, read );
			const auto ccc           = combining_class( normalization_word( cp ) );
			emit_composed( bytes, cp, ccc, std::pair{ read, width }, state );
			read += width;
		}
		input.resize( state.write );
	}

	inline void order_and_compose_in_place( std::string& input ) {
		auto* bytes            = reinterpret_cast<uint8_t*>( input.data() );
		const size_t input_len = input.size();
		size_t read            = 0;
		composition state;
		uint32_t codepoints[ ORDER_STACK ];
		uint8_t classes[ ORDER_STACK ];
		while ( read < input_len ) {
			if ( const size_t ascii = ascii_prefix( { bytes + read, input_len - read } ) ) {
				emit_ascii( bytes, read, ascii, state );
				read += ascii;
				continue;
			}
			size_t count = 0;
			while ( read < input_len && bytes[ read ] >= 0x80 ) {
				const auto [ cp, width ] = decode_utf8( bytes, read );
				const auto ccc           = combining_class( normalization_word( cp ) );
				if ( count != 0 && ccc == 0 )
					break;
				codepoints[ count ] = cp;
				classes[ count ]    = ccc;
				++count;
				read += width;
			}
			const size_t marks = classes[ 0 ] == 0;
			for ( size_t current = marks + 1; current < count; ++current ) {
				const auto cp  = codepoints[ current ];
				const auto ccc = classes[ current ];
				size_t insert  = current;
				while ( insert > marks && classes[ insert - 1 ] > ccc ) {
					codepoints[ insert ] = codepoints[ insert - 1 ];
					classes[ insert ]    = classes[ insert - 1 ];
					--insert;
				}
				codepoints[ insert ] = cp;
				classes[ insert ]    = ccc;
			}
			for ( size_t index = 0; index < count; ++index ) {
				emit_composed( bytes, codepoints[ index ], classes[ index ], std::nullopt, state );
			}
		}
		input.resize( state.write );
	}

	inline void normalize_scanned( std::string& input, form f, scan_result result ) {
		if ( is_composed( f ) && !result.decompose && result.reorder && result.stack_order ) {
			order_and_compose_in_place( input );
			return;
		}
		if ( result.decompose )
			decompose_in_place( input, result.nfd_len, result.shrinks, is_compat( f ) );
		if ( result.reorder )
			canonical_order( { reinterpret_cast<uint8_t*>( input.data() ), input.size() } );
		if ( is_composed( f ) )
			compose_in_place( input );
	}

	inline std::optional<normalization_error> make_normalized( std::string& input, form f ) {
		const auto result = scan( input, f );
		if ( result.normalized )
			return std::nullopt;
		if ( result.nfd_len > input.capacity() )
			return normalization_error{ result.nfd_len };
		normalize_scanned( input, f, result );
		return std::nullopt;
	}

	inline std::string to_normalized( std::string_view input, form f ) {
		const auto result = scan( input, f );
		if ( result.normalized )
			return std::string( input );
		std::string output;
		output.reserve( std::max( input.size(), result.nfd_len ) );
		output.append( input );
		normalize_scanned( output, f, result );
		return output;
	}

	inline std::string into_normalized( std::string&& input, form f ) {
		std::string output = std::move( input );
		const auto result  = scan( output, f );
		if ( !result.normalized ) {
			if ( result.nfd_len > output.capacity() )
				output.reserve( result.nfd_len );
			normalize_scanned( output, f, result );
		}
		return output;
	}

	template<uint64_t NoOrMaybe, typename R>
	inline bool quick_check_codepoints( R&& codepoints ) {
		uint8_t last_ccc = 0;
		for ( uint32_t cp : codepoints ) {
			if ( cp > 0x10ffff ) {
				last_ccc = 0;
				continue;
			}
			const auto word = normalization_word( cp );
			const auto ccc  = combining_class( word );
			if ( ( ccc != 0 && last_ccc > ccc ) || ( word & NoOrMaybe ) )
				return false;
			last_ccc = ccc;
		}
		return true;
	}
}

namespace xstd {
	// Normalizes well-formed UTF-8 within its existing capacity, without allocating.
	// On failure the string is unchanged; reserve the reported capacity and retry.
	//
	inline std::optional<normalization_error> unicode_normalize_in_place( std::string& input, normalization_form form ) { return impl::utf::normalize::make_normalized( input, form ); }

	// Copies well-formed UTF-8 once and returns the selected normalization form.
	//
	inline std::string unicode_normalize( std::string_view input, normalization_form form ) { return impl::utf::normalize::to_normalized( input, form ); }

	// Normalizes owned UTF-8, growing its allocation only when required.
	//
	inline std::string unicode_normalize( std::string&& input, normalization_form form ) { return impl::utf::normalize::into_normalized( std::move( input ), form ); }

	inline std::string unicode_normalize( const char* input, normalization_form form ) { return unicode_normalize( std::string_view( input ), form ); }

	// Quick-check for well-formed UTF-8: true guarantees NFC is a no-op;
	// false includes NFC_QC=Maybe and misordered combining marks.
	//
	inline bool is_nfc( std::string_view text ) { return impl::utf::normalize::scan( text, normalization_form::nfc ).normalized; }

	// NFC quick-check over raw codepoints. Surrogates and out-of-range values are inert.
	//
	template<typename R>
	inline bool is_nfc_codepoints( R&& codepoints ) {
		using namespace impl::utf::normalize;
		return quick_check_codepoints<NFC_NO_BIT | NFC_MAYBE_BIT>( std::forward<R>( codepoints ) );
	}

	// Quick-check for well-formed UTF-8: true guarantees NFKC is a no-op;
	// false includes NFKC_QC=Maybe and misordered combining marks.
	//
	inline bool is_nfkc( std::string_view text ) { return impl::utf::normalize::scan( text, normalization_form::nfkc ).normalized; }

	// NFKC quick-check over raw codepoints. Surrogates and out-of-range values are inert.
	//
	template<typename R>
	inline bool is_nfkc_codepoints( R&& codepoints ) {
		using namespace impl::utf::normalize;
		return quick_check_codepoints<NFKC_NO_BIT | NFKC_MAYBE_BIT>( std::forward<R>( codepoints ) );
	}

	// Canonical Combining Class; zero for starters, unassigned and out-of-range codepoints.
	//
	inline uint8_t canonical_combining_class( uint32_t cp ) {
		using namespace impl::utf::normalize;
		return cp > 0x10ffff ? 0 : combining_class( normalization_word( cp ) );
	}
}
