#include <xstd/hive.hpp>
#include <xstd/object_pool.hpp>

#include <algorithm>
#include <concepts>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace {
	using hive = xstd::hive<int>;

	static_assert( std::bidirectional_iterator<hive::iterator> );
	static_assert( std::three_way_comparable<hive::const_iterator> );
	static_assert( std::same_as<hive::const_reverse_iterator, std::reverse_iterator<hive::const_iterator>> );

	void require( bool ok, const char* message ) {
		if ( !ok ) {
			std::fprintf( stderr, "FAIL: %s\n", message );
			std::exit( 1 );
		}
	}

	void check_reinsertion() {
		const auto block = std::max<size_t>( 4, hive::block_capacity_hard_limits().min );
		hive items( xstd::hive_limits{ block, block } );
		auto empty_end = items.end();
		items.reserve( 3 * block );
		require( items.end() == empty_end, "reserve invalidated an empty hive's end" );
		const auto cap = items.capacity();
		for ( size_t i = 0; i != cap; ++i )
			items.emplace( int( i ) );

		auto kept               = items.begin();
		const int* address      = std::addressof( *kept );
		const int first_erased  = *std::next( kept );
		const int second_erased = *std::next( kept, 2 );
		const int first_kept    = *kept;
		auto after              = std::next( kept, 3 );
		require( items.erase( std::next( kept ), after ) == after, "range erase returned the wrong successor" );
		items.emplace_hint( items.cbegin(), -1 );
		items.insert( items.cend(), -2 );
		require( items.capacity() == cap && items.size() == cap, "reinserting into holes allocated another block" );
		require( *kept == first_kept && std::addressof( *kept ) == address, "unrelated erase/insert moved a live element" );
		require( items.get_iterator( address ) == kept && std::as_const( items ).get_iterator( address ) == kept, "pointer-to-iterator round trip failed" );
		require( std::ranges::count( items, -1 ) == 1 && std::ranges::count( items, -2 ) == 1, "reinsertion lost one of its values" );
		require( std::ranges::find( items, first_erased ) == items.end() && std::ranges::find( items, second_erased ) == items.end(), "erased values reappeared during reinsertion" );

		items.erase( std::next( items.cbegin() ) );
		require( std::ranges::equal( items | std::views::reverse, std::as_const( items ) | std::views::reverse ), "mutable and const reverse traversal disagree" );
		const std::vector forward( items.begin(), items.end() );
		require( std::equal( items.crbegin(), items.crend(), forward.rbegin(), forward.rend() ), "reverse traversal failed across an erased slot" );
	}

	void check_capacity_and_splice() {
		const auto block = hive::block_capacity_hard_limits().min;
		const xstd::hive_limits limits{ block, block };
		const xstd::hive_limits larger{ block + 1, block + 1 };
		require( hive::is_within_hard_limits( larger ) && !hive::is_within_hard_limits( { larger.min, limits.max } ), "incorrect hard limit validation" );

		hive items( { 1, 2, 3, 4 }, limits );
		const auto last    = items.end();
		const auto first   = items.begin();
		const auto address = std::addressof( *first );
		items.reserve( items.capacity() + 4 * block );
		const auto retain = items.capacity() - block;
		items.trim_capacity( retain );
		require( items.capacity() >= retain, "trim_capacity dropped below its requested capacity" );
		items.trim_capacity();
		require( items.capacity() < retain && items.end() == last && items.get_iterator( address ) == first, "reserve or trim_capacity invalidated live iterators" );

		hive source( { 5, 6, 7 }, limits );
		const auto source_active = source.capacity();
		source.reserve( source_active + 4 * block );
		const auto source_reserved  = source.capacity() - source_active;
		auto incoming               = source.begin();
		const auto incoming_address = std::addressof( *incoming );
		items.splice( source );
		require( source.empty() && source.capacity() == source_reserved, "splice moved the source's reserved blocks" );
		require( items.size() == 7 && items.get_iterator( incoming_address ) == incoming && items.get_iterator( address ) == first, "splice moved or lost an element" );

		hive incompatible( { 8 }, larger );
		try {
			items.splice( std::move( incompatible ) );
			require( false, "splice accepted an active block outside its limits" );
		} catch ( const std::length_error& ) {
			require( items.size() == 7 && incompatible.size() == 1, "failed splice had effects" );
		}

		items.reshape( larger );
		require( items.block_capacity_limits().min == larger.min && items.block_capacity_limits().max == larger.max, "reshape did not install its limits" );
		items.splice( std::move( incompatible ) );
		const auto cap = items.capacity();
		items.shrink_to_fit();
		items.sort();
		require( incompatible.empty() && items.capacity() <= cap && std::ranges::equal( items, std::views::iota( 1, 9 ) ), "reshape, splice or shrink_to_fit lost elements" );
	}

	struct lookup_key {
		int value;
		friend bool operator==( int element, lookup_key key ) { return element == key.value; }
	};

	struct immovable {
		int value                     = 42;
		immovable()                   = default;
		immovable( const immovable& ) = delete;
	};

	void check_algorithms_and_ranges() {
		hive items{ 4, 2, 1, 3, 1, 3, 2, 4, 4 };
		items.sort( std::greater<int>{} );
		require( std::ranges::equal( items, std::initializer_list<int>{ 4, 4, 4, 3, 3, 2, 2, 1, 1 } ), "sort did not apply its comparator" );
		int comparisons = 0;
		require( items.unique( [ & ]( int a, int b ) {
			++comparisons;
			return a == b;
		} ) == 5 && comparisons == 8,
				 "unique skipped a comparison or duplicate" );
		require( std::ranges::equal( items, std::initializer_list<int>{ 4, 3, 2, 1 } ), "unique kept the wrong sequence" );
		require( xstd::erase( items, lookup_key{ 3 } ) == 1, "heterogeneous erase missed a matching element" );
		require( xstd::erase_if( items, []( int i ) { return i != 2; } ) == 2 && items.size() == 1 && *items.begin() == 2, "erase_if skipped an adjacent or final match" );

		std::istringstream first{ "7 8 9" };
		items.assign_range( std::views::istream<int>( first ) );
		require( std::ranges::equal( items, std::initializer_list<int>{ 7, 8, 9 } ), "assign_range consumed a single-pass source twice" );
		std::istringstream second{ "10 11" };
		xstd::hive copied( std::istream_iterator<int>{ second }, std::istream_iterator<int>{} );
		require( std::ranges::equal( copied, std::initializer_list<int>{ 10, 11 } ), "iterator-pair construction lost single-pass values" );
#if defined( __cpp_lib_ranges_to_container )
		std::istringstream third{ "12 13" };
		xstd::hive from_range( std::from_range, std::views::istream<int>( third ) );
		require( std::ranges::equal( from_range, std::initializer_list<int>{ 12, 13 } ), "from_range consumed a single-pass source twice" );
#endif

		xstd::hive<immovable> defaults( 3 );
		require( defaults.size() == 3 && std::ranges::all_of( defaults, []( const auto& i ) { return i.value == 42; } ), "size constructor did not default-insert elements" );
	}

	template<typename T>
	struct tracking_allocator final {
		using value_type = T;

		int* destroyed;
		explicit tracking_allocator( int& counter ) : destroyed( &counter ) {}
		template<typename U>
		tracking_allocator( const tracking_allocator<U>& other ) : destroyed( other.destroyed ) {}

		T* allocate( size_t n ) { return std::allocator<T>{}.allocate( n ); }
		void deallocate( T* p, size_t n ) { std::allocator<T>{}.deallocate( p, n ); }
		void destroy( T* p ) {
			if constexpr ( std::same_as<T, int> )
				++*destroyed;
			std::destroy_at( p );
		}
		bool operator==( const tracking_allocator& ) const = default;
	};

	void check_allocator() {
		int destroyed = 0;
		const tracking_allocator<int> allocator{ destroyed };
		xstd::hive<int, tracking_allocator<int>> items( { 3, 1, 2 }, allocator );
		items.sort();
		require( std::ranges::equal( items, std::views::iota( 1, 4 ) ), "sort failed with a stateful allocator" );
		items.erase( std::next( items.cbegin() ) );
		require( destroyed == 1, "erase bypassed the allocator's element destruction hook" );
		items.clear();
		require( destroyed == 3, "clear bypassed the allocator's element destruction hook" );
	}

	struct alignas( 32 ) pooled {
		int& destroyed;
		int value;
		~pooled() { ++destroyed; }
	};

	void check_pool() {
		int destroyed = 0;
		xstd::threadsafe_object_pool<pooled> pool;
		auto* survivor = pool.emplace<pooled>( destroyed, 42 );
		auto* removed  = pool.emplace<pooled>( destroyed, 13 );
		pool.erase( removed );
		auto* replacement = pool.emplace<pooled>( destroyed, 7 );
		require( survivor->value == 42 && replacement->value == 7 && destroyed == 1, "pool reuse overwrote a live allocation or skipped destruction" );
		pool.erase( survivor );
		pool.erase( replacement );
		require( destroyed == 3 && pool.num_allocations == 0, "pool failed to free its remaining elements" );
	}
}

int main() {
	check_reinsertion();
	check_capacity_and_splice();
	check_algorithms_and_ranges();
	check_allocator();
	check_pool();
}
