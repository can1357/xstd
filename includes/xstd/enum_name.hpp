#pragma once
#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include "intrinsics.hpp"
#include "type_helpers.hpp"

namespace xstd {
	// Used to generate names for enum types.
	//
	template<typename T, typename = void> requires Enum<T>
	struct enum_name {
		// Type characteristics.
		//
		using value_type                = std::underlying_type_t<T>;
		static constexpr bool is_signed = Signed<value_type>;
		using ex_value_type             = std::conditional_t<Signed<value_type>, int64_t, uint64_t>;

#if HAS_REFLECTION
		struct entry {
			value_type value;
			std::string_view name;
		};

		// Enumerators by ascending value; aliases stay in declaration order. Opaque enums have none.
		//
		static constexpr auto entries = []() consteval {
			constexpr auto list                   = std::define_static_array( std::meta::is_enumerable_type( ^^T ) ? std::meta::enumerators_of( ^^T ) : std::vector<std::meta::info>{} );
			std::array<entry, list.size()> result = {};
			for ( size_t i = 0; i != list.size(); i++ )
				result[ i ] = { value_type( std::meta::extract<T>( list[ i ] ) ), std::meta::identifier_of( list[ i ] ) };
			std::ranges::stable_sort( result, {}, &entry::value );
			return result;
		}();

		// Set when values are distinct and consecutive, so lookups index directly.
		//
		static constexpr bool contiguous = !entries.empty() && std::ranges::adjacent_find( entries, []( const entry& a, const entry& b ) { return a.value == b.value || a.value != b.value - 1; } ) == entries.end();

		// Names the first declared enumerator equal to v.
		//
		static constexpr std::string_view try_resolve( T v ) {
			if constexpr ( contiguous ) {
				// Unsigned distance: values below the first enumerator wrap past the end.
				uint64_t index = uint64_t( ex_value_type( v ) ) - uint64_t( ex_value_type( entries.front().value ) );
				return index < entries.size() ? entries[ index ].name : std::string_view{};
			} else {
				auto it = std::ranges::lower_bound( entries, value_type( v ), {}, &entry::value );
				return it != entries.end() && it->value == value_type( v ) ? it->name : std::string_view{};
			}
		}
#else
	#ifdef __INTELLISENSE__
		static constexpr int64_t iteration_limit = 1;
	#else
		static constexpr int64_t iteration_limit = 256;
	#endif

		// Generates the name for the given enum.
		//
		template<T Q>
		static constexpr std::string_view generate() {
			std::string_view name = const_tag<Q>::to_string();
			if ( name[ 0 ] == '(' || uint8_t( name[ 0 ] - '0' ) <= 9 || name[ 0 ] == '-' )
				return std::string_view{};
			size_t n = name.rfind( ':' );
			if ( n != std::string::npos )
				name.remove_prefix( n + 1 );
			return name;
		}

		static constexpr int64_t min_value                                           = Signed<value_type> ? ( generate<T( -2 )>().empty() ? -1 : -127 ) : 0;
		static constexpr std::array<std::string_view, iteration_limit> linear_series = make_constant_series<iteration_limit>( []<auto V>( const_tag<V> ) { return generate<T( V + min_value )>(); } );

		// Names v if it lies in [min_value, min_value + iteration_limit).
		//
		static constexpr std::string_view try_resolve( T v ) {
			int64_t index = ( value_type( v ) - min_value );
			if ( 0 <= index && index < iteration_limit )
				return linear_series[ index ];
			else
				return {};
		}
#endif

		// Falls back to the numeric value when v has no name.
		//
		static std::string resolve( T v ) {
			auto sv = try_resolve( v );
			if ( sv.empty() )
				return std::to_string( ( value_type ) v );
			else
				return std::string{ sv };
		}
	};

	// Simple wrapper around enum_name for convenience.
	//
	template<Enum T>
	static constexpr std::string_view try_name_enum( T value ) {
		return enum_name<T>::try_resolve( value );
	}
	template<Enum T>
	static std::string name_enum( T value ) {
		return enum_name<T>::resolve( value );
	}
};
