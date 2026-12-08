#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <concepts>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include "utf.hpp"

namespace xstd::impl::utf::valid {
	// Sixteen bytes at a time are checked with the lookup algorithm of Keiser
	// and Lemire. All-ASCII blocks skip the tables; the DFA finishes the tail
	// and locates the exact error in a failed block.
	inline constexpr size_t BLOCK = 16;
	using block                   = xstd::simd::vec<uint8_t, BLOCK>;

	inline constexpr uint64_t HIGH_BITS     = 0x8080808080808080ull;
	inline constexpr uint8_t TOO_SHORT      = 1 << 0;
	inline constexpr uint8_t TOO_LONG       = 1 << 1;
	inline constexpr uint8_t OVERLONG_3     = 1 << 2;
	inline constexpr uint8_t TOO_LARGE      = 1 << 3;
	inline constexpr uint8_t SURROGATE      = 1 << 4;
	inline constexpr uint8_t OVERLONG_2     = 1 << 5;
	inline constexpr uint8_t TOO_LARGE_1000 = 1 << 6;
	inline constexpr uint8_t OVERLONG_4     = 1 << 6;
	inline constexpr uint8_t TWO_CONTS      = 1 << 7;
	inline constexpr uint8_t CARRY          = TOO_SHORT | TOO_LONG | TWO_CONTS;

	// Flags by the high nibble of the preceding byte.
	//
	inline constexpr block BYTE_1_HIGH = xstd::simd::unchecked_load<block>( std::array<uint8_t, BLOCK>{
		TOO_LONG,
		TOO_LONG,
		TOO_LONG,
		TOO_LONG,
		TOO_LONG,
		TOO_LONG,
		TOO_LONG,
		TOO_LONG,
		TWO_CONTS,
		TWO_CONTS,
		TWO_CONTS,
		TWO_CONTS,
		TOO_SHORT | OVERLONG_2,
		TOO_SHORT,
		TOO_SHORT | OVERLONG_3 | SURROGATE,
		TOO_SHORT | TOO_LARGE | TOO_LARGE_1000 | OVERLONG_4,
	} );

	// Flags by the low nibble of the preceding byte.
	//
	inline constexpr block BYTE_1_LOW = xstd::simd::unchecked_load<block>( std::array<uint8_t, BLOCK>{
		CARRY | OVERLONG_3 | OVERLONG_2 | OVERLONG_4,
		CARRY | OVERLONG_2,
		CARRY,
		CARRY,
		CARRY | TOO_LARGE,
		CARRY | TOO_LARGE | TOO_LARGE_1000,
		CARRY | TOO_LARGE | TOO_LARGE_1000,
		CARRY | TOO_LARGE | TOO_LARGE_1000,
		CARRY | TOO_LARGE | TOO_LARGE_1000,
		CARRY | TOO_LARGE | TOO_LARGE_1000,
		CARRY | TOO_LARGE | TOO_LARGE_1000,
		CARRY | TOO_LARGE | TOO_LARGE_1000,
		CARRY | TOO_LARGE | TOO_LARGE_1000,
		CARRY | TOO_LARGE | TOO_LARGE_1000 | SURROGATE,
		CARRY | TOO_LARGE | TOO_LARGE_1000,
		CARRY | TOO_LARGE | TOO_LARGE_1000,
	} );

	// Flags by the high nibble of the current byte.
	//
	inline constexpr block BYTE_2_HIGH = xstd::simd::unchecked_load<block>( std::array<uint8_t, BLOCK>{
		TOO_SHORT,
		TOO_SHORT,
		TOO_SHORT,
		TOO_SHORT,
		TOO_SHORT,
		TOO_SHORT,
		TOO_SHORT,
		TOO_SHORT,
		TOO_LONG | OVERLONG_2 | TWO_CONTS | OVERLONG_3 | TOO_LARGE_1000 | OVERLONG_4,
		TOO_LONG | OVERLONG_2 | TWO_CONTS | OVERLONG_3 | TOO_LARGE,
		TOO_LONG | OVERLONG_2 | TWO_CONTS | SURROGATE | TOO_LARGE,
		TOO_LONG | OVERLONG_2 | TWO_CONTS | SURROGATE | TOO_LARGE,
		TOO_SHORT,
		TOO_SHORT,
		TOO_SHORT,
		TOO_SHORT,
	} );

	// Saturating subtraction flags leads in the last three lanes whose
	// characters cannot fit in the block.
	//
	inline constexpr block CUT = xstd::simd::unchecked_load<block>( std::array<uint8_t, BLOCK>{
		0xff,
		0xff,
		0xff,
		0xff,
		0xff,
		0xff,
		0xff,
		0xff,
		0xff,
		0xff,
		0xff,
		0xff,
		0xff,
		0xef,
		0xdf,
		0xbf,
	} );

	inline constexpr uint64_t UTF8_ACCEPT = 0;
	inline constexpr uint64_t UTF8_REJECT = 6;

	// One row per byte: the six bits at a state's offset contain the offset
	// of the next state. There are seven mid-character states besides accept
	// and reject, with continuation ranges from RFC 3629.
	//
	inline constexpr auto UTF8_DFA = [] {
		constexpr uint64_t ACCEPT = UTF8_ACCEPT / 6, REJECT = UTF8_REJECT / 6;
		constexpr uint64_t ONE = 2, TWO = 3, E0 = 4, ED = 5, F0 = 6, THREE = 7, F4 = 8;
		std::array<uint64_t, 256> table{};
		for ( size_t b = 0; b != table.size(); ++b ) {
			const bool any = 0x80 <= b && b <= 0xbf;
			uint64_t row   = 0;
			for ( uint64_t state = 0; state != 9; ++state ) {
				uint64_t next = REJECT;
				switch ( state ) {
					case ACCEPT:
						if ( b <= 0x7f )
							next = ACCEPT;
						else if ( 0xc2 <= b && b <= 0xdf )
							next = ONE;
						else if ( b == 0xe0 )
							next = E0;
						else if ( b == 0xed )
							next = ED;
						else if ( 0xe1 <= b && b <= 0xef )
							next = TWO;
						else if ( b == 0xf0 )
							next = F0;
						else if ( 0xf1 <= b && b <= 0xf3 )
							next = THREE;
						else if ( b == 0xf4 )
							next = F4;
						break;
					case ONE:
						if ( any )
							next = ACCEPT;
						break;
					case TWO:
						if ( any )
							next = ONE;
						break;
					case E0:
						if ( 0xa0 <= b && b <= 0xbf )
							next = ONE;
						break;
					case ED:
						if ( 0x80 <= b && b <= 0x9f )
							next = ONE;
						break;
					case F0:
						if ( 0x90 <= b && b <= 0xbf )
							next = TWO;
						break;
					case THREE:
						if ( any )
							next = TWO;
						break;
					case F4:
						if ( 0x80 <= b && b <= 0x8f )
							next = TWO;
						break;
				}
				row |= ( next * 6 ) << ( state * 6 );
			}
			table[ b ] = row;
		}
		return table;
	}();

	// The valid length and the next maximal subpart (one to three bytes),
	// or zero at the end or at a cut-off character.
	//
	struct run {
		size_t valid;
		size_t malformed;
	};

	FORCE_INLINE inline std::span<const uint8_t> as_bytes( std::string_view text ) { return { reinterpret_cast<const uint8_t*>( text.data() ), text.size() }; }
	FORCE_INLINE inline std::string_view as_text( std::span<const uint8_t> bytes ) { return { reinterpret_cast<const char*>( bytes.data() ), bytes.size() }; }

	// The bytes up to the first C0 control or DEL.
	//
	PURE_FN inline std::span<const uint8_t> until_control( std::span<const uint8_t> bytes ) {
		size_t i = 0;
		while ( i != bytes.size() && bytes[ i ] >= 0x20 && bytes[ i ] != 0x7f )
			++i;
		return bytes.first( i );
	}

	// Classifies control lanes and the special cases involving each byte
	// and its predecessor. The preceding block supplies lanes across the
	// boundary.
	//
	FORCE_INLINE inline block controls( block input ) { return xstd::simd_bit_cast<uint8_t>( ( ( input < uint8_t( 0x20 ) ) | ( input == uint8_t( 0x7f ) ) ) ); }
	FORCE_INLINE inline block special_cases( block input, block prev ) {
		auto prev1 = xstd::simd_shuffle( prev, input, std::integer_sequence<int, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30>{} );
		return xstd::simd_lookup_bytes( BYTE_1_HIGH, prev1 >> 4 ) & xstd::simd_lookup_bytes( BYTE_1_LOW, prev1 & uint8_t( 0x0f ) ) & xstd::simd_lookup_bytes( BYTE_2_HIGH, input >> 4 );
	}
	FORCE_INLINE inline block saturating_sub( block a, block b ) {
#if ARM64_TARGET
		return xstd::simd_from_native<block>( vqsubq_u8( xstd::simd_to_native<uint8x16_t>( a ), xstd::simd_to_native<uint8x16_t>( b ) ) );
#elif AMD64_TARGET
		return xstd::simd_from_native<block>( _mm_subs_epu8( xstd::simd_to_native<__m128i>( a ), xstd::simd_to_native<__m128i>( b ) ) );
#else
		return xstd::simd::select( a > b, a - b, block{} );
#endif
	}

	// TWO_CONTS where the current byte must be the third or fourth byte of
	// a three- or four-byte character.
	FORCE_INLINE inline block continuations( block input, block prev ) {
		auto prev2  = xstd::simd_shuffle( prev, input, std::integer_sequence<int, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29>{} );
		auto prev3  = xstd::simd_shuffle( prev, input, std::integer_sequence<int, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28>{} );
		auto third  = saturating_sub( prev2, block{ static_cast<typename block::value_type>( 0xe0 - 0x80 ) } );
		auto fourth = saturating_sub( prev3, block{ static_cast<typename block::value_type>( 0xf0 - 0x80 ) } );
		return ( third | fourth ) & TWO_CONTS;
	}

#if ARM64_TARGET
	FORCE_INLINE inline uint8_t max_byte( block input ) { return vmaxvq_u8( xstd::simd_to_native<uint8x16_t>( input ) ); }
#endif

	FORCE_INLINE inline bool is_zero( block input ) {
#if ARM64_TARGET
		return max_byte( input ) == 0;
#else
		return xstd::simd_zero_bits( input );
#endif
	}

	// Updates the cut lanes only for a valid non-ASCII group. For ASCII,
	// keep the incoming cut vector unchanged on the loop backedge.
	//
	template<size_t N>
	FORCE_INLINE inline bool check( const std::array<block, N>& input, block prev, block& cut ) {
		const auto any = [ & ]<size_t... I>( std::index_sequence<I...> ) { return ( input[ I ] | ... ); }( std::make_index_sequence<N>{} );
#if ARM64_TARGET
		const bool ascii = max_byte( any ) < 0x80;
#else
		const bool ascii = xstd::simd::reduce_max( any ) < 0x80;
#endif
		if ( ascii )
			return is_zero( cut );
		block error{};
		for ( block b : input ) {
			error |= special_cases( b, prev ) ^ continuations( b, prev );
			prev = b;
		}
		if ( !is_zero( error ) )
			return false;
		cut = saturating_sub( prev, CUT );
		return true;
	}

	// The scalar reference path skips ASCII eight bytes at a time and uses
	// the DFA for non-ASCII. Retry a rejecting byte unless it was the lead.
	//
	PURE_FN inline run walk( std::span<const uint8_t> bytes ) {
		size_t i = 0;
		while ( i < bytes.size() ) {
			if ( bytes.size() - i >= 8 ) {
				const size_t ascii = std::countr_zero( load_misaligned<uint64_t>( bytes.data() + i ) & HIGH_BITS ) / 8;
				i += ascii;
				if ( ascii == 8 )
					continue;
			} else if ( bytes[ i ] < 0x80 ) {
				++i;
				continue;
			}
			const size_t start = i;
			uint64_t state     = UTF8_ACCEPT;
			for ( ;; ) {
				if ( i == bytes.size() )
					return { start, 0 };
				state = UTF8_DFA[ bytes[ i++ ] ] >> ( state & 63 );
				if ( ( state & 63 ) == UTF8_ACCEPT )
					break;
				if ( ( state & 63 ) == UTF8_REJECT )
					return { start, std::max<size_t>( i - 1 - start, 1 ) };
			}
		}
		return { bytes.size(), 0 };
	}

	// Four blocks at a time while they hold well-formed text, then one at a
	// time to find the block that stops the run. Kept out of line so the
	// vector register saves aren't paid for until past the head.
	//
	template<bool Text>
	NO_INLINE inline run blocks( std::span<const uint8_t> bytes, size_t at ) {
		block prev{}, cut{};
		if constexpr ( !Text ) {
			// While the input is entirely ASCII, no previous lead or pending continuation can affect the next block.
			while ( bytes.size() - at >= 4 * BLOCK ) {
				const auto* p = bytes.data() + at;
				const auto a  = xstd::simd::unchecked_load<block>( p, BLOCK );
				const auto b  = xstd::simd::unchecked_load<block>( p + BLOCK, BLOCK );
				const auto c  = xstd::simd::unchecked_load<block>( p + 2 * BLOCK, BLOCK );
				const auto d  = xstd::simd::unchecked_load<block>( p + 3 * BLOCK, BLOCK );
				if ( xstd::simd::reduce_max( ( a | b ) | ( c | d ) ) >= 0x80 )
					break;
				prev = d;
				at += 4 * BLOCK;
			}
		}
		while ( bytes.size() - at >= 4 * BLOCK ) {
			const uint8_t* p = bytes.data() + at;
			const std::array input{ xstd::simd::unchecked_load<block>( p, block::size() ), xstd::simd::unchecked_load<block>( p + BLOCK, block::size() ), xstd::simd::unchecked_load<block>( p + 2 * BLOCK, block::size() ),
									xstd::simd::unchecked_load<block>( p + 3 * BLOCK, block::size() ) };
			if constexpr ( Text ) {
				if ( !is_zero( controls( input[ 0 ] ) | controls( input[ 1 ] ) | controls( input[ 2 ] ) | controls( input[ 3 ] ) ) )
					break;
			}
			if ( !check( input, prev, cut ) )
				break;
			prev = input[ 3 ];
			at += 4 * BLOCK;
		}
		size_t end = bytes.size();
		while ( bytes.size() - at >= BLOCK ) {
			block input = xstd::simd::unchecked_load<block>( bytes.data() + at, block::size() );
			if constexpr ( Text ) {
				if ( auto mask = xstd::simd_sign_bits( controls( input ) ) ) {
					end = at + lsb( mask );
					break;
				}
			}
			if ( !check( std::array{ input }, prev, cut ) )
				break;
			prev = input;
			at += BLOCK;
		}
		// A character straddling `at` starts at the last lead of the three
		// bytes before it; without one, `at` is a character boundary.
		//
		size_t start = at;
		for ( size_t i = at, lo = at > 3 ? at - 3 : 0; i != lo; ) {
			if ( bytes[ --i ] >= 0xc0 ) {
				start = i;
				break;
			}
		}
		auto rest = bytes.subspan( start, end - start );
		if constexpr ( Text )
			rest = until_control( rest );
		auto result = walk( rest );
		result.valid += start;
		return result;
	}

	template<bool Text>
	FORCE_INLINE inline run prefix( std::span<const uint8_t> bytes ) {
		if ( bytes.size() < BLOCK )
			return walk( Text ? until_control( bytes ) : bytes );
		if constexpr ( Text ) {
			return blocks<true>( bytes, 0 );
		} else {
			for ( size_t i = 0; i != BLOCK; i += 8 ) {
				const uint64_t high = load_misaligned<uint64_t>( bytes.data() + i ) & HIGH_BITS;
				if ( high != 0 ) {
					const size_t at         = i + lsb( high ) / 8;
					const bool invalid_lead = bytes[ at ] < 0xc2 || bytes[ at ] > 0xf4;
					const bool bad_next     = at + 1 != bytes.size() && ( bytes[ at + 1 ] & 0xc0 ) != 0x80;
					if ( invalid_lead | bad_next )
						return { at, 1 };
					return blocks<false>( bytes, at );
				}
			}
			return blocks<false>( bytes, BLOCK );
		}
	}

	// The well-formed prefix and the length of the next malformed sequence's
	// maximal subpart; zero if the input ends there or mid-character.
	//
	[[nodiscard]] PURE_FN inline std::pair<std::string_view, size_t> valid_run( std::span<const uint8_t> bytes ) {
		auto result = prefix<false>( bytes );
		return { as_text( bytes.first( result.valid ) ), result.malformed };
	}

	// The longest RFC 3629 UTF-8 prefix, excluding any cut-off character.
	//
	[[nodiscard]] PURE_FN inline std::string_view valid_prefix( std::span<const uint8_t> bytes ) { return valid_run( bytes ).first; }

	// The printable prefix up to the first C0 control or DEL. UTF-8 encoded
	// C1 controls (C2 80 through C2 9F) are text here.
	//
	[[nodiscard]] PURE_FN inline std::string_view valid_text_prefix( std::span<const uint8_t> bytes ) { return as_text( bytes.first( prefix<true>( bytes ).valid ) ); }

	// A completed scalar, a partial character, or a rejected byte. A byte
	// that rejects a partial character must be pushed again.
	//
	struct utf8_step {
		enum class kind_t : uint8_t { character, pending, reject };
		kind_t kind;
		uint32_t value = 0;

		constexpr bool operator==( const utf8_step& ) const = default;
	};

	struct partial {
		uint8_t remaining;
		uint8_t lo, hi;
		uint32_t code;

		constexpr bool operator==( const partial& ) const = default;
	};

	// Decodes RFC 3629 UTF-8 a byte at a time, retaining a cut-off character
	// between reads and rejecting malformed maximal subparts.
	//
	class utf8_decoder {
		std::optional<partial> partial_;

	   public:
		[[nodiscard]] constexpr bool is_pending() const { return partial_.has_value(); }

		// Discards a pending character, returning whether it needs replacement.
		//
		constexpr bool abandon() {
			const bool pending = is_pending();
			partial_.reset();
			return pending;
		}

		// After a rejection while pending, retry the same byte as a lead.
		//
		constexpr utf8_step push( uint8_t byte ) {
			using enum utf8_step::kind_t;
			if ( !partial_ ) {
				if ( byte <= 0x7f )
					return { character, byte };
				if ( 0xc2 <= byte && byte <= 0xdf )
					partial_ = partial{ 1, 0x80, 0xbf, uint32_t( byte & 0x1f ) };
				else if ( byte == 0xe0 )
					partial_ = partial{ 2, 0xa0, 0xbf, uint32_t( byte & 0x0f ) };
				else if ( byte == 0xed )
					partial_ = partial{ 2, 0x80, 0x9f, uint32_t( byte & 0x0f ) };
				else if ( 0xe1 <= byte && byte <= 0xef )
					partial_ = partial{ 2, 0x80, 0xbf, uint32_t( byte & 0x0f ) };
				else if ( byte == 0xf0 )
					partial_ = partial{ 3, 0x90, 0xbf, uint32_t( byte & 0x07 ) };
				else if ( byte == 0xf4 )
					partial_ = partial{ 3, 0x80, 0x8f, uint32_t( byte & 0x07 ) };
				else if ( 0xf1 <= byte && byte <= 0xf3 )
					partial_ = partial{ 3, 0x80, 0xbf, uint32_t( byte & 0x07 ) };
				else
					return { reject };
				return { pending };
			}
			auto part = *partial_;
			if ( byte < part.lo || byte > part.hi ) {
				partial_.reset();
				return { reject };
			}
			const uint32_t code = ( part.code << 6 ) | ( byte & 0x3f );
			if ( part.remaining > 1 ) {
				partial_ = partial{ uint8_t( part.remaining - 1 ), 0x80, 0xbf, code };
				return { pending };
			}
			partial_.reset();
			return { character, code };
		}

		constexpr bool operator==( const utf8_decoder& ) const = default;
	};
}

namespace xstd::impl::utf::decode {
	// U+FFFD, inserted for each malformed maximal subpart.
	//
	inline constexpr std::string_view REPLACEMENT_CHARACTER = "\xef\xbf\xbd";

	// Holds one to three bytes of a cut-off character for the next chunk.
	// The byte count may reach four when a completed piece is returned.
	//
	struct incomplete {
		std::array<uint8_t, 4> buffer{};
		uint8_t buffer_len = 0;

		using completion = std::pair<std::variant<std::string_view, std::span<const uint8_t>>, std::span<const uint8_t>>;

		// The input to the span constructor must be at most four bytes.
		//
		constexpr incomplete() = default;
		constexpr explicit incomplete( std::span<const uint8_t> bytes ) : buffer_len( uint8_t( bytes.size() ) ) { std::copy( bytes.begin(), bytes.end(), buffer.begin() ); }
		[[nodiscard]] static constexpr incomplete empty() { return {}; }
		[[nodiscard]] constexpr bool is_empty() const { return buffer_len == 0; }

		// Attempts completion using the start of input. An empty optional
		// means more input is needed. Otherwise the piece is either text or
		// one malformed subpart, and the second field is the unconsumed input.
		// The piece borrows this object's storage until the next mutation.
		//
		std::optional<completion> try_complete( std::span<const uint8_t> input );

		[[nodiscard]] constexpr std::span<const uint8_t> bytes() const { return std::span{ buffer }.first( buffer_len ); }
		constexpr std::span<const uint8_t> take_buffer() {
			auto held  = bytes();
			buffer_len = 0;
			return held;
		}

		// Appends what fits; returns bytes consumed and, if complete, whether
		// the buffered piece is valid text.
		//
		std::pair<size_t, std::optional<bool>> try_complete_offsets( std::span<const uint8_t> input );
	};

	// Why decode stopped. Invalid carries zero-copy slices of the malformed
	// maximal subpart and remaining input. Incomplete owns the cut-off suffix.
	//
	struct decode_error {
		enum class kind_t : uint8_t { invalid, incomplete };
		kind_t kind;
		std::string_view valid_prefix;
		std::span<const uint8_t> invalid_sequence{};
		std::span<const uint8_t> remaining_input{};
		incomplete incomplete_suffix{};
	};

	using decode_result = std::variant<std::string_view, decode_error>;

	// Splits a buffer at the first malformed or cut-off sequence, zero-copy.
	//
	[[nodiscard]] inline decode_result decode( std::span<const uint8_t> input ) {
		auto [ text, malformed ] = valid::valid_run( input );
		auto rest                = input.subspan( text.size() );
		if ( rest.empty() )
			return text;
		if ( malformed == 0 )
			return decode_error{ decode_error::kind_t::incomplete, text, {}, {}, incomplete{ rest } };
		return decode_error{ decode_error::kind_t::invalid, text, rest.first( malformed ), rest.subspan( malformed ) };
	}

	inline std::pair<size_t, std::optional<bool>> incomplete::try_complete_offsets( std::span<const uint8_t> input ) {
		const size_t held   = buffer_len;
		const size_t copied = std::min( buffer.size() - held, input.size() );
		std::copy_n( input.begin(), copied, buffer.begin() + held );
		auto spliced = std::span{ buffer }.first( held + copied );
		auto result  = decode( spliced );
		size_t len;
		std::optional<bool> valid = true;
		if ( const auto* error = std::get_if<decode_error>( &result ) ) {
			if ( !error->valid_prefix.empty() ) {
				len = error->valid_prefix.size();
			} else if ( error->kind == decode_error::kind_t::invalid ) {
				len   = error->invalid_sequence.size();
				valid = false;
			} else {
				len = spliced.size();
				valid.reset();
			}
		} else {
			len = std::get<std::string_view>( result ).size();
		}
		buffer_len = uint8_t( len );
		// Hand-built held bytes need not have been one incomplete character.
		//
		return { len > held ? len - held : 0, valid };
	}

	inline std::optional<incomplete::completion> incomplete::try_complete( std::span<const uint8_t> input ) {
		auto [ consumed, valid ] = try_complete_offsets( input );
		if ( !valid )
			return std::nullopt;
		auto piece = take_buffer();
		if ( *valid )
			return completion{ valid::as_text( piece ), input.subspan( consumed ) };
		return completion{ piece, input.subspan( consumed ) };
	}

	// Decodes chunks cut anywhere and passes text to a callback in views
	// of the input. Destruction replaces a final cut-off character.
	//
	template<typename F> requires std::invocable<F&, std::string_view>
	class utf8_lossy_decoder {
		F push_str;
		incomplete incomplete_;

		void push_piece( std::string_view text ) { std::invoke( push_str, std::move( text ) ); }

	   public:
		constexpr explicit utf8_lossy_decoder( F callback ) : push_str( std::move( callback ) ) {}
		constexpr utf8_lossy_decoder( utf8_lossy_decoder&& other ) noexcept( std::is_nothrow_move_constructible_v<F> ) : push_str( std::move( other.push_str ) ), incomplete_( std::exchange( other.incomplete_, {} ) ) {}

		~utf8_lossy_decoder() noexcept( std::is_nothrow_invocable_v<F&, std::string_view> ) {
			if ( !incomplete_.is_empty() )
				push_piece( REPLACEMENT_CHARACTER );
		}

		void feed( std::span<const uint8_t> input ) {
			if ( !incomplete_.is_empty() ) {
				auto completed = incomplete_.try_complete( input );
				if ( !completed )
					return;
				const auto& [ piece, rest ] = *completed;
				const auto* text            = std::get_if<std::string_view>( &piece );
				push_piece( text ? *text : REPLACEMENT_CHARACTER );
				input = rest;
			}
			for ( ;; ) {
				auto result = decode( input );
				if ( const auto* text = std::get_if<std::string_view>( &result ) ) {
					if ( !text->empty() )
						push_piece( *text );
					return;
				}
				const auto& error = std::get<decode_error>( result );
				if ( error.kind == decode_error::kind_t::incomplete )
					incomplete_ = error.incomplete_suffix;
				if ( !error.valid_prefix.empty() )
					push_piece( error.valid_prefix );
				if ( error.kind == decode_error::kind_t::incomplete )
					return;
				push_piece( REPLACEMENT_CHARACTER );
				input = error.remaining_input;
			}
		}
	};

	template<typename F>
	using lossy_decoder = utf8_lossy_decoder<F>;
}

namespace xstd::impl::utf::encode {
	// Units checked and encoded per step: a block and its UTF-8 stay in L1.
	//
	inline constexpr size_t BLOCK = 4096;

	// Why a validating kernel stopped before the end of the input: the next
	// character does not fit, the unit is invalid, or the input is cut short.
	//
	enum class stop : uint8_t { full, invalid, cut };

	// Writes U+FFFD for a known invalid input unit, if it fits.
	//
	constexpr std::pair<size_t, size_t> replace_unit( std::span<uint8_t> dst ) {
		if ( dst.size() < decode::REPLACEMENT_CHARACTER.size() )
			return { 0, 0 };
		std::copy( decode::REPLACEMENT_CHARACTER.begin(), decode::REPLACEMENT_CHARACTER.end(), dst.begin() );
		return { 1, decode::REPLACEMENT_CHARACTER.size() };
	}

	// The validating transcode kernels consume native-order units. A trailing
	// high surrogate is left unread so it can pair with the next input.
	//
	template<typename E>
	struct stream_encode;

	template<bool Foreign>
	struct stream_encode<codec::utf16<Foreign>> {
		FORCE_INLINE static inline std::pair<size_t, size_t> encode_prefix( std::span<const uint16_t> units, std::span<uint8_t> out ) { return *utf::native::transcode<codec::utf16<>, codec::utf8, true>( units, out ); }
		static inline std::pair<size_t, size_t> replace_prefix( std::span<const uint16_t> units, std::span<uint8_t> out ) {
			if ( auto result = utf::native::repair_utf16( units, out ) )
				return *result;
			return replace_unit( out );
		}
		static constexpr encode::stop stop( std::span<const uint16_t> units ) {
			switch ( units[ 0 ] & 0xfc00 ) {
				case 0xd800:
					if ( units.size() == 1 )
						return encode::stop::cut;
					return ( units[ 1 ] & 0xfc00 ) == 0xdc00 ? encode::stop::full : encode::stop::invalid;
				case 0xdc00: return encode::stop::invalid;
				default: return encode::stop::full;
			}
		}
	};

	template<bool Foreign>
	struct stream_encode<codec::utf32<Foreign>> {
		static inline std::pair<size_t, size_t> encode_prefix( std::span<const uint32_t> units, std::span<uint8_t> out ) { return *utf::native::transcode<codec::utf32<>, codec::utf8, true>( units, out ); }
		static constexpr std::pair<size_t, size_t> replace_prefix( std::span<const uint32_t>, std::span<uint8_t> out ) { return replace_unit( out ); }
		static constexpr encode::stop stop( std::span<const uint32_t> units ) {
			const uint32_t u = units[ 0 ];
			return u <= 0x10ffff && !( 0xd800 <= u && u <= 0xdfff ) ? encode::stop::full : encode::stop::invalid;
		}
	};

	// An unpaired surrogate, or a UTF-32 value past U+10FFFF.
	//
	class encode_error {
		uint32_t unit_;

	   public:
		constexpr explicit encode_error( uint32_t unit ) : unit_( unit ) {}
		[[nodiscard]] constexpr uint32_t unit() const { return unit_; }
		constexpr bool operator==( const encode_error& ) const = default;
	};

	using encode_result = std::variant<std::string_view, encode_error>;

	// Decodes two surrogate payloads into a supplementary scalar.
	//
	FORCE_INLINE inline constexpr uint32_t pair( uint32_t high, uint32_t low ) { return 0x10000 + ( ( high & 0x3ff ) << 10 | ( low & 0x3ff ) ); }

	template<codec::encoding E>
	FORCE_INLINE inline typename E::unit native( typename E::unit u ) {
		if constexpr ( E::FOREIGN )
			return unit::swap_bytes( u );
		else
			return u;
	}

	template<codec::encoding E>
	FORCE_INLINE inline std::span<const typename E::unit> to_native( std::span<const typename E::unit> units, std::span<typename E::unit> buf ) {
		if constexpr ( !E::FOREIGN ) {
			return units;
		} else {
			const size_t len = std::min( units.size(), BLOCK );
			for ( size_t i = 0; i != len; ++i )
				buf[ i ] = unit::swap_bytes( units[ i ] );
			return buf.first( len );
		}
	}

	// Only the returned prefix of the caller's output is text; the kernel
	// may have used later bytes as scratch.
	//
	inline std::string_view text( std::span<const char> out, size_t len ) { return { out.data(), len }; }

	// Encodes arbitrarily cut UTF-16 or UTF-32 into UTF-8, retaining a high
	// surrogate until the next input supplies its low half.
	//
	template<typename Enc> concept stream_source = codec::encoding<typename utf_encoding<Enc>::encoding> && ( utf_encoding<Enc>::encoding::KIND != codec::kind::utf8 );

	template<stream_source Enc>
	class utf8_encoder {
		using E         = typename utf_encoding<Enc>::encoding;
		using unit_type = typename E::unit;
		using stream    = stream_encode<E>;
		std::optional<unit_type> high;

		template<bool Lossy>
		using run_result = std::conditional_t<Lossy, size_t, std::variant<size_t, encode_error>>;

		template<bool Lossy>
		run_result<Lossy> run( std::span<const unit_type>& input, std::span<uint8_t> out ) {
			auto rest = input;
			size_t o  = 0;
			if ( high ) {
				if ( rest.empty() )
					return size_t( 0 );
				uint32_t low = native<E>( rest.front() );
				if ( ( low & 0xfc00 ) == 0xdc00 ) {
					if ( out.size() < 4 )
						return size_t( 0 );
					codec::utf8::encode( pair( *high, low ), out.data() );
					o    = 4;
					rest = rest.subspan( 1 );
				} else if constexpr ( !Lossy ) {
					auto unpaired = *high;
					high.reset();
					return encode_error{ unpaired };
				} else {
					o = replace_unit( out ).second;
					if ( o == 0 )
						return size_t( 0 );
				}
				high.reset();
			}

			// Native units encode in place. Swapped ones go a window at a time,
			// at most one unit past what fits so a high surrogate can be paired.
			//
			std::array<unit_type, E::FOREIGN ? BLOCK : 0> swapped;
			std::span<const unit_type> window;
			bool whole = false;
			for ( ;; ) {
				if ( window.empty() ) {
					const size_t room = out.size() - o;
					if ( rest.empty() || room == 0 )
						break;
					const size_t len = E::FOREIGN ? std::min( { rest.size(), room + 1, BLOCK } ) : rest.size();
					window           = to_native<E>( rest.first( len ), swapped );
					whole            = len == rest.size();
				}
				const auto [ read, written ] = stream::encode_prefix( window, out.subspan( o ) );
				o += written;
				rest   = rest.subspan( read );
				window = window.subspan( read );
				if ( window.empty() )
					continue;
				const auto why = stream::stop( window );
				if ( why == stop::full )
					break;
				if ( why == stop::cut ) {
					if ( whole ) {
						high = window.front();
						rest = rest.subspan( 1 );
						break;
					}
					window = {};
				} else if constexpr ( !Lossy ) {
					if ( o == 0 ) {
						input = rest.subspan( 1 );
						return encode_error{ window.front() };
					}
					break;
				} else {
					const auto [ replaced, bytes ] = stream::replace_prefix( window, out.subspan( o ) );
					if ( replaced == 0 )
						break;
					o += bytes;
					rest   = rest.subspan( replaced );
					window = window.subspan( replaced );
				}
			}
			input = rest;
			return o;
		}

	   public:
		using char_type = typename utf_encoding<Enc>::unit_type;

		[[nodiscard]] constexpr bool is_pending() const { return high.has_value(); }

		// Returns the text written up to a full output buffer, a cut-off
		// character or the first malformed unit. A malformed unit at the
		// start is read and reported, except that a pending high surrogate's
		// error leaves the input untouched.
		//
		encode_result encode( std::span<const char_type>& input, std::span<char> out ) {
			auto units  = unit::as_units<unit_type>( input );
			auto result = run<false>( units, { reinterpret_cast<uint8_t*>( out.data() ), out.size() } );
			input       = input.last( units.size() );
			if ( const auto* error = std::get_if<encode_error>( &result ) )
				return *error;
			return text( out, std::get<size_t>( result ) );
		}

		// Encodes as much as fits, substituting U+FFFD for invalid units.
		//
		std::string_view encode_lossy( std::span<const char_type>& input, std::span<char> out ) {
			auto units           = unit::as_units<unit_type>( input );
			const size_t written = run<true>( units, { reinterpret_cast<uint8_t*>( out.data() ), out.size() } );
			input                = input.last( units.size() );
			return text( out, written );
		}

		// Ends the input; reports a final unpaired high surrogate, if any.
		//
		constexpr std::optional<encode_error> finish() {
			if ( auto unpaired = std::exchange( high, std::nullopt ) )
				return encode_error{ *unpaired };
			return std::nullopt;
		}
	};

	inline constexpr size_t PIECE = 4096;

	// Encodes UTF-16 or UTF-32 fed in arbitrary chunks, sending output from
	// an inline buffer to a callback. Destruction replaces a pending high
	// surrogate.
	//
	template<stream_source Enc, typename F> requires std::invocable<F&, std::string_view>
	class lossy_encoder {
		F push_str;
		utf8_encoder<Enc> encoder;
		std::array<char, PIECE> buffer;

		void push_piece( std::string_view text ) { std::invoke( push_str, std::move( text ) ); }

	   public:
		constexpr explicit lossy_encoder( F callback ) : push_str( std::move( callback ) ) {}
		constexpr lossy_encoder( lossy_encoder&& other ) noexcept( std::is_nothrow_move_constructible_v<F> ) : push_str( std::move( other.push_str ) ), encoder( std::exchange( other.encoder, {} ) ) {}

		~lossy_encoder() noexcept( std::is_nothrow_invocable_v<F&, std::string_view> ) {
			if ( encoder.finish() )
				push_piece( decode::REPLACEMENT_CHARACTER );
		}

		void feed( std::span<const typename utf8_encoder<Enc>::char_type> input ) {
			while ( !input.empty() ) {
				auto piece = encoder.encode_lossy( input, buffer );
				if ( !piece.empty() )
					push_piece( piece );
			}
		}
	};
}

namespace xstd {
	[[nodiscard]] PURE_FN inline std::pair<std::string_view, size_t> utf8_valid_run( std::span<const uint8_t> bytes ) { return impl::utf::valid::valid_run( bytes ); }
	[[nodiscard]] PURE_FN inline std::pair<std::string_view, size_t> utf8_valid_run( std::string_view bytes ) { return utf8_valid_run( impl::utf::valid::as_bytes( bytes ) ); }
	[[nodiscard]] PURE_FN inline std::string_view utf8_valid_prefix( std::span<const uint8_t> bytes ) { return impl::utf::valid::valid_prefix( bytes ); }
	[[nodiscard]] PURE_FN inline std::string_view utf8_valid_prefix( std::string_view bytes ) { return utf8_valid_prefix( impl::utf::valid::as_bytes( bytes ) ); }
	[[nodiscard]] PURE_FN inline std::string_view utf8_valid_text_prefix( std::span<const uint8_t> bytes ) { return impl::utf::valid::valid_text_prefix( bytes ); }
	[[nodiscard]] PURE_FN inline std::string_view utf8_valid_text_prefix( std::string_view bytes ) { return utf8_valid_text_prefix( impl::utf::valid::as_bytes( bytes ) ); }

	using impl::utf::valid::utf8_decoder;
	using impl::utf::valid::utf8_step;
	using utf8_incomplete    = impl::utf::decode::incomplete;
	using utf8_decode_error  = impl::utf::decode::decode_error;
	using utf8_decode_result = impl::utf::decode::decode_result;
	using impl::utf::decode::utf8_lossy_decoder;
	inline constexpr std::string_view utf8_replacement_character = impl::utf::decode::REPLACEMENT_CHARACTER;

	[[nodiscard]] inline utf8_decode_result utf8_decode( std::span<const uint8_t> input ) { return impl::utf::decode::decode( input ); }

	template<typename Enc>
	using utf8_encoder      = impl::utf::encode::utf8_encoder<Enc>;
	using utf8_encode_error = impl::utf::encode::encode_error;
	template<typename Enc, typename F>
	using utf8_lossy_encoder = impl::utf::encode::lossy_encoder<Enc, F>;
}
