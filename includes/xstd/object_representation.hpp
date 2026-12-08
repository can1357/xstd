#pragma once
#include "intrinsics.hpp"

#if HAS_REFLECTION
	#include <array>
	#include <bit>
	#include <climits>
	#include <cstdint>
	#include <cstring>
	#include <type_traits>

namespace xstd::impl {
	// Mark the bits occupied by reflected subobjects, allowing overlapping subobjects to share bytes.
	//
	consteval void mark_object_bits( uint8_t* mask, size_t offset, std::meta::info type ) {
		using namespace std::meta;
		if ( is_array_type( type ) ) {
			const auto element = remove_extent( type );
			for ( size_t i = 0; i != extent( type ); ++i )
				mark_object_bits( mask, offset + i * size_of( element ) * CHAR_BIT, element );
		} else if ( is_class_type( type ) && !is_union_type( type ) ) {
			constexpr auto access = access_context::unchecked();
			for ( auto base : bases_of( type, access ) )
				mark_object_bits( mask, offset + offset_of( base ).total_bits(), type_of( base ) );
			for ( auto member : nonstatic_data_members_of( type, access ) ) {
				const auto start = offset + offset_of( member ).total_bits();
				if ( is_bit_field( member ) ) {
					for ( size_t i = start; i != start + bit_size_of( member ); ++i ) {
						const auto shift = std::endian::native == std::endian::big ? CHAR_BIT - 1 - i % CHAR_BIT : i % CHAR_BIT;
						mask[ i / CHAR_BIT ] |= uint8_t( 1u << shift );
					}
				} else {
					mark_object_bits( mask, start, type_of( member ) );
				}
			}
		} else {
			// Scalar and union representations are opaque; keep their bytes intact.
			//
			for ( size_t i = 0; i != size_of( type ); ++i )
				mask[ offset / CHAR_BIT + i ] = UINT8_MAX;
		}
	}

	// Describe which bits of the raw layout belong to subobjects rather than class padding.
	//
	template<typename T>
	struct object_representation {
		static constexpr auto mask = []() consteval {
			std::array<uint8_t, sizeof( T )> result{};
			mark_object_bits( result.data(), 0, ^^T );
			return result;
		}();

		static constexpr bool has_padding = [] {
			for ( auto byte : mask )
				if ( byte != UINT8_MAX )
					return true;
			return false;
		}();

		// Copy the object representation and clear the padding in the copy.
		//
		FORCE_INLINE static auto without_padding( const T& value ) noexcept {
			std::array<uint8_t, sizeof( T )> bytes;
			std::memcpy( bytes.data(), &value, sizeof( T ) );
			for ( size_t i = 0; i != bytes.size(); ++i )
				bytes[ i ] &= mask[ i ];
			return bytes;
		}
	};
}
#endif
