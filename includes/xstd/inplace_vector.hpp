#pragma once
#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdlib>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <new>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <version>
#include "type_helpers.hpp"

namespace xstd {
#if defined( __cpp_lib_inplace_vector )
	using std::erase;
	using std::erase_if;
#else
	#if !defined( __cpp_lib_containers_ranges )
	// Selects construction from an input range.
	//
	struct from_range_t {
		explicit from_range_t() = default;
	};
	inline constexpr from_range_t from_range{};
	#endif

	namespace impl {
		template<typename E>
		[[noreturn]] inline void inplace_vector_fail() {
	#if XSTD_NO_EXCEPTIONS
			std::abort();
	#else
			if constexpr ( std::is_same_v<E, std::out_of_range> )
				throw E( "inplace_vector::at" );
			else
				throw E{};
	#endif
		}

	#if defined( __cpp_lib_containers_ranges )
		using inplace_vector_from_range_t = std::from_range_t;
	#else
		using inplace_vector_from_range_t = xstd::from_range_t;
	#endif

	#if defined( __cpp_lib_optional ) && __cpp_lib_optional >= 202506L
		template<typename T>
		using inplace_vector_ref = std::optional<T&>;
	#else
		template<typename T>
		class inplace_vector_ref {
			T* ptr = nullptr;

		   public:
			constexpr inplace_vector_ref() noexcept = default;
			constexpr inplace_vector_ref( std::nullopt_t ) noexcept {}
			constexpr explicit inplace_vector_ref( std::in_place_t, T& value ) noexcept : ptr( std::addressof( value ) ) {}

			[[nodiscard]] constexpr bool has_value() const noexcept { return ptr != nullptr; }
			constexpr explicit operator bool() const noexcept { return has_value(); }
			constexpr T& operator*() const noexcept { return *ptr; }
			constexpr T* operator->() const noexcept { return ptr; }
			constexpr T& value() const {
				if ( !ptr )
					inplace_vector_fail<std::bad_optional_access>();
				return *ptr;
			}
			friend constexpr bool operator==( const inplace_vector_ref& ref, std::nullopt_t ) noexcept { return !ref; }
		};
	#endif

		template<typename I, typename Tag> concept inplace_vector_legacy_iterator = requires { requires std::convertible_to<typename std::iterator_traits<I>::iterator_category, Tag>; };
		template<typename I> concept inplace_vector_input_iterator                = std::input_iterator<I> || inplace_vector_legacy_iterator<I, std::input_iterator_tag>;
		template<typename R, typename T> concept inplace_vector_range             = std::ranges::input_range<R> && std::convertible_to<std::ranges::range_reference_t<R>, T>;

		template<typename T, size_t N>
		struct inplace_vector_storage {
			using array_type = T[ N ];

			// Starting the byte array's lifetime implicitly creates the backing T array at runtime.
			//
			struct alignas( T ) raw_buffer {
				std::byte bytes[ sizeof( array_type ) ];

				constexpr raw_buffer() noexcept {}
			};
			union buffer {
				raw_buffer raw;
				array_type elements;

				constexpr buffer() noexcept : raw() {}
				constexpr explicit buffer( std::in_place_t ) : elements{} {}
				buffer( const buffer& )            = default;
				buffer( buffer&& )                 = default;
				buffer& operator=( const buffer& ) = default;
				buffer& operator=( buffer&& )      = default;
				~buffer() requires std::is_trivially_destructible_v<T>
				= default;
				constexpr ~buffer() {}

				static constexpr buffer make() noexcept {
					// Use a live array during constant evaluation without initializing unused slots at runtime.
					//
					if constexpr ( std::is_trivially_default_constructible_v<T> && std::is_trivially_destructible_v<T> ) {
						if ( std::is_constant_evaluated() )
							return buffer( std::in_place );
					}
					return buffer();
				}
			};
			buffer slots                = buffer::make();
			integral_shrink_t<N> length = 0;

			constexpr T* data() noexcept {
				if ( std::is_constant_evaluated() )
					return slots.elements;
				return *std::launder( reinterpret_cast<array_type*>( std::addressof( slots ) ) );
			}
			constexpr const T* data() const noexcept {
				if ( std::is_constant_evaluated() )
					return slots.elements;
				return *std::launder( reinterpret_cast<const array_type*>( std::addressof( slots ) ) );
			}
		};
		template<typename T>
		struct inplace_vector_storage<T, 0> {
			constexpr T* data() noexcept { return nullptr; }
			constexpr const T* data() const noexcept { return nullptr; }
		};
	}

	// Contiguous, fixed-capacity storage whose elements live inside the vector.
	//
	template<typename T, size_t N>
	class inplace_vector {
	   public:
		using value_type             = T;
		using pointer                = T*;
		using const_pointer          = const T*;
		using reference              = T&;
		using const_reference        = const T&;
		using size_type              = size_t;
		using difference_type        = ptrdiff_t;
		using iterator               = pointer;
		using const_iterator         = const_pointer;
		using reverse_iterator       = std::reverse_iterator<iterator>;
		using const_reverse_iterator = std::reverse_iterator<const_iterator>;

	   private:
		[[no_unique_address]] impl::inplace_vector_storage<T, N> storage;

		static constexpr bool trivial_copy        = N == 0 || std::is_trivially_copy_constructible_v<T>;
		static constexpr bool trivial_move        = N == 0 || std::is_trivially_move_constructible_v<T>;
		static constexpr bool trivial_destroy     = N == 0 || std::is_trivially_destructible_v<T>;
		static constexpr bool trivial_copy_assign = N == 0 || ( trivial_copy && trivial_destroy && std::is_trivially_copy_assignable_v<T> );
		static constexpr bool trivial_move_assign = N == 0 || ( trivial_move && trivial_destroy && std::is_trivially_move_assignable_v<T> );
		static constexpr bool nothrow_swap        = N == 0 || ( std::is_nothrow_swappable_v<T> && std::is_nothrow_move_constructible_v<T> );

		constexpr void truncate( size_type n ) noexcept {
			if constexpr ( N != 0 ) {
				if ( n != size() ) {
					// Keep trivial slots initialized for constexpr copies of the backing array.
					//
					if ( !std::is_trivially_destructible_v<T> || !std::is_constant_evaluated() )
						std::destroy_n( data() + n, size() - n );
					storage.length = static_cast<integral_shrink_t<N>>( n );
				}
			}
		}

		// Rolls back newly constructed elements if growing the vector throws.
		//
		struct tail_guard {
			inplace_vector& vec;
			size_type initial = vec.size();

			constexpr ~tail_guard() { vec.truncate( initial ); }
			constexpr void commit() { initial = vec.size(); }
		};

		template<typename I>
		constexpr void reserve_for( const I& first, const I& last, size_type available ) const {
			if constexpr ( N != 0 && ( std::sized_sentinel_for<I, I> || std::forward_iterator<I> ) ) {
				if ( static_cast<size_type>( std::ranges::distance( first, last ) ) > available )
					impl::inplace_vector_fail<std::bad_alloc>();
			} else if constexpr ( N != 0 && impl::inplace_vector_legacy_iterator<I, std::forward_iterator_tag> ) {
				if ( static_cast<size_type>( std::distance( first, last ) ) > available )
					impl::inplace_vector_fail<std::bad_alloc>();
			}
		}

		template<typename I, typename S>
		constexpr void append_input( I& first, const S& last ) {
			if constexpr ( N != 0 ) {
				tail_guard guard{ *this };
				while ( size() != N && first != last ) {
					unchecked_emplace_back( *first );
					++first;
				}
				guard.commit();
			}
			if ( first != last )
				impl::inplace_vector_fail<std::bad_alloc>();
		}

		template<typename I, typename S>
		constexpr void assign_input( I& first, const S& last ) {
			size_type i = 0;
			if constexpr ( N != 0 ) {
				for ( ; i != size() && first != last; ++i, ++first )
					data()[ i ] = *first;
			}
			if ( i == size() )
				append_input( first, last );
			else
				truncate( i );
		}

		template<typename... Args>
		constexpr void grow_to( size_type n, const Args&... args ) {
			if constexpr ( N != 0 ) {
				tail_guard guard{ *this };
				while ( size() < n )
					unchecked_emplace_back( args... );
				guard.commit();
			}
		}

		constexpr iterator rotate_tail( const_iterator position, size_type old_size ) {
			if constexpr ( N != 0 ) {
				auto pos = begin() + ( position - cbegin() );
				if ( pos != begin() + old_size && old_size != size() )
					std::rotate( pos, begin() + old_size, end() );
				return pos;
			} else {
				return begin();
			}
		}

	   public:
		// Construct an empty vector, or populate its storage with the requested elements.
		//
		constexpr inplace_vector() noexcept = default;
		constexpr explicit inplace_vector( size_type n ) : inplace_vector() { resize( n ); }
		constexpr inplace_vector( size_type n, const T& value ) : inplace_vector() { resize( n, value ); }
		template<impl::inplace_vector_input_iterator I>
		constexpr inplace_vector( I first, I last ) : inplace_vector() {
			reserve_for( first, last, N );
			append_input( first, last );
		}
		template<impl::inplace_vector_range<T> R>
		constexpr inplace_vector( impl::inplace_vector_from_range_t, R&& range ) : inplace_vector() {
			append_range( range );
		}
		constexpr inplace_vector( std::initializer_list<T> list ) : inplace_vector( list.begin(), list.end() ) {}

		constexpr inplace_vector( const inplace_vector& ) requires trivial_copy
		= default;
		constexpr inplace_vector( const inplace_vector& other ) noexcept( std::is_nothrow_copy_constructible_v<T> ) : inplace_vector( other.begin(), other.end() ) {}
		constexpr inplace_vector( inplace_vector&& ) requires trivial_move
		= default;
		constexpr inplace_vector( inplace_vector&& other ) noexcept( std::is_nothrow_move_constructible_v<T> ) : inplace_vector( std::make_move_iterator( other.begin() ), std::make_move_iterator( other.end() ) ) {}
		~inplace_vector() requires trivial_destroy
		= default;
		constexpr ~inplace_vector() { clear(); }

		constexpr inplace_vector& operator=( const inplace_vector& ) requires trivial_copy_assign
		= default;
		constexpr inplace_vector& operator=( const inplace_vector& other ) noexcept( std::is_nothrow_copy_assignable_v<T> && std::is_nothrow_copy_constructible_v<T> ) {
			if ( this != std::addressof( other ) )
				assign( other.begin(), other.end() );
			return *this;
		}
		constexpr inplace_vector& operator=( inplace_vector&& ) requires trivial_move_assign
		= default;
		constexpr inplace_vector& operator=( inplace_vector&& other ) noexcept( std::is_nothrow_move_assignable_v<T> && std::is_nothrow_move_constructible_v<T> ) {
			if ( this != std::addressof( other ) )
				assign( std::make_move_iterator( other.begin() ), std::make_move_iterator( other.end() ) );
			return *this;
		}
		constexpr inplace_vector& operator=( std::initializer_list<T> list ) {
			assign( list );
			return *this;
		}

		// Replace the current contents with a sequence of values.
		//
		template<impl::inplace_vector_input_iterator I>
		constexpr void assign( I first, I last ) {
			reserve_for( first, last, N );
			assign_input( first, last );
		}
		template<impl::inplace_vector_range<T> R>
		constexpr void assign_range( R&& range ) {
			if constexpr ( N != 0 && ( std::ranges::forward_range<R> || std::ranges::sized_range<R> ) )
				reserve( static_cast<size_type>( std::ranges::distance( range ) ) );
			auto first = std::ranges::begin( range );
			assign_input( first, std::ranges::end( range ) );
		}
		constexpr void assign( size_type n, const T& value ) {
			reserve( n );
			if constexpr ( N != 0 ) {
				std::fill_n( begin(), std::min( size(), n ), value );
				resize( n, value );
			}
		}
		constexpr void assign( std::initializer_list<T> list ) { assign( list.begin(), list.end() ); }

		// Iterate over the live elements.
		//
		[[nodiscard]] constexpr iterator begin() noexcept { return data(); }
		[[nodiscard]] constexpr const_iterator begin() const noexcept { return data(); }
		[[nodiscard]] constexpr iterator end() noexcept { return data() + size(); }
		[[nodiscard]] constexpr const_iterator end() const noexcept { return data() + size(); }
		[[nodiscard]] constexpr const_iterator cbegin() const noexcept { return begin(); }
		[[nodiscard]] constexpr const_iterator cend() const noexcept { return end(); }
		[[nodiscard]] constexpr reverse_iterator rbegin() noexcept { return reverse_iterator( end() ); }
		[[nodiscard]] constexpr const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator( end() ); }
		[[nodiscard]] constexpr reverse_iterator rend() noexcept { return reverse_iterator( begin() ); }
		[[nodiscard]] constexpr const_reverse_iterator rend() const noexcept { return const_reverse_iterator( begin() ); }
		[[nodiscard]] constexpr const_reverse_iterator crbegin() const noexcept { return rbegin(); }
		[[nodiscard]] constexpr const_reverse_iterator crend() const noexcept { return rend(); }

		[[nodiscard]] constexpr bool empty() const noexcept { return size() == 0; }
		[[nodiscard]] constexpr size_type size() const noexcept {
			if constexpr ( N == 0 )
				return 0;
			else
				return storage.length;
		}
		[[nodiscard]] static constexpr size_type max_size() noexcept { return N; }
		[[nodiscard]] static constexpr size_type capacity() noexcept { return N; }

		// Change the number of live elements without changing capacity.
		//
		constexpr void resize( size_type n ) {
			reserve( n );
			if ( n < size() )
				truncate( n );
			else
				grow_to( n );
		}
		constexpr void resize( size_type n, const T& value ) {
			reserve( n );
			if ( n < size() )
				truncate( n );
			else
				grow_to( n, value );
		}
		static constexpr void reserve( size_type n ) {
			if ( n > N )
				impl::inplace_vector_fail<std::bad_alloc>();
		}
		static constexpr void shrink_to_fit() {}

		[[nodiscard]] constexpr reference operator[]( size_type i ) { return data()[ i ]; }
		[[nodiscard]] constexpr const_reference operator[]( size_type i ) const { return data()[ i ]; }
		[[nodiscard]] constexpr reference at( size_type i ) {
			if ( i >= size() )
				impl::inplace_vector_fail<std::out_of_range>();
			return ( *this )[ i ];
		}
		[[nodiscard]] constexpr const_reference at( size_type i ) const {
			if ( i >= size() )
				impl::inplace_vector_fail<std::out_of_range>();
			return ( *this )[ i ];
		}
		[[nodiscard]] constexpr reference front() { return ( *this )[ 0 ]; }
		[[nodiscard]] constexpr const_reference front() const { return ( *this )[ 0 ]; }
		[[nodiscard]] constexpr reference back() { return ( *this )[ size() - 1 ]; }
		[[nodiscard]] constexpr const_reference back() const { return ( *this )[ size() - 1 ]; }
		[[nodiscard]] constexpr pointer data() noexcept { return storage.data(); }
		[[nodiscard]] constexpr const_pointer data() const noexcept { return storage.data(); }

		// Append one element, throwing if capacity is exhausted.
		//
		template<typename... Args>
		constexpr reference emplace_back( Args&&... args ) {
			if ( size() == N )
				impl::inplace_vector_fail<std::bad_alloc>();
			return unchecked_emplace_back( std::forward<Args>( args )... );
		}
		constexpr reference push_back( const T& value ) { return emplace_back( value ); }
		constexpr reference push_back( T&& value ) { return emplace_back( std::move( value ) ); }

		// Append a sequence of elements while preserving the original prefix.
		//
		template<impl::inplace_vector_range<T> R>
		constexpr void append_range( R&& range ) {
			if constexpr ( N != 0 && ( std::ranges::forward_range<R> || std::ranges::sized_range<R> ) ) {
				if ( static_cast<size_type>( std::ranges::distance( range ) ) > N - size() )
					impl::inplace_vector_fail<std::bad_alloc>();
			}
			auto first = std::ranges::begin( range );
			append_input( first, std::ranges::end( range ) );
		}
		constexpr void pop_back() {
			if constexpr ( N == 0 )
				unreachable();
			else
				truncate( size() - 1 );
		}

		// Append one element, returning an empty result if capacity is exhausted.
		//
		template<typename... Args>
		constexpr impl::inplace_vector_ref<T> try_emplace_back( Args&&... args ) {
			if constexpr ( N != 0 ) {
				if ( size() != N )
					return impl::inplace_vector_ref<T>( std::in_place, unchecked_emplace_back( std::forward<Args>( args )... ) );
			}
			return std::nullopt;
		}
		constexpr impl::inplace_vector_ref<T> try_push_back( const T& value ) { return try_emplace_back( value ); }
		constexpr impl::inplace_vector_ref<T> try_push_back( T&& value ) { return try_emplace_back( std::move( value ) ); }

		// Append one element when there is spare capacity.
		//
		template<typename... Args>
		constexpr reference unchecked_emplace_back( Args&&... args ) {
			if constexpr ( N == 0 ) {
				unreachable();
			} else {
				auto* result = std::construct_at( end(), std::forward<Args>( args )... );
				++storage.length;
				return *result;
			}
		}
		constexpr reference unchecked_push_back( const T& value ) { return unchecked_emplace_back( value ); }
		constexpr reference unchecked_push_back( T&& value ) { return unchecked_emplace_back( std::move( value ) ); }

		// Insert before the requested position and return the first inserted position.
		//
		template<typename... Args>
		constexpr iterator emplace( const_iterator position, Args&&... args ) {
			auto old_size = size();
			emplace_back( std::forward<Args>( args )... );
			return rotate_tail( position, old_size );
		}
		constexpr iterator insert( const_iterator position, const T& value ) { return emplace( position, value ); }
		constexpr iterator insert( const_iterator position, T&& value ) { return emplace( position, std::move( value ) ); }
		constexpr iterator insert( const_iterator position, size_type count, const T& value ) {
			auto old_size = size();
			if ( count > N - old_size )
				impl::inplace_vector_fail<std::bad_alloc>();
			grow_to( old_size + count, value );
			return rotate_tail( position, old_size );
		}
		template<impl::inplace_vector_input_iterator I>
		constexpr iterator insert( const_iterator position, I first, I last ) {
			auto old_size = size();
			reserve_for( first, last, N - old_size );
			append_input( first, last );
			return rotate_tail( position, old_size );
		}
		template<impl::inplace_vector_range<T> R>
		constexpr iterator insert_range( const_iterator position, R&& range ) {
			auto old_size = size();
			if constexpr ( N != 0 && ( std::ranges::forward_range<R> || std::ranges::sized_range<R> ) ) {
				auto n = static_cast<size_type>( std::ranges::distance( range ) );
				if ( n > N - old_size )
					impl::inplace_vector_fail<std::bad_alloc>();
				auto pos = begin() + ( position - cbegin() );
				if ( n == 0 )
					return pos;

				auto old_end = end();
				auto after   = static_cast<size_type>( old_end - pos );
				auto first   = std::ranges::begin( range );
				auto last    = std::ranges::end( range );
				if ( n <= after ) {
					auto tail = std::make_move_iterator( old_end - n );
					append_input( tail, std::make_move_iterator( old_end ) );
					std::move_backward( pos, old_end - n, old_end );
				} else if constexpr ( std::ranges::forward_range<R> ) {
					auto split = std::ranges::next( first, static_cast<std::ranges::range_difference_t<R>>( after ) );
					append_input( split, last );
					auto tail = std::make_move_iterator( pos );
					append_input( tail, std::make_move_iterator( old_end ) );
				} else {
					append_input( first, last );
					return rotate_tail( position, old_size );
				}

				for ( auto out = pos, stop = pos + std::min( n, after ); out != stop; ++out, ++first )
					*out = *first;
				return pos;
			} else {
				append_range( range );
				return rotate_tail( position, old_size );
			}
		}
		constexpr iterator insert( const_iterator position, std::initializer_list<T> list ) { return insert( position, list.begin(), list.end() ); }

		// Erase elements and return the first position after the erased range.
		//
		constexpr iterator erase( const_iterator position ) { return erase( position, position + 1 ); }
		constexpr iterator erase( const_iterator first, const_iterator last ) {
			if constexpr ( N != 0 ) {
				auto pos = begin() + ( first - cbegin() );
				if ( first != last ) {
					auto remaining = std::move( pos + ( last - first ), end(), pos );
					truncate( static_cast<size_type>( remaining - begin() ) );
				}
				return pos;
			} else {
				return begin();
			}
		}

		// Exchange live elements without allocating.
		//
		constexpr void swap( inplace_vector& other ) noexcept( nothrow_swap ) {
			if constexpr ( N != 0 ) {
				if ( this == std::addressof( other ) )
					return;
				auto* shorter = this;
				auto* longer  = std::addressof( other );
				if ( shorter->size() > longer->size() )
					std::swap( shorter, longer );
				auto common = shorter->size();
				tail_guard guard{ *shorter };
				for ( auto p = longer->begin() + common; p != longer->end(); ++p )
					shorter->unchecked_emplace_back( std::move_if_noexcept( *p ) );
				guard.commit();
				longer->truncate( common );
				for ( size_type i = 0; i != common; ++i ) {
					using std::swap;
					swap( ( *this )[ i ], other[ i ] );
				}
			}
		}
		constexpr void clear() noexcept { truncate( 0 ); }

		friend constexpr bool operator==( const inplace_vector& a, const inplace_vector& b ) {
			if constexpr ( N == 0 )
				return true;
			else
				return std::equal( a.begin(), a.end(), b.begin(), b.end() );
		}
		friend constexpr auto operator<=>( const inplace_vector& a, const inplace_vector& b ) requires requires( const T& value ) {
			{ value < value } -> std::convertible_to<bool>;
			{ !( value < value ) } -> std::convertible_to<bool>;
		}
		{
			if constexpr ( N == 0 ) {
				return std::strong_ordering::equal;
			} else {
				return std::lexicographical_compare_three_way( a.begin(), a.end(), b.begin(), b.end(), []( const T& x, const T& y ) {
					if constexpr ( std::three_way_comparable<T> )
						return x <=> y;
					else if ( x < y )
						return std::weak_ordering::less;
					else if ( y < x )
						return std::weak_ordering::greater;
					else
						return std::weak_ordering::equivalent;
				} );
			}
		}
		friend constexpr void swap( inplace_vector& a, inplace_vector& b ) noexcept( nothrow_swap ) { a.swap( b ); }
	};

	// Erase all elements matching the predicate and return their count.
	//
	template<typename T, size_t N, typename Predicate>
	constexpr size_t erase_if( inplace_vector<T, N>& vec, Predicate pred ) {
		if constexpr ( N == 0 ) {
			return 0;
		} else {
			auto last  = std::remove_if( vec.begin(), vec.end(), std::ref( pred ) );
			auto count = static_cast<size_t>( vec.end() - last );
			vec.erase( last, vec.end() );
			return count;
		}
	}

	// Erase all elements equal to the value and return their count.
	//
	template<typename T, size_t N, typename U = T>
	constexpr size_t erase( inplace_vector<T, N>& vec, const U& value ) {
		return xstd::erase_if( vec, [ & ]( const auto& item ) { return item == value; } );
	}
#endif
}
