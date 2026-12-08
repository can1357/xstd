#include <xstd/inplace_vector.hpp>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <ranges>
#include <sstream>
#include <string>
#include <type_traits>

namespace {
	using xstd::inplace_vector;
#if defined( __cpp_lib_containers_ranges )
	using std::from_range;
#else
	using xstd::from_range;
#endif

	void require( bool ok, const char* message ) {
		if ( !ok ) {
			std::fprintf( stderr, "FAIL: %s\n", message );
			std::exit( 1 );
		}
	}

	constexpr bool check_constexpr() {
		inplace_vector<int, 5> values{ 2, 4 };
		values.unchecked_emplace_back( 6 );
		auto pushed = values.try_push_back( 8 );
		if ( !pushed || &*pushed != &values.back() )
			return false;
		*pushed           = 9;
		auto pos          = values.erase( values.begin() + 1 );
		const auto copied = values;
		return *pos == 6 && copied.size() == 3 && copied.front() == 2 && *copied.crbegin() == 9;
	}
	static_assert( check_constexpr() );
	static_assert( std::is_trivially_copyable_v<inplace_vector<unsigned, 8>> );
	static_assert( std::is_same_v<inplace_vector<int, 5>::size_type, size_t> );
	static_assert( std::is_same_v<inplace_vector<int, 5>::difference_type, ptrdiff_t> );
	static_assert( std::ranges::contiguous_range<inplace_vector<int, 5>> );
	static_assert( xstd::InplaceVector<inplace_vector<int, 5>> );
	static_assert( !xstd::InplaceVector<std::array<int, 5>> );

	struct tracked {
		static inline int live        = 0;
		static inline int made        = 0;
		static inline int destroyed   = 0;
		static inline int copies_left = -1;
		int value;

		explicit tracked( int value ) : value( value ) {
			++live;
			++made;
		}
		tracked( const tracked& other ) : value( other.value ) {
#if !XSTD_NO_EXCEPTIONS
			if ( copies_left == 0 )
				throw std::runtime_error( "copy failed" );
#endif
			if ( copies_left > 0 )
				--copies_left;
			++live;
			++made;
		}
		tracked( tracked&& other ) noexcept : tracked( std::exchange( other.value, -1 ) ) {}
		tracked& operator=( const tracked& ) = default;
		tracked& operator=( tracked&& other ) noexcept {
			value = std::exchange( other.value, -1 );
			return *this;
		}
		~tracked() {
			--live;
			++destroyed;
		}
	};

#if !XSTD_NO_EXCEPTIONS
	template<typename E, typename F>
	void require_throws( F call, const char* message ) {
		try {
			call();
		} catch ( const E& ) {
			return;
		}
		require( false, message );
	}
#endif

	void check_capacity() {
		inplace_vector<std::string, 4> values;
		std::string prefix = "first";
		require( &values.unchecked_push_back( prefix ) == values.data(), "unchecked push did not return the stored element" );
		require( values.unchecked_emplace_back( 3, 'a' ) == "aaa", "unchecked emplacement lost its constructor arguments" );
		require( values.try_emplace_back( "third" ).value() == "third", "try_emplace did not append" );
		auto pushed = values.try_push_back( std::string( "fourth" ) );
		require( pushed && &pushed.value() == &values.back(), "try_push returned a copy" );
		std::string unmoved = "retain this value even though it is passed as an rvalue";
		require( !values.try_push_back( std::move( unmoved ) ) && unmoved.starts_with( "retain" ), "overflowing try_push consumed its input" );
		require( !values.try_emplace_back( "fifth" ) && values.size() == 4, "overflowing try_emplace changed the vector" );
#if !XSTD_NO_EXCEPTIONS
		require_throws<std::bad_alloc>( [ & ] { values.emplace_back( "overflow" ); }, "capacity overflow did not throw bad_alloc" );
		require_throws<std::bad_alloc>( [ & ] { values.resize( 5 ); }, "resize exceeded fixed capacity" );
		require_throws<std::bad_alloc>( [ & ] { inplace_vector<int, 4> too_large( 5 ); }, "constructor exceeded fixed capacity" );
		require_throws<std::out_of_range>( [ & ] { ( void ) values.at( 4 ); }, "at did not check bounds" );
		require( values.size() == 4 && values.back() == "fourth", "checked overflow changed the original contents" );
#endif
	}

	void check_ranges() {
		const std::array start{ 2, 3 };
		inplace_vector<int, 8> values( from_range, start );
		require( values.insert( values.begin(), 1 ) == values.begin(), "front insertion returned wrong iterator" );
		values.append_range( std::array{ 7, 8 } );
		auto middle = values.insert_range( values.begin() + 3, std::array{ 4, 5, 6 } );
		require( *middle == 4 && std::ranges::equal( values, std::array{ 1, 2, 3, 4, 5, 6, 7, 8 } ), "range insertion failed to preserve the prefix and shift the suffix" );
#if !XSTD_NO_EXCEPTIONS
		require_throws<std::bad_alloc>( [ & ] { values.insert_range( values.begin() + 2, start ); }, "known-sized insertion exceeded capacity" );
		require( std::ranges::equal( values, std::array{ 1, 2, 3, 4, 5, 6, 7, 8 } ), "known-sized overflow changed the original contents" );
#endif
		require( values.erase( values.begin() ) == values.begin() && values.front() == 2, "front erasure returned wrong position" );
		// Mutate before reading end(): the operands of == are unsequenced.
		const auto tail = values.erase( values.end() - 2, values.end() );
		require( tail == values.end() && values.back() == 6, "tail erasure did not return the new end" );
		const auto appended = values.insert( values.end(), { 9, 10 } );
		require( appended == values.end() - 2 && values.back() == 10, "end insertion returned wrong position" );
		require( xstd::erase( values, 3 ) == 1 && xstd::erase_if( values, []( int i ) { return i % 2 == 0; } ) == 4 && std::ranges::equal( values, std::array{ 5, 9 } ), "free erasure changed order or returned the wrong count" );

		std::istringstream input( "21 22 23" );
		values.assign_range( std::ranges::istream_view<int>( input ) );
		require( std::ranges::equal( values, std::array{ 21, 22, 23 } ), "assign_range consumed a single-pass source more than once" );
		std::istringstream suffix( "24 25" );
		values.append_range( std::ranges::istream_view<int>( suffix ) );
		require( std::ranges::equal( values, std::array{ 21, 22, 23, 24, 25 } ), "append_range lost elements from a single-pass source" );
		values.assign( start.begin(), start.end() );
		require( std::ranges::equal( values, start ), "iterator assignment left old elements behind" );
		static constexpr inplace_vector<int, 3> left{ 1 };
		require( values.insert_range( values.cbegin(), left ) == values.begin() && std::ranges::equal( values, std::array{ 1, 2, 3 } ), "forward insertion did not shift an existing suffix longer than the inserted range" );
		values.assign( 3, 11 );
		require( std::ranges::equal( values, std::array{ 11, 11, 11 } ), "count assignment did not overwrite and grow" );
	}

	void check_lifetime() {
		{
			inplace_vector<tracked, 5> original;
			require( tracked::live == 0, "default construction created unused elements" );
			original.emplace_back( 17 );
			original.emplace_back( 43 );
			inplace_vector copied = original;
			inplace_vector moved  = std::move( original );
			require( tracked::live == 6 && copied[ 1 ].value == 43 && moved[ 0 ].value == 17 && original[ 0 ].value == -1, "copy/move construction lost live elements" );
			copied.pop_back();
			original = copied;
			require( tracked::live == 4 && original.size() == 1 && original.front().value == 17, "copy assignment left stale elements" );
			copied = std::move( moved );
			require( tracked::live == 5 && copied.back().value == 43, "move assignment did not construct the extra element" );
			swap( copied, original );
			require( tracked::live == 5 && copied.size() == 1 && original.back().value == 43, "uneven swap lost the longer suffix" );
#if !XSTD_NO_EXCEPTIONS
			tracked::copies_left = 1;
			require_throws<std::runtime_error>( [ & ] { original.resize( 5, copied.front() ); }, "resize did not propagate a throwing element constructor" );
			require( tracked::live == 5 && original.size() == 2, "failed resize leaked a constructed element" );
			tracked::copies_left = -1;
#endif
			moved.clear();
			require( tracked::live == 3, "clear did not destroy the live prefix" );
		}
		require( tracked::live == 0 && tracked::made == tracked::destroyed, "element lifetime counts did not balance" );
	}

	void check_comparisons_and_zero() {
		using vec = inplace_vector<int, 4>;
		require( vec{ 1, 2 } == vec{ 1, 2 } && vec{ 1, 2 } < vec{ 1, 2, 0 } && vec{ 1, 3 } > vec{ 1, 2, 9 }, "comparison did not use lexicographic value ordering" );
		using zero = inplace_vector<std::string, 0>;
		static_assert( std::is_empty_v<zero> && std::is_trivially_copyable_v<zero> && std::is_trivially_default_constructible_v<zero> );
		zero none;
		none.append_range( std::array<std::string, 0>{} );
		require( none.begin() == none.end() && none.erase( none.begin(), none.end() ) == none.end(), "zero capacity did not represent an empty sequence" );
		require( !none.try_emplace_back( "never constructed" ) && xstd::erase( none, "absent" ) == 0, "zero capacity accepted an element" );
#if !XSTD_NO_EXCEPTIONS
		require_throws<std::bad_alloc>( [ & ] { none.push_back( "overflow" ); }, "zero capacity must reject a non-empty insertion" );
#endif
	}
}

int main() {
	check_capacity();
	check_ranges();
	check_lifetime();
	check_comparisons_and_zero();
}
