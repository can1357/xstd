#pragma once
#include <cassert>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>
#include <version>

namespace xstd {
#if defined( __cpp_lib_constant_wrapper )
	using std::constant_wrapper;
	using std::cw;
#else
	// Carries a compile-time value for the constant target constructors.
	//
	template<auto Value, typename T = std::remove_cvref_t<decltype( Value )>>
	struct constant_wrapper {
		static_assert( std::is_same_v<T, decltype( Value )> );
		static constexpr decltype( ( Value ) ) value = ( Value );
		using type                                   = constant_wrapper;
		using value_type                             = T;

		constexpr operator decltype( value )() const noexcept { return value; }
	};

	template<auto Value>
	inline constexpr auto cw = constant_wrapper<Value>{};
#endif

#if defined( __cpp_lib_function_ref )
	using std::function_ref;
#else
	// Non-owning callable reference; the target must outlive invocations.
	//
	template<typename... Signature>
	class function_ref;

	namespace impl {
		template<typename T> using funcref_mutable = T;
		template<typename T> using funcref_const   = const T;

		template<typename T> inline constexpr bool funcref_constant                                         = false;
		template<auto Value, typename T> inline constexpr bool funcref_constant<constant_wrapper<Value, T>> = true;

		template<typename Self, template<typename> typename Cv, bool Noexcept, typename R, typename... Args>
		class function_ref_storage {
			// Object and function pointers need not share a representation.
			//
			union context {
				const volatile void* object;
				void ( *function )();
			};
			context target;
			R ( *thunk )( context, Args&&... ) noexcept( Noexcept );

			template<typename... F>
			static constexpr bool invocable = std::conditional_t<Noexcept, std::is_nothrow_invocable_r<R, F..., Args...>, std::is_invocable_r<R, F..., Args...>>::value;

			template<typename F, typename... A>
			static R invoke( F&& f, A&&... args ) noexcept( Noexcept ) {
				if constexpr ( std::is_void_v<R> ) {
					std::invoke( std::forward<F>( f ), std::forward<A>( args )... );
				} else {
					return std::invoke( std::forward<F>( f ), std::forward<A>( args )... );
				}
			}

			template<typename T>
			static constexpr context erase( T* p ) noexcept {
				if constexpr ( std::is_function_v<T> ) {
					return { .function = reinterpret_cast<void ( * )()>( p ) };
				} else {
					return { .object = p };
				}
			}

			template<typename T>
			static T* restore( context ctx ) noexcept {
				if constexpr ( std::is_function_v<T> ) {
					return reinterpret_cast<T*>( ctx.function );
				} else {
					return const_cast<T*>( static_cast<const volatile T*>( ctx.object ) );
				}
			}

			template<auto Value, typename T>
			static constexpr void check_target() noexcept {
				if constexpr ( std::is_pointer_v<T> || std::is_member_pointer_v<T> ) {
					static_assert( Value != nullptr );
				}
			}

		   protected:
			R call( Args&&... args ) const noexcept( Noexcept ) { return thunk( target, std::forward<Args>( args )... ); }

		   public:
			// Bind a function pointer by value.
			//
			template<typename F> requires ( std::is_function_v<F> && invocable<F*> )
			function_ref_storage( F* f ) noexcept
				: target{ .function = reinterpret_cast<void ( * )()>( f ) }, thunk( []( context ctx, Args&&... args ) noexcept( Noexcept ) -> R { return invoke( reinterpret_cast<F*>( ctx.function ), std::forward<Args>( args )... ); } ) {
				assert( f != nullptr );
			}

			// Bind a callable object without copying it.
			//
			template<typename F, typename T = std::remove_reference_t<F>>
			requires ( !std::is_same_v<std::remove_cv_t<T>, Self> && !std::is_function_v<T> && !std::is_member_pointer_v<T> && invocable<Cv<T>&> )
			constexpr function_ref_storage( F&& f ) noexcept
				: target{ .object = std::addressof( f ) }, thunk( []( context ctx, Args&&... args ) noexcept( Noexcept ) -> R { return invoke( *restore<Cv<T>>( ctx ), std::forward<Args>( args )... ); } ) {}

			// Bind a compile-time target without storing a pointer to it.
			//
			template<auto Value, typename T> requires ( invocable<const T&> )
			constexpr function_ref_storage( constant_wrapper<Value, T> ) noexcept : target{ .object = nullptr }, thunk( []( context, Args&&... args ) noexcept( Noexcept ) -> R { return invoke( Value, std::forward<Args>( args )... ); } ) {
				check_target<Value, T>();
				if constexpr ( sizeof...( Args ) != 0 ) {
					static_assert( !requires { typename constant_wrapper<std::invoke( Value, std::remove_cvref_t<Args>::value... )>; } );
				}
			}

			// Bind a compile-time target with its first argument stored by reference.
			//
			template<auto Value, typename T, typename U>
			requires ( std::is_lvalue_reference_v<U> && invocable<const T&, Cv<std::remove_reference_t<U>>&> )
			constexpr function_ref_storage( constant_wrapper<Value, T>, U&& obj ) noexcept
				: target( erase( std::addressof( obj ) ) ), thunk( []( context ctx, Args&&... args ) noexcept( Noexcept ) -> R { return invoke( Value, *restore<Cv<std::remove_reference_t<U>>>( ctx ), std::forward<Args>( args )... ); } ) {
				check_target<Value, T>();
			}

			// Bind a compile-time target with its first argument stored as a pointer.
			//
			template<auto Value, typename T, typename U> requires ( invocable<const T&, Cv<U>*> )
			constexpr function_ref_storage( constant_wrapper<Value, T>, Cv<U>* obj ) noexcept
				: target( erase( obj ) ), thunk( []( context ctx, Args&&... args ) noexcept( Noexcept ) -> R { return invoke( Value, restore<Cv<U>>( ctx ), std::forward<Args>( args )... ); } ) {
				check_target<Value, T>();
				if constexpr ( std::is_member_pointer_v<T> ) {
					assert( obj != nullptr );
				}
			}
		};

		template<typename F> struct funcref_bound_signature;
		template<bool N, typename R, typename First, typename... A>
		struct funcref_bound_signature<R ( * )( First, A... ) noexcept( N )> {
			using type = R( A... ) noexcept( N );
		};

		template<bool N, typename R, typename C, typename... A>
		struct funcref_bound_signature<R ( C::* )( A... ) noexcept( N )> {
			using type = R( A... ) noexcept( N );
		};
		template<bool N, typename R, typename C, typename... A>
		struct funcref_bound_signature<R ( C::* )( A... ) const noexcept( N )> : funcref_bound_signature<R ( C::* )( A... ) noexcept( N )> {};
		template<bool N, typename R, typename C, typename... A>
		struct funcref_bound_signature<R ( C::* )( A... ) & noexcept( N )> : funcref_bound_signature<R ( C::* )( A... ) noexcept( N )> {};
		template<bool N, typename R, typename C, typename... A>
		struct funcref_bound_signature<R ( C::* )( A... ) const & noexcept( N )> : funcref_bound_signature<R ( C::* )( A... ) noexcept( N )> {};
	}

	template<bool N, typename R, typename... A>
	class function_ref<R( A... ) noexcept( N )> : private impl::function_ref_storage<function_ref<R( A... ) noexcept( N )>, impl::funcref_mutable, N, R, A...> {
		using storage = impl::function_ref_storage<function_ref, impl::funcref_mutable, N, R, A...>;

	   public:
		using storage::storage;
		constexpr function_ref( const function_ref& ) noexcept            = default;
		constexpr function_ref& operator=( const function_ref& ) noexcept = default;
		template<typename T> requires ( !std::is_same_v<T, function_ref> && !std::is_pointer_v<T> && !impl::funcref_constant<T> )
		function_ref& operator=( T ) = delete;
		R operator()( A... args ) const noexcept( N ) { return this->call( std::forward<A>( args )... ); }
	};

	template<bool N, typename R, typename... A>
	class function_ref<R( A... ) const noexcept( N )> : private impl::function_ref_storage<function_ref<R( A... ) const noexcept( N )>, impl::funcref_const, N, R, A...> {
		using storage = impl::function_ref_storage<function_ref, impl::funcref_const, N, R, A...>;

	   public:
		using storage::storage;
		constexpr function_ref( const function_ref& ) noexcept            = default;
		constexpr function_ref& operator=( const function_ref& ) noexcept = default;
		template<typename T> requires ( !std::is_same_v<T, function_ref> && !std::is_pointer_v<T> && !impl::funcref_constant<T> )
		function_ref& operator=( T ) = delete;
		R operator()( A... args ) const noexcept( N ) { return this->call( std::forward<A>( args )... ); }
	};

	namespace impl {
		template<typename F, typename T>
		consteval auto funcref_bound_signature_ptr() {
			if constexpr ( std::is_member_object_pointer_v<F> ) {
				if constexpr ( std::is_invocable_v<F, T&> ) {
					return static_cast<std::invoke_result_t<F, T&> ( * )() noexcept>( nullptr );
				}
			} else if constexpr ( requires { typename funcref_bound_signature<F>::type; } ) {
				return static_cast<typename funcref_bound_signature<F>::type*>( nullptr );
			}
		}
	}

	template<typename F> requires ( std::is_function_v<F> )
	function_ref( F* ) -> function_ref<F>;

	template<auto Value, typename F> requires ( std::is_function_v<std::remove_pointer_t<F>> )
	function_ref( constant_wrapper<Value, F> ) -> function_ref<std::remove_pointer_t<F>>;

	template<auto Value, typename F, typename T, typename P = decltype( impl::funcref_bound_signature_ptr<F, T>() )>
	requires ( !std::is_void_v<P> )
	function_ref( constant_wrapper<Value, F>, T&& ) -> function_ref<std::remove_pointer_t<P>>;
#endif
}
