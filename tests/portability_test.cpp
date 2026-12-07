#include <xstd/atomic_slist.hpp>
#include <xstd/base_n.hpp>
#include <xstd/math.hpp>
#include <xstd/random.hpp>
#include <xstd/serialization.hpp>
#include <xstd/spinlock.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <thread>
#include <utility>

namespace {
	void require( bool ok, const char* message ) {
		if ( !ok ) {
			std::fprintf( stderr, "FAIL: %s\n", message );
			std::exit( 1 );
		}
	}

	void check_base64() {
		constexpr std::array<uint8_t, 3> input{ 0xfb, 0xff, 0xff };
		require( xstd::encode::base64( input ) == "+///", "base64 encoding depends on plain char signedness" );
		require( xstd::encode::base64_url( input ) == "-___", "base64url encoded the wrong alphabet" );
	}

	void check_indexes() {
		alignas( 8 ) std::array<uint8_t, xstd::max_index_length + 1> storage{};
		auto* const bytes = storage.data() + 1;
		for ( uint64_t value : { uint64_t( 0 ), uint64_t( 127 ), uint64_t( 128 ), uint64_t( 1 ) << 56, uint64_t( 1 ) << 63, UINT64_MAX } ) {
			const size_t size = xstd::encode_index( bytes, value );
			uint64_t rest     = value;
			for ( size_t i = 0; i < size; ++i ) {
				require( bytes[ i ] == ( ( rest & 0x7f ) | ( i + 1 == size ? 0x80 : 0 ) ), "index bytes differ from the wire format" );
				rest >>= 7;
			}
			require( rest == 0, "index encoding truncated the value" );
			const auto [ decoded, length ] = xstd::decode_index( bytes, size );
			require( decoded == value && length == int( size ), "index round trip lost bits" );
			require( xstd::decode_index( bytes, size - 1 ).second == -1, "truncated index decoded as complete" );
		}
	}

	void check_arithmetic() {
		int64_t high;
		const auto min = ( std::numeric_limits<int64_t>::min )();
		require( mul128( min, -1, &high ) == min && high == 0, "signed 128-bit product dropped the high half" );

		uint64_t unsigned_rem;
		require( udiv128( 1, 7, 3, &unsigned_rem ) == 6148914691236517207ull && unsigned_rem == 2, "unsigned 128-bit division dropped the high half" );
		int64_t signed_rem;
		require( div128( -2, -7, 3, &signed_rem ) == -6148914691236517207ll && signed_rem == -2, "signed 128-bit division lost the dividend sign" );
	}

	void check_matrix() {
		using namespace xstd::math;
		const mat4x4f m{ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
		const mat4x4f scale{ 2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 0, 0, 0, 5 };
		const auto product = m * scale;
		require( product( 0, 1 ) == 6 && product( 2, 3 ) == 60, "matrix multiplication changed the column order" );
		const auto transformed = m * vec4f{ 1, 2, 3, 4 };
		require( transformed.x == 90 && transformed.y == 100 && transformed.z == 110 && transformed.w == 120, "matrix transform changed the storage convention" );
		require( m.transpose()( 0, 1 ) == 5 && m.transpose()( 2, 0 ) == 3, "matrix transpose failed to swap axes" );
	}

	void check_concurrent_state() {
		constexpr size_t count = 512;
		struct node {
			node* next;
			size_t id;
		};
		xstd::atomic_slist<node> list;
		xstd::atomic_pcg64 rng{ 2026 };
		std::array<uint64_t, count> outputs;
		auto produce = [ & ]( size_t start ) {
			for ( size_t i = start; i < count; i += 2 ) {
				list.push( new node{ nullptr, i } );
				outputs[ i ] = rng();
			}
		};
		std::thread other{ produce, 1 };
		produce( 0 );
		other.join();

		require( list.size() == count, "concurrent pushes lost a node" );
		std::array<bool, count> seen{};
		while ( auto item = list.pop_unique() ) {
			require( item->id < count && !seen[ item->id ], "a node was corrupted or removed twice" );
			seen[ item->id ] = true;
		}
		require( std::ranges::all_of( seen, []( bool value ) { return value; } ), "concurrent list lost nodes" );

		xstd::pcg64 reference{ 2026 };
		std::array<uint64_t, count> expected;
		std::ranges::generate( expected, [ & ] { return reference(); } );
		std::ranges::sort( expected );
		std::ranges::sort( outputs );
		require( outputs == expected, "concurrent RNG repeated or skipped a state" );

		xstd::atomic_slist<node> incoming;
		incoming.push( new node{ nullptr, 1 } );
		list.push( new node{ nullptr, 2 } );
		std::unique_ptr<node> previous{ list.exchange( std::move( incoming ) ) };
		require( previous && previous->id == 2 && incoming.empty(), "list exchange did not transfer ownership" );
		const auto replacement = list.pop_unique();
		require( replacement && replacement->id == 1, "list exchange lost the incoming node" );
	}

	void check_recursive_lock() {
		xstd::recursive_spinlock lock;
		lock.lock();
		lock.lock();
		lock.unlock();
		std::thread other{ [ & ] { require( !lock.try_lock(), "another thread was mistaken for the recursive lock owner" ); } };
		other.join();
		lock.unlock();
		std::thread successor{ [ & ] {
			require( lock.try_lock(), "recursive lock did not release when depth reached zero" );
			lock.unlock();
		} };
		successor.join();
	}
}

int main() {
	check_base64();
	check_indexes();
	check_arithmetic();
	check_matrix();
	check_concurrent_state();
	check_recursive_lock();
}
