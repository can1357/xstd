#pragma once
#include "intrinsics.hpp"
#include <type_traits>
#include <optional>
#include <cstdint>
#include <cstring>
#include <array>
#include <span>
#include <tuple>
#include <string>
#include <atomic>
#include <vector>
#include <chrono>
#include <utility>
#include <memory>
#include <algorithm>
#include <variant>
#include <bit>
#include <string_view>
#include <functional>
#include <ranges>
#include <initializer_list>
#include <version>
#if defined( __cpp_lib_inplace_vector )
	#include <inplace_vector>
#endif

// [[Configuration]]
// XSTD_VECTOR_EXT: Enables compiler support for vector extensions.
//
#ifndef XSTD_VECTOR_EXT
	#define XSTD_VECTOR_EXT __has_builtin( __builtin_convertvector )
#endif

namespace xstd {
	// Comparison:
	template<typename T> concept Void             = std::is_void_v<T>;
	template<typename T> concept NonVoid          = !std::is_void_v<T>;
	template<typename A, typename B> concept Same = std::is_same_v<A, B>;
	// Classification:
	template<typename T> concept Enum            = std::is_enum_v<T>;
	template<typename T> concept Class           = std::is_class_v<T>;
	template<typename T> concept Union           = std::is_union_v<T>;
	template<typename T> concept Pointer         = std::is_pointer_v<T>;
	template<typename T> concept Aggregate       = std::is_aggregate_v<T>;
	template<typename T> concept Array           = std::is_array_v<T>;
	template<typename T> concept MemberReference = std::is_member_object_pointer_v<T>;
	template<typename T> concept MemberFunction  = std::is_member_function_pointer_v<T>;
	template<typename T> concept MemberPointer   = std::is_member_pointer_v<T>;
	// Qualifiers:
	template<typename T> concept Const       = std::is_const_v<T>;
	template<typename T> concept Mutable     = !std::is_const_v<T>;
	template<typename T> concept Volatile    = std::is_volatile_v<T>;
	template<typename T> concept Reference   = std::is_reference_v<T>;
	template<typename T> concept LvReference = std::is_lvalue_reference_v<T>;
	template<typename T> concept RvReference = std::is_rvalue_reference_v<T>;
	// Arithmetic:
	template<typename T> concept Signed        = std::is_signed_v<T>;
	template<typename T> concept Unsigned      = std::is_unsigned_v<T>;
	template<typename T> concept Integral      = std::is_integral_v<T>;
	template<typename T> concept Arithmetic    = std::is_arithmetic_v<T>;
	template<typename T> concept FloatingPoint = std::is_floating_point_v<T>;
	// User-type:
	template<typename T> concept Trivial                                = std::is_trivial_v<T>;
	template<typename T> concept Final                                  = std::is_final_v<T>;
	template<typename T> concept Empty                                  = std::is_empty_v<T>;
	template<typename T> concept Fundamental                            = std::is_fundamental_v<T>;
	template<typename T> concept Polymorphic                            = std::is_polymorphic_v<T>;
	template<typename T> concept HasVirtualDestructor                   = std::has_virtual_destructor_v<T>;
	template<typename T> concept TriviallyCopyable                      = std::is_trivially_copyable_v<T>;
	template<typename T> concept TriviallyDestructable                  = std::is_trivially_destructible_v<T>;
	template<typename B, typename T> concept HasBase                    = std::is_base_of_v<B, T>;
	template<typename S, typename D> concept Convertible                = std::is_convertible_v<S, D>;
	template<typename S, typename D> concept Assignable                 = std::is_assignable_v<S, D>;
	template<typename S, typename D> concept TriviallyAssignable        = std::is_trivially_assignable_v<S, D>;
	template<typename T, typename... Tx> concept Constructible          = std::is_constructible_v<T, Tx...>;
	template<typename T, typename... Tx> concept TriviallyConstructible = std::is_trivially_constructible_v<T, Tx...>;
	template<typename T> concept Destructable                           = std::is_destructible_v<T>;
	// Compound traits:
	template<typename T> concept DefaultConstructible          = Constructible<T>;
	template<typename T> concept TriviallyDefaultConstructible = TriviallyConstructible<T>;
	template<typename T> concept MoveConstructible             = Constructible<T, T>;
	template<typename T> concept CopyConstructible             = Constructible<T, const T&>;
	template<typename T> concept TriviallyMoveConstructible    = TriviallyConstructible<T, T>;
	template<typename T> concept TriviallyCopyConstructible    = TriviallyConstructible<T, const T&>;
	template<typename T> concept MoveAssignable                = Assignable<T&, T>;
	template<typename T> concept CopyAssignable                = Assignable<T&, const T&>;
	template<typename T> concept TriviallyMoveAssignable       = TriviallyAssignable<T&, T>;
	template<typename T> concept TriviallyCopyAssignable       = TriviallyAssignable<T&, const T&>;

	// Type/value namers.
	//
	namespace impl {
#if HAS_REFLECTION
		// Names a reflected entity; display_string_of yields a NUL-terminated string with static storage.
		//
		template<std::meta::info R>
		struct namer {
			static constexpr std::string_view name = std::meta::display_string_of( R );
			inline _CONSTEVAL operator std::string_view() const { return name; }
			inline _CONSTEVAL operator const char*() const { return name.data(); }
		};
		template<typename T> using type_namer = namer<^^T>;
		template<auto V> using value_namer    = namer<std::meta::reflect_constant( V )>;
#else
		template<typename T>
		struct type_namer {
			template<typename __id__ = T>
			static _CONSTEVAL std::string_view _fid_() {
				auto [ sig, begin, delta, end ] = std::tuple{
	#if GNU_COMPILER
					std::string_view{ __PRETTY_FUNCTION__ }, std::string_view{ "__id__" }, +3, "];"
	#else
					std::string_view{ __FUNCSIG__ }, std::string_view{ "_fid_" }, +1, ">"
	#endif
				};

				// Find the beginning of the name.
				//
				size_t f = sig.size();
				while ( sig.substr( --f, begin.size() ).compare( begin ) != 0 )
					if ( f == 0 )
						return "";
				f += begin.size() + delta;

				// Find the end of the string.
				//
				auto l = sig.find_first_of( end, f );
				if ( l == std::string::npos )
					return "";

				// Return the value.
				//
				return sig.substr( f, l - f );
			}

			static constexpr auto name = []() {
				constexpr std::string_view view          = type_namer<T>::_fid_<T>();
				std::array<char, view.length() + 1> data = {};
				std::copy( view.begin(), view.end(), data.data() );
				return data;
			}();
			inline _CONSTEVAL operator std::string_view() const { return { &name[ 0 ], &name[ name.size() - 1 ] }; }
			inline _CONSTEVAL operator const char*() const { return &name[ 0 ]; }
		};
		template<auto V>
		struct value_namer {
			template<auto __id__ = V>
			static _CONSTEVAL std::string_view _fid_() {
				auto [ sig, begin, delta, end ] = std::tuple{
	#if GNU_COMPILER
					std::string_view{ __PRETTY_FUNCTION__ }, std::string_view{ "__id__" }, +3, "];"
	#else
					std::string_view{ __FUNCSIG__ }, std::string_view{ "_fid_" }, +1, ">"
	#endif
				};

				// Find the beginning of the name.
				//
				size_t f = sig.size();
				while ( sig.substr( --f, begin.size() ).compare( begin ) != 0 )
					if ( f == 0 )
						return "";
				f += begin.size() + delta;

				// Find the end of the string.
				//
				auto l = sig.find_first_of( end, f );
				if ( l == std::string::npos )
					return "";

				// Return the value.
				//
				return sig.substr( f, l - f );
			}

			static constexpr auto name = []() {
				constexpr std::string_view view          = value_namer<V>::_fid_<V>();
				std::array<char, view.length() + 1> data = {};
				std::copy( view.begin(), view.end(), data.data() );
				return data;
			}();
			inline _CONSTEVAL operator std::string_view() const { return { &name[ 0 ], &name[ name.size() - 1 ] }; }
			inline _CONSTEVAL operator const char*() const { return &name[ 0 ]; }
		};
#endif

		static _CONSTEVAL size_t ctti_hash( const char* sig ) {
			size_t tmp = 0xdb88df354763d75f;
			while ( *sig ) {
				tmp ^= *sig++;
				tmp *= 0x100000001B3;
			}
			return tmp;
		}
	};

	// Type tag.
	//
	template<typename T>
	struct type_tag {
		using type = T;

		// Returns a 64-bit hash that can be used to identify the type.
		//
		template<typename t = T> static _CONSTEVAL size_t hash() { return std::integral_constant<size_t, impl::ctti_hash( FUNCTION_NAME )>{}; }

		// Returns the name of the type.
		//
		template<auto C = 0> static _CONSTEVAL std::string_view to_string() { return impl::type_namer<T>{}; }
		template<auto C = 0> static _CONSTEVAL const char* c_str() { return impl::type_namer<T>{}; }
	};

	// Constant tag.
	//
	template<auto V>
	struct const_tag {
		using value_type                  = decltype( V );
		static constexpr value_type value = V;
		constexpr operator value_type() const noexcept { return value; }

		// Returns a 64-bit hash that can be used to identify the value.
		//
		template<auto v = V> static _CONSTEVAL size_t hash() { return std::integral_constant<size_t, impl::ctti_hash( FUNCTION_NAME )>{}; }

		// Returns the name of the value.
		//
		template<auto C = 0> static _CONSTEVAL std::string_view to_string() { return impl::value_namer<V>{}; }
		template<auto C = 0> static _CONSTEVAL const char* c_str() { return impl::value_namer<V>{}; }
	};

	// String literal.
	//
	template<size_t N>
	struct string_literal {
		char value[ N ]{};
		constexpr string_literal( const char ( &str )[ N ] ) { std::copy_n( str, N, value ); }

		// Observers.
		//
		inline constexpr const char* c_str() const { return &value[ 0 ]; }
		inline constexpr const char* data() const { return c_str(); }
		inline constexpr std::string_view get() const { return { c_str(), c_str() + size() }; }
		inline constexpr size_t size() const { return N - 1; }
		inline constexpr size_t length() const { return size(); }
		inline constexpr bool empty() const { return size() == 0; }
		inline constexpr const char& operator[]( size_t n ) const { return c_str()[ n ]; }
		inline constexpr auto begin() const { return get().begin(); }
		inline constexpr auto end() const { return get().end(); }
		inline std::string to_string() const { return c_str(); }

		// Decay to string view.
		//
		inline constexpr operator std::string_view() const { return get(); }
	};
	template<size_t N>
	struct wstring_literal {
		wchar_t value[ N ]{};
		constexpr wstring_literal( const wchar_t ( &str )[ N ] ) { std::copy_n( str, N, value ); }

		// Observers.
		//
		inline constexpr const wchar_t* c_str() const { return &value[ 0 ]; }
		inline constexpr const wchar_t* data() const { return c_str(); }
		inline constexpr std::wstring_view get() const { return { c_str(), c_str() + size() }; }
		inline constexpr size_t size() const { return N - 1; }
		inline constexpr size_t length() const { return size(); }
		inline constexpr bool empty() const { return size() == 0; }
		inline constexpr const wchar_t& operator[]( size_t n ) const { return c_str()[ n ]; }
		inline constexpr auto begin() const { return get().begin(); }
		inline constexpr auto end() const { return get().end(); }
		inline std::wstring to_string() const { return c_str(); }

		// Decay to string view.
		//
		inline constexpr operator std::wstring_view() const { return get(); }
	};

	// Float literal for template argument.
	//
	struct float_literal {
		float value;
		constexpr float_literal( float value ) : value( value ) {}

		// Decay to float.
		//
		inline constexpr operator float() const { return value; }
	};
	struct double_literal {
		double value;
		constexpr double_literal( double value ) : value( value ) {}

		// Decay to float.
		//
		inline constexpr operator double() const { return value; }
	};

	// Function literal.
	//
	namespace impl {
		template<auto V, typename T>
		struct to_lambda {};
		template<auto V, typename R, typename... A>
		struct to_lambda<V, R ( * )( A... )> {
			inline constexpr R operator()( A... args ) const noexcept( noexcept( V( std::declval<A>()... ) ) ) { return V( std::forward<A>( args )... ); }
		};
	};
	template<auto F>
	inline constexpr impl::to_lambda<F, decltype( F )> to_lambda() noexcept {
		return {};
	};

	// Standard container traits based on checks for specialization.
	//
#if defined( __cpp_lib_inplace_vector )
	template<typename T, size_t N>
	using inplace_vector = std::inplace_vector<T, N>;
#else
	template<typename T, size_t N>
	class inplace_vector;
#endif

	template<template<typename...> typename Tmp, typename>
	static constexpr bool is_specialization_v = false;
	template<template<typename...> typename Tmp, typename... Tx>
	static constexpr bool is_specialization_v<Tmp, Tmp<Tx...>> = true;
	template<template<typename, size_t> typename Tmp, typename>
	static constexpr bool is_tn_specialization_v = false;
	template<template<typename, size_t> typename Tmp, typename T, size_t N>
	static constexpr bool is_tn_specialization_v<Tmp, Tmp<T, N>> = true;

	template<typename T> concept Atomic          = is_specialization_v<std::atomic, T>;
	template<typename T> concept AtomicRef       = is_specialization_v<std::atomic_ref, T>;
	template<typename T> concept Duration        = is_specialization_v<std::chrono::duration, T>;
	template<typename T> concept Timestamp       = is_specialization_v<std::chrono::time_point, T>;
	template<typename T> concept Variant         = is_specialization_v<std::variant, T>;
	template<typename T> concept Tuple           = is_specialization_v<std::tuple, T> || is_specialization_v<std::pair, T>;
	template<typename T> concept Optional        = is_specialization_v<std::optional, T>;
	template<typename T> concept InplaceVector   = is_tn_specialization_v<inplace_vector, T>;
	template<typename T> concept StdSpan         = is_tn_specialization_v<std::span, T>;
	template<typename T> concept StdArray        = is_tn_specialization_v<std::array, T>;
	template<typename T> concept StdVector       = is_specialization_v<std::vector, T>;
	template<typename T> concept StdString       = is_specialization_v<std::basic_string, T>;
	template<typename T> concept StdStringView   = is_specialization_v<std::basic_string_view, T>;
	template<typename T> concept InitializerList = is_specialization_v<std::initializer_list, T>;

	// Checks if the given lambda can be evaluated in compile time.
	//
	template<typename F, std::enable_if_t<( F{}(), true ), int> = 0>
	static constexpr bool is_constexpr( F ) {
		return true;
	}
	static constexpr bool is_constexpr( ... ) { return false; }

	// Common concepts.
	//
	template<typename T> concept Dereferencable                   = Pointer<std::decay_t<T>> || requires( T&& x ) { x.operator*(); };
	template<typename T> concept MemberPointable                  = Pointer<std::decay_t<T>> || requires( T&& x ) { x.operator->(); };
	template<typename T> concept PointerLike                      = MemberPointable<T> && Dereferencable<T>;
	template<typename T> concept Complete                         = requires( T x ) { sizeof( T ) != 0; };
	template<typename From, typename To> concept Castable         = requires( From&& x ) { ( To ) x; };
	template<typename T> concept PreIncrementable                 = requires( T&& x ) { ++x; };
	template<typename T> concept PostIncrementable                = requires( T&& x ) { x++; };
	template<typename T> concept PreDecrementable                 = requires( T&& x ) { --x; };
	template<typename T> concept PostDecrementable                = requires( T&& x ) { x--; };
	template<typename T, typename O> concept Subtractable         = requires( T&& x, O&& y ) { x - y; };
	template<typename T, typename O> concept Addable              = requires( T&& x, O&& y ) { x + y; };
	template<typename T, typename O> concept Multipliable         = requires( T&& x, O&& y ) { x * y; };
	template<typename T, typename O> concept Divisible            = requires( T&& x, O&& y ) { x / y; };
	template<typename T, typename O> concept Modable              = requires( T&& x, O&& y ) { x % y; };
	template<typename T, typename O> concept LeftShiftable        = requires( T&& x, O&& y ) { x << y; };
	template<typename T, typename O> concept RightShiftable       = requires( T&& x, O&& y ) { x >> y; };
	template<typename T, typename O> concept Andable              = requires( T&& x, O&& y ) { x & y; };
	template<typename T, typename O> concept Orable               = requires( T&& x, O&& y ) { x | y; };
	template<typename T, typename O> concept Xorable              = requires( T&& x, O&& y ) { x ^ y; };
	template<typename T, typename O> concept ThreeWayComparable   = requires( T&& a, O&& b ) { a <=> b; };
	template<typename T, typename O> concept LessEqualComparable  = requires( T&& a, O&& b ) { a <= b; };
	template<typename T, typename O> concept LessComparable       = requires( T&& a, O&& b ) { a < b; };
	template<typename T, typename O> concept EqualComparable      = requires( T&& a, O&& b ) { a == b; };
	template<typename T, typename O> concept NotEqualComparable   = requires( T&& a, O&& b ) { a != b; };
	template<typename T, typename O> concept GreatComparable      = requires( T&& a, O&& b ) { a > b; };
	template<typename T, typename O> concept GreatEqualComparable = requires( T&& a, O&& b ) { a >= b; };

	template<Integral T1, Integral T2> requires ( Signed<T1> == Signed<T2> )
	using integral_max_t = std::conditional_t<( sizeof( T1 ) > sizeof( T2 ) ), T1, T2>;
	template<FloatingPoint T1, FloatingPoint T2>
	using floating_max_t = std::conditional_t<( sizeof( T1 ) > sizeof( T2 ) ), T1, T2>;
	template<Integral T1, Integral T2> requires ( Signed<T1> == Signed<T2> )
	using integral_min_t = std::conditional_t<( sizeof( T1 ) < sizeof( T2 ) ), T1, T2>;
	template<FloatingPoint T1, FloatingPoint T2>
	using floating_min_t = std::conditional_t<( sizeof( T1 ) < sizeof( T2 ) ), T1, T2>;

	// Function traits.
	//
	template<typename F>
	struct function_traits {
		static constexpr bool is_valid  = false;
		static constexpr bool is_vararg = false;
		static constexpr bool is_lambda = false;
	};

#if HAS_REFLECTION
	namespace impl {
		template<typename T>
		struct function_pointer_parts;

		template<typename F>
		struct function_pointer_parts<F*> {
			using signature = F;
			using owner     = void;
		};
		template<typename F, typename C>
		struct function_pointer_parts<F C::*> {
			using signature = F;
			using owner     = C;
		};

		template<typename F>
		concept ReflectedFunctionPointer = ( MemberFunction<F> || ( std::is_pointer_v<F> && std::is_function_v<std::remove_pointer_t<F>> ) ) &&
										   ( !std::meta::is_noexcept( ^^typename function_pointer_parts<F>::signature ) && !std::meta::is_volatile( ^^typename function_pointer_parts<F>::signature ) &&
											 !std::meta::is_lvalue_reference_qualified( ^^typename function_pointer_parts<F>::signature ) && !std::meta::is_rvalue_reference_qualified( ^^typename function_pointer_parts<F>::signature ) );

		template<typename Owner, typename R, typename... Args>
		struct reflected_function_forms {
			using fixed            = R( Args... );
			using fixed_const      = R( Args... ) const;
			using arguments        = std::tuple<Args...>;
			using invoke_arguments = std::conditional_t<Void<Owner>, arguments, std::tuple<Owner*, Args...>>;
		};
	};

	template<impl::ReflectedFunctionPointer F>
	struct function_traits<F> {
	   private:
		using parts                     = impl::function_pointer_parts<F>;
		using signature                 = typename parts::signature;
		static constexpr auto reflected = ^^signature;
		static constexpr bool is_const  = std::meta::is_const( reflected );

	   public:
		using return_type = [:std::meta::return_type_of( reflected ):];
		using owner       = std::conditional_t<is_const, std::add_const_t<typename parts::owner>, typename parts::owner>;

	   private:
		using forms = [:[] consteval {
			auto parameters = std::meta::parameters_of( reflected );
			parameters.insert( parameters.begin(), { ^^owner, ^^return_type } );
			return std::meta::substitute( ^^impl::reflected_function_forms, parameters );
		}():];

	   public:
		using arguments        = typename forms::arguments;
		using invoke_arguments = typename forms::invoke_arguments;

		static constexpr bool is_valid = true;
		// GCC 16 has no ellipsis query; compare against the matching non-variadic signature.
		static constexpr bool is_vararg = !std::is_same_v<signature, std::conditional_t<is_const, typename forms::fixed_const, typename forms::fixed>>;
		static constexpr bool is_lambda = false;

		template<typename T>
		FORCE_INLINE static constexpr decltype( auto ) pack( T&& func ) {
			if constexpr ( Void<owner> ) {
				return std::forward<T>( func );
			} else {
				return [ func = std::forward<T>( func ) ]<typename... Args>( owner* self, Args&&... args ) mutable -> return_type { return ( self->*( std::forward<T>( func ) ) )( std::forward<Args>( args )... ); };
			}
		}
	};
#else
	// Function pointers:
	//
	template<typename R, typename... Tx>
	struct function_traits<R ( * )( Tx... )> {
		static constexpr bool is_valid  = true;
		static constexpr bool is_vararg = false;
		static constexpr bool is_lambda = false;

		using return_type      = R;
		using owner            = void;
		using arguments        = std::tuple<Tx...>;
		using invoke_arguments = std::tuple<Tx...>;

		template<typename F>
		FORCE_INLINE static constexpr decltype( auto ) pack( F&& func ) {
			return std::forward<F>( func );
		}
	};
	template<typename R, typename... Tx>
	struct function_traits<R ( * )( Tx..., ... )> : function_traits<R ( * )( Tx... )> {
		static constexpr bool is_vararg = true;
	};

	// Member functions:
	//
	template<typename C, typename R, typename... Tx>
	struct function_traits<R ( C::* )( Tx... )> {
		static constexpr bool is_valid  = true;
		static constexpr bool is_vararg = false;
		static constexpr bool is_lambda = false;

		using return_type      = R;
		using owner            = C;
		using arguments        = std::tuple<Tx...>;
		using invoke_arguments = std::tuple<C*, Tx...>;

		template<typename F>
		FORCE_INLINE static constexpr auto pack( F&& func ) {
			return [ func = std::forward<F>( func ) ]<typename... Ty>( C* self, Ty&&... args ) mutable -> R { return ( self->*( std::forward<F>( func ) ) )( std::forward<Ty>( args )... ); };
		}
	};
	template<typename C, typename R, typename... Tx>
	struct function_traits<R ( C::* )( Tx... ) const> {
		static constexpr bool is_valid  = true;
		static constexpr bool is_vararg = false;
		static constexpr bool is_lambda = false;

		using return_type      = R;
		using owner            = const C;
		using arguments        = std::tuple<Tx...>;
		using invoke_arguments = std::tuple<const C*, Tx...>;

		template<typename F>
		FORCE_INLINE static constexpr auto pack( F&& func ) {
			return [ func = std::forward<F>( func ) ]<typename... Ty>( const C* self, Ty&&... args ) mutable -> R { return ( self->*( std::forward<F>( func ) ) )( std::forward<Ty>( args )... ); };
		}
	};
	template<typename C, typename R, typename... Tx>
	struct function_traits<R ( C::* )( Tx..., ... )> : function_traits<R ( C::* )( Tx... )> {
		static constexpr bool is_vararg = true;
	};
	template<typename C, typename R, typename... Tx>
	struct function_traits<R ( C::* )( Tx..., ... ) const> : function_traits<R ( C::* )( Tx... ) const> {
		static constexpr bool is_vararg = true;
	};

#endif

	// Lambdas or callables.
	//
	template<typename F> concept CallableObject = requires { &F::operator(); };
	template<CallableObject T>
	struct function_traits<T> {
		using subtraits = function_traits<decltype( &T::operator() )>;

		static constexpr bool is_valid  = true;
		static constexpr bool is_vararg = subtraits::is_vararg;
		static constexpr bool is_lambda = true;

		using return_type      = typename subtraits::return_type;
		using owner            = void;
		using arguments        = typename subtraits::arguments;
		using invoke_arguments = typename subtraits::arguments;

		template<typename F>
		FORCE_INLINE static constexpr decltype( auto ) pack( F&& func ) {
			return std::forward<F>( func );
		}
	};
	template<auto V>
	struct function_traits<const_tag<V>> : function_traits<decltype( V )> {
		FORCE_INLINE static constexpr auto pack( const_tag<V> ) { return function_traits<decltype( V )>::pack( V ); }
	};
	template<typename F> concept Function        = function_traits<F>::is_valid;
	template<typename F> concept Lambda          = function_traits<F>::is_lambda;
	template<typename F> concept StatelessLambda = Empty<F> && Lambda<F> && DefaultConstructible<F>;

	// Callable traits.
	//
	template<typename T, typename... Args> concept InvocableWith = requires( T&& x ) { x( std::declval<Args>()... ); };
	namespace impl {
		template<typename T, typename Ret, typename... Args>
		struct invoke_traits {
			static constexpr bool success = false;
		};
		template<typename T, typename Ret, typename... Args> requires InvocableWith<T, Args...>
		struct invoke_traits<T, Ret, Args...> {
			using R                       = decltype( std::declval<T&&>()( std::declval<Args&&>()... ) );
			static constexpr bool success = Void<Ret> ? Void<R> : Convertible<R, Ret>;
		};
	};
	template<typename T, typename Ret, typename... Args> concept Invocable = impl::invoke_traits<T, Ret, Args...>::success;

	// Iterator traits.
	//
	template<typename T>
	concept Iterator = requires( T&& v ) {
		std::next( v );
		*v;
		v == v;
		v != v;
	};
	template<typename T>
	using iterator_ref_t = decltype( *std::declval<T>() );
	template<typename T>
	using iterator_val_t = typename std::decay_t<iterator_ref_t<T>>;

	template<typename V, typename T> concept TypedIterator       = Iterator<T> && Same<iterator_val_t<T>, std::decay_t<V>>;
	template<typename V, typename T> concept ConvertibleIterator = Iterator<T> && Convertible<iterator_ref_t<T>, std::decay_t<V>>;

	template<typename T> concept ForwardIterable       = HasBase<std::forward_iterator_tag, T>;
	template<typename T> concept BidirectionalIterable = HasBase<std::bidirectional_iterator_tag, T>;
	template<typename T> concept RandomIterable        = HasBase<std::random_access_iterator_tag, T>;

	// Container traits.
	//
	template<typename T>
	concept Iterable = requires( T&& v ) {
		std::begin( v );
		std::end( v );
	};
	template<typename T>
	concept ContiguousIterable = requires( T&& v ) {
		std::data( v );
		std::begin( v );
		std::end( v );
	};

	template<typename T>
	using iterator_t = decltype( std::begin( std::declval<T&>() ) );
	template<typename T>
	using const_iterator_t = decltype( std::begin( std::declval<const T&>() ) );
	template<typename T>
	using iterable_ref_t = iterator_ref_t<iterator_t<T>>;
	template<typename T>
	using iterable_const_ref_t = iterator_ref_t<const_iterator_t<T>>;
	template<typename T>
	using iterable_val_t = iterator_val_t<iterator_t<T>>;

	template<typename T>
	concept ReverseIterable = requires( T&& v ) {
		std::rbegin( v );
		std::rend( v );
	};
	template<typename V, typename T> concept TypedIterable = Iterable<T> && Same<std::decay_t<iterable_val_t<T>>, std::decay_t<V>>;
	template<typename V, typename T> concept IterableAs    = Iterator<T> && Convertible<iterable_val_t<T>, std::decay_t<V>>;
	template<typename T>
	concept DefaultRandomAccessible = requires( const T& v ) {
		v[ 0 ];
		std::size( v );
	};
	template<typename T>
	concept CustomRandomAccessible = requires( const T& v ) {
		v[ 0 ];
		v.size();
	};
	template<typename T> concept RandomAccessible = DefaultRandomAccessible<T> || CustomRandomAccessible<T>;


	// Character traits.
	//
	template<typename T> concept Char   = Same<T, char> || Same<T, wchar_t> || Same<T, char8_t> || Same<T, char16_t> || Same<T, char32_t>;
	template<typename T> concept Char8  = Char<T> && sizeof( T ) == 1;
	template<typename T> concept Char16 = Char<T> && sizeof( T ) == 2;
	template<typename T> concept Char32 = Char<T> && sizeof( T ) == 4;

	// String traits.
	//
	template<typename T> concept CppString     = is_specialization_v<std::basic_string, std::decay_t<T>>;
	template<typename T> concept CppStringView = is_specialization_v<std::basic_string_view, std::decay_t<T>>;
	template<typename T> concept CString       = Pointer<std::decay_t<T>> && Char<std::decay_t<std::remove_pointer_t<std::decay_t<T>>>>;
	template<typename T> concept String        = CppString<T> || CString<T> || CppStringView<T>;

	template<String T>
	using string_unit_t = typename std::remove_cvref_t<decltype( std::declval<T>()[ 0 ] )>;
	template<String T>
	using string_view_t = typename std::basic_string_view<string_unit_t<T>>;
	template<String T>
	using cppstring_t = typename std::basic_string<string_unit_t<T>>;

	// Atomicity-related traits.
	//
	template<typename T>
	concept Lockable = requires( T& x ) {
		x.lock();
		x.unlock();
	};
	template<typename T>
	concept SharedLockable = requires( T& x ) {
		x.lock_shared();
		x.unlock_shared();
	};
	template<typename T> concept TryLockable       = requires( T& x ) { x.try_lock(); };
	template<typename T> concept LockCheckable     = requires( T& x ) { ( bool ) x.locked(); };
	template<typename T> concept SharedTryLockable = requires( T& x ) { x.try_lock_shared(); };
	template<typename T>
	concept TimeLockable = requires( T& x, std::chrono::milliseconds y ) {
		x.try_lock_for( y );
		x.try_lock_until( y );
	};
	template<typename T>
	concept SharedTimeLockable = requires( T& x, std::chrono::milliseconds y ) {
		x.try_lock_shared_for( y );
		x.try_lock_shared_until( y );
	};

	// XSTD traits, Tiable types have a mutable functor called tie which returns a list of members tied.
	// => std::tuple<&...> T::tie()
	//
	template<typename T> concept Tiable = requires( T& x ) { x.tie(); };

// Structured binding packs are enabled only in C++26 mode, even when advertised as an extension.
#if __cplusplus > 202302L && defined( __cpp_structured_bindings ) && __cpp_structured_bindings >= 202411L
	#define HAS_STRUCTURED_BINDING_PACKS 1
#else
	#define HAS_STRUCTURED_BINDING_PACKS 0
#endif

	namespace impl {
#if HAS_REFLECTION || HAS_STRUCTURED_BINDING_PACKS
		template<typename T> concept AggregateTieCandidate = std::is_class_v<T> && requires { sizeof( T ); } && Aggregate<T> && std::is_standard_layout_v<T> && !requires { std::tuple_size<T>::value; };
#endif

#if HAS_REFLECTION
		consteval std::optional<std::vector<std::meta::info>> reflected_tie_members( std::meta::info type ) {
			constexpr auto context = std::meta::access_context::unprivileged();
			constexpr auto all     = std::meta::access_context::unchecked();
			auto members           = std::meta::nonstatic_data_members_of( type, all );
			for ( auto member : members ) {
				const auto member_type = std::meta::type_of( member );
				if ( !std::meta::is_accessible( member, context ) || !std::meta::has_identifier( member ) || std::meta::is_bit_field( member ) || std::meta::is_union_type( member_type ) || std::meta::is_array_type( member_type ) )
					return std::nullopt;
			}
			// A standard-layout class declares all its fields in a single class, possibly a base.
			for ( auto base : std::meta::bases_of( type, all ) ) {
				if ( !std::meta::is_accessible( base, context ) )
					return std::nullopt;
				auto inherited = reflected_tie_members( std::meta::type_of( base ) );
				if ( !inherited )
					return std::nullopt;
				if ( !inherited->empty() )
					members = std::move( *inherited );
			}
			return members;
		}

		template<typename T>
		inline constexpr auto tied_members = []() consteval -> std::optional<std::span<const std::meta::info>> {
			auto members = reflected_tie_members( ^^T );
			if ( !members )
				return std::nullopt;
			return std::define_static_array( *members );
		}();

		template<AggregateTieCandidate T>
		consteval bool can_tie_aggregate() {
			return tied_members<T>.has_value();
		}
#elif HAS_STRUCTURED_BINDING_PACKS
		template<AggregateTieCandidate T>
		consteval bool can_tie_aggregate() {
			using supported = decltype( []( T& value ) {
				// Decomposition itself is not substitution-friendly: e.g. an anonymous union or inaccessible inherited members can diagnose here.
				auto& [... members ] = value;
				return std::bool_constant<( ( !Array<decltype( members )> && !std::is_union_v<decltype( members )> && requires { __builtin_addressof( members ); } ) && ... )>{};
			}( std::declval<T&>() ) );
			return supported::value;
		}
#endif
	}

	// Standard-layout aggregates with addressable member bindings and no array or union members.
#if HAS_REFLECTION || HAS_STRUCTURED_BINDING_PACKS
	template<typename T> concept AutoTiable = !Tiable<std::remove_cv_t<T>> && !std::is_volatile_v<T> && impl::AggregateTieCandidate<std::remove_cv_t<T>> && impl::can_tie_aggregate<std::remove_cv_t<T>>();
#else
	template<typename T> concept AutoTiable = false;
#endif

	// Ties an object using its explicit tie() or its aggregate members in declaration order.
	template<typename T> requires ( Tiable<T> || AutoTiable<T> )
	constexpr decltype( auto ) tie_members( T& value ) {
		if constexpr ( Tiable<T> ) {
			return value.tie();
		}
#if HAS_REFLECTION
		else {
			constexpr auto members = *impl::tied_members<std::remove_cv_t<T>>;
			return [ &value ]<size_t... I>( std::index_sequence<I...> ) { return std::tie( value.[:( *impl::tied_members<std::remove_cv_t<T>> ) [I]:]... ); }( std::make_index_sequence<members.size()>{} );
		}
#elif HAS_STRUCTURED_BINDING_PACKS
		else {
			auto& [... members ] = value;
			return std::tie( members... );
		}
#endif
	}

#if HAS_REFLECTION
	// Returns the names of automatically tied members in declaration order.
	template<AutoTiable T>
	constexpr auto tied_member_names() {
		constexpr auto members = *impl::tied_members<std::remove_cv_t<T>>;
		return []<size_t... I>( std::index_sequence<I...> ) {
			return std::array<std::string_view, sizeof...( I )>{ std::meta::identifier_of( ( *impl::tied_members<std::remove_cv_t<T>> ) [I] )... };
		}( std::make_index_sequence<members.size()>{} );
	}
#endif

	// Constructs a static constant given the type and parameters, returns a reference to it.
	//
	namespace impl {
		template<typename T, auto... params>
		struct static_allocator {
			inline static const T value = { params... };
		};
	};
	template<typename T, auto... params>
	FORCE_INLINE inline constexpr const T& make_static() noexcept {
		return impl::static_allocator<T, params...>::value;
	}

	// Default constructs the type and returns a reference to the static allocator.
	// This useful for many cases, like:
	//  1) Function with return value of (const T&) that returns an external reference or if not applicable, a default value.
	//  2) Using non-constexpr types in constexpr structures by deferring the construction.
	//
	template<typename T> FORCE_INLINE inline constexpr const T& make_default() noexcept { return make_static<T>(); }

	// Special type that decays to a constant reference to the default constructed value of the type.
	//
	struct static_default {
		template<typename T> requires ( !Reference<T> )
		constexpr operator const T&() const noexcept {
			return make_default<T>();
		}
	};

	// Implementation of type-helpers for the functions below.
	//
	namespace impl {
		template<typename T>
		using decay_ptr = typename std::conditional_t<Pointer<std::remove_cvref_t<T>>, std::remove_cvref_t<T>, T>;

		template<typename T, typename = void> struct make_const {};
		template<typename T> struct make_const<T&, void> {
			using type = std::add_const_t<T>&;
		};
		template<typename T> struct make_const<T*, void> {
			using type = std::add_const_t<T>*;
		};

		template<typename T, typename = void> struct make_mutable {};
		template<typename T> struct make_mutable<T&, void> {
			using type = std::remove_const_t<T>&;
		};
		template<typename T> struct make_mutable<T*, void> {
			using type = std::remove_const_t<T>*;
		};

		template<typename T, typename = void> struct is_const_underlying : std::false_type {};
		template<typename T> struct is_const_underlying<const T&, void> : std::true_type {};
		template<typename T> struct is_const_underlying<const T*, void> : std::true_type {};
	};

	// Checks the const qualifiers of the underlying object.
	//
	template<typename T> static constexpr bool is_const_underlying_v   = impl::is_const_underlying<impl::decay_ptr<T>>::value;
	template<typename T> static constexpr bool is_mutable_underlying_v = !impl::is_const_underlying<impl::decay_ptr<T>>::value;

	// Converts from a non-const qualified ref/ptr to a const-qualified ref/ptr.
	//
	template<typename T> using make_const_t = typename impl::make_const<impl::decay_ptr<T>>::type;
	template<typename T> FORCE_INLINE inline constexpr make_const_t<T> make_const( T&& x ) noexcept { return ( make_const_t<T> ) x; }

	// Converts from a const qualified ref/ptr to a non-const-qualified ref/ptr.
	// - Make sure the use is documented, this is very hacky behaviour!
	//
	template<typename T> using make_mutable_t = typename impl::make_mutable<impl::decay_ptr<T>>::type;
	template<typename T> FORCE_INLINE inline constexpr make_mutable_t<T> make_mutable( T&& x ) noexcept { return ( make_mutable_t<T> ) x; }

	// Converts from any ref/ptr to a const/mutable one based on the condition given.
	//
	template<bool C, typename T> using make_const_if_t   = std::conditional_t<C, make_const_t<T>, T>;
	template<bool C, typename T> using make_mutable_if_t = std::conditional_t<C, make_mutable_t<T>, T>;
	template<bool C, typename T> FORCE_INLINE inline constexpr make_const_if_t<C, T> make_const_if( T&& value ) noexcept { return ( make_const_if_t<C, T> ) value; }
	template<bool C, typename T> FORCE_INLINE inline constexpr make_mutable_if_t<C, T> make_mutable_if( T&& value ) noexcept { return ( make_mutable_if_t<C, T> ) value; }

	// Carries constant qualifiers of first type into second.
	//
	template<typename B, typename T> using carry_const_t = std::conditional_t<is_const_underlying_v<B>, make_const_t<T>, make_mutable_t<T>>;
	template<typename B, typename T> FORCE_INLINE inline constexpr carry_const_t<B, T> carry_const( [[maybe_unused]] B&& base, T&& value ) noexcept { return ( carry_const_t<B, T> ) value; }

	// Creates an std::atomic version of the given pointer to value.
	//
	template<typename T> FORCE_INLINE inline auto& make_atomic( T& value ) {
		if constexpr ( Const<T> )
			return *( const std::atomic<std::remove_cv_t<T>>* ) &value;
		else
			return *( std::atomic<std::remove_volatile_t<T>>* ) &value;
	}
	template<typename T> FORCE_INLINE inline auto* make_atomic_ptr( T* value ) {
		if constexpr ( Const<T> )
			return ( const std::atomic<std::remove_cv_t<T>>* ) value;
		else
			return ( std::atomic<std::remove_volatile_t<T>>* ) value;
	}
	template<typename T> FORCE_INLINE inline volatile T& make_volatile( T& value ) { return value; }
	template<typename T> FORCE_INLINE inline volatile T* make_volatile_ptr( T* value ) { return value; }

	// Creates a copy of the given value.
	//
	template<typename T> FORCE_INLINE inline constexpr T make_copy( const T& x ) { return x; }

	// Nontemporal memory helpers, with ordinary accesses when the builtin is unavailable.
	//
	template<typename T>
	FORCE_INLINE inline T load_nontemporal( const void* p ) {
#if __has_builtin( __builtin_nontemporal_load )
		return __builtin_nontemporal_load( ( const T* ) p );
#else
		return *( const T* ) p;
#endif
	}
	template<typename T>
	FORCE_INLINE inline void store_nontemporal( void* p, T value ) {
#if __has_builtin( __builtin_nontemporal_store )
		__builtin_nontemporal_store( value, ( T* ) p );
#else
		*( T* ) p = value;
#endif
	}

	// Extracts a type from a parameter pack. Clang advertises pack indexing before C++26 as a
	// warning-emitting extension, hence the language-mode check.
	//
#if __cpp_pack_indexing && __cplusplus > 202302L
	template<size_t N, typename... Tx> using extract_t = Tx...[ N ];
#elif __has_builtin( __type_pack_element )
	template<size_t N, typename... Tx> using extract_t = __type_pack_element<N, Tx...>;
#else
	namespace impl {
		template<size_t N, typename... Tx> struct textract;
		template<size_t N, typename T, typename... Tx> struct textract<N, T, Tx...> {
			using type = typename textract<N - 1, Tx...>::type;
		};
		template<typename T, typename... Tx> struct textract<0, T, Tx...> {
			using type = T;
		};
	};
	template<size_t N, typename... Tx> using extract_t = typename impl::textract<N, Tx...>::type;
#endif
	template<typename... Tx> using first_of_t = extract_t<0, Tx...>;
	template<typename... Tx> using last_of_t  = extract_t<sizeof...( Tx ) - 1, Tx...>;

	// Extracts a value from a parameter pack.
	//
#if __cpp_pack_indexing && __cplusplus > 202302L
	template<size_t N, auto... Vx> static constexpr auto extract_v = Vx...[ N ];
#else
	template<size_t N, auto... Vx> static constexpr auto extract_v = extract_t<N, const_tag<Vx>...>::value;
#endif
	template<auto... Vx> static constexpr auto first_of_v = extract_v<0, Vx...>;
	template<auto... Vx> static constexpr auto last_of_v  = extract_v<sizeof...( Vx ) - 1, Vx...>;

	// Replace types within parameter packs.
	//
	template<typename T, typename O> using swap_type_t               = O;
	template<auto V, typename O> using swap_to_type                  = O;
	template<auto V, auto O> static constexpr auto swap_value        = O;
	template<typename T, auto O> static constexpr auto swap_to_value = O;

	// Converts any type to their trivial equivalents.
	//
	template<size_t N>
	struct trivial_converter;
	template<>
	struct trivial_converter<8> {
		using integral_signed   = int64_t;
		using integral_unsigned = uint64_t;
		using floating_point    = double;
		using character         = void;
	};
	template<>
	struct trivial_converter<4> {
		using integral_signed   = int32_t;
		using integral_unsigned = uint32_t;
		using floating_point    = float;
		using character         = char32_t;
	};
	template<>
	struct trivial_converter<2> {
		using integral_signed   = int16_t;
		using integral_unsigned = uint16_t;
		using floating_point    = void;
		using character         = wchar_t;
	};
	template<>
	struct trivial_converter<1> {
		using integral_signed   = int8_t;
		using integral_unsigned = uint8_t;
		using floating_point    = void;
		using character         = char;
	};

	template<typename T> using convert_int_t  = typename trivial_converter<sizeof( T )>::integral_signed;
	template<typename T> using convert_uint_t = typename trivial_converter<sizeof( T )>::integral_unsigned;
	template<typename T> using convert_fp_t   = typename trivial_converter<sizeof( T )>::floating_point;
	template<typename T> using convert_char_t = typename trivial_converter<sizeof( T )>::character;

	// Declare the vector types.
	//
#if XSTD_VECTOR_EXT && CLANG_COMPILER
	template<typename T, size_t N>
	using native_vector = T __attribute__( ( ext_vector_type( N ), __aligned__( 1 ) ) );
#elif XSTD_VECTOR_EXT
	template<typename T, size_t N>
	using native_vector [[gnu::aligned( 1 ), gnu::vector_size( sizeof( T[ N ] ) )]] = T;
#else
	template<typename T, size_t N>
	using native_vector = std::array<T, std::bit_ceil( N )>;
#endif

	// Bitcasting.
	//
#if __has_builtin( __builtin_bit_cast ) || ( HAS_MS_EXTENSIONS && _MSC_VER >= 1926 )
	#define __XSTD_BITCAST_CXPR constexpr
	template<TriviallyCopyable To, TriviallyCopyable From> requires ( sizeof( To ) == sizeof( From ) )
	FORCE_INLINE inline constexpr To bit_cast( const From& src ) noexcept {
		// No pointer pun: `From` may be less aligned than `To` (e.g. the byte buffer in load_misaligned).
		return __builtin_bit_cast( To, src );
	}
#else
	#define __XSTD_BITCAST_CXPR
	template<TriviallyCopyable To, TriviallyCopyable From> requires ( sizeof( To ) == sizeof( From ) )
	FORCE_INLINE inline To bit_cast( const From& src ) noexcept {
		return *( const To* ) &src;
	}
#endif

	// Misaligned memory helpers.
	//
	// Byte copies: they carry no alignment and, unlike a packed-struct access,
	// no type-based aliasing assumption (GCC drops packed for non-POD members
	// and may reorder a vector-typed access around writes of its element type).
	//
	template<typename T>
	FORCE_INLINE inline T load_misaligned( const void* p ) {
		std::array<char, sizeof( T )> raw;
#if GNU_COMPILER
		__builtin_memcpy( raw.data(), p, sizeof( T ) );
#else
		raw = *( const std::array<char, sizeof( T )>* ) p;
#endif
		return xstd::bit_cast<T>( raw );
	}

	template<typename T>
	FORCE_INLINE inline void store_misaligned( void* p, T r ) {
		auto raw = xstd::bit_cast<std::array<char, sizeof( T )>>( r );
#if GNU_COMPILER
		__builtin_memcpy( p, raw.data(), sizeof( T ) );
#else
		*( std::array<char, sizeof( T )>* ) p = raw;
#endif
	}

	template<typename T> concept Bitcastable = requires( T x ) { xstd::bit_cast<std::array<uint8_t, sizeof( T )>, T>( x ); };

	template<Bitcastable T>
	FORCE_INLINE inline constexpr auto to_bytes( const T& src ) noexcept {
		return xstd::bit_cast<std::array<uint8_t, sizeof( T )>>( src );
	}
	template<typename T> requires ( !Reference<T> && !Const<T> )
	FORCE_INLINE inline auto& as_bytes( T& src ) noexcept {
		return ( std::array<uint8_t, sizeof( T )>& ) src;
	}
	template<typename T> requires ( !Reference<T> && !Const<T> )
	FORCE_INLINE inline auto& as_bytes( const T& src ) noexcept {
		return ( const std::array<uint8_t, sizeof( T )>& ) src;
	}

	// Conversion from C array to std::array by casting references.
	//
	namespace impl {
		template<typename T>
		struct convert_array {
			using type = T;
		};
		template<typename T, size_t N>
		struct convert_array<T[ N ]> {
			using type = std::array<typename convert_array<T>::type, N>;
		};
		template<typename T, size_t N>
		struct convert_array<const T[ N ]> {
			using type = const std::array<typename convert_array<T>::type, N>;
		};
	};
	template<typename T, size_t N>
	FORCE_INLINE inline auto& as_array( T ( &value )[ N ] ) {
		return ( typename impl::convert_array<T[ N ]>::type& ) value[ 0 ];
	}

	// Constant-lenght accelerated routines.
	//
	namespace impl {
		template<size_t N>
		FORCE_INLINE inline auto mismatch_vector( const uint8_t* a, const uint8_t* b ) noexcept {
			if constexpr ( N == 0 ) {
				return 0;
			} else if constexpr ( N == 8 || N == 4 || N == 2 || N == 1 ) {
				using T = typename trivial_converter<N>::integral_unsigned;
				return *( const T* ) a ^ *( const T* ) b;
			} else if constexpr ( N == 16 || N == 32 ) {
				// Declared, not `load_misaligned<vec_t>`: cudafe++ spells a vector template argument
				// with `[[gnu::vector_size]]`, which the host GCC drops, leaving a scalar.
				using vec_t = native_vector<uint64_t, N / 8>;
				vec_t c, c2;
				std::memcpy( &c, a, sizeof( vec_t ) );
				std::memcpy( &c2, b, sizeof( vec_t ) );

				if constexpr ( Xorable<vec_t, vec_t> ) {
					c ^= c2;
				} else {
					for ( size_t n = 0; n != ( N / 8 ); n++ )
						c[ n ] ^= c2[ n ];
				}
				return c;
			} else if constexpr ( std::bit_floor( N ) != N ) {
				constexpr size_t U = std::bit_floor( N );
				auto c             = mismatch_vector<U>( a, b );
				auto c2            = mismatch_vector<U>( a + ( N - U ), b + ( N - U ) );

				if constexpr ( Orable<decltype( c ), decltype( c )> ) {
					c |= c2;
				} else {
					for ( size_t n = 0; n != ( sizeof( c ) / sizeof( c[ 0 ] ) ); n++ )
						c[ n ] |= c2[ n ];
				}
				return c;
			} else {
				auto c  = mismatch_vector<N / 2>( a, b );
				auto c2 = mismatch_vector<N / 2>( a + ( N / 2 ), b + ( N / 2 ) );
				if constexpr ( Orable<decltype( c ), decltype( c )> ) {
					c |= c2;
				} else {
					for ( size_t n = 0; n != ( sizeof( c ) / sizeof( c[ 0 ] ) ); n++ )
						c[ n ] |= c2[ n ];
				}
				return c;
			}
		}
	};
	template<auto N>
	FORCE_INLINE inline void trivial_copy_n( void* __restrict a, const void* __restrict b ) noexcept {
		if constexpr ( N > 0 ) {
#if __has_builtin( __builtin_memcpy_inline )
			__builtin_memcpy_inline( a, b, N );
#else
			uint8_t* __restrict va       = ( uint8_t* ) a;
			const uint8_t* __restrict vb = ( const uint8_t* ) b;
			for ( size_t n = 0; n != size_t( N ); n++ )
				va[ n ] = vb[ n ];
#endif
		}
	}
	template<typename T>
	FORCE_INLINE inline constexpr void trivial_copy( T& __restrict a, const T& __restrict b ) noexcept {
		if ( std::is_constant_evaluated() ) {
			if constexpr ( Bitcastable<T> ) {
				auto vb = to_bytes( b );
				a       = xstd::bit_cast<T>( vb );
				return;
			}
		}

		trivial_copy_n<sizeof( T )>( &a, &b );
	}
	template<typename T>
	FORCE_INLINE inline constexpr void trivial_swap( T& __restrict a, T& __restrict b ) noexcept {
		if ( std::is_constant_evaluated() ) {
			if constexpr ( Bitcastable<T> ) {
				auto va = to_bytes( a );
				auto vb = to_bytes( b );
				a       = xstd::bit_cast<T>( vb );
				b       = xstd::bit_cast<T>( va );
				return;
			}
		}

		auto& __restrict va = as_bytes( a );
		auto& __restrict vb = as_bytes( b );

		if constexpr ( sizeof( T ) <= 0x200 ) {
			auto tmp = va;
			va       = vb;
			vb       = tmp;
		} else {
			std::swap( va, vb );
		}
	}
	template<size_t N>
	FORCE_INLINE inline bool trivial_equals_n( const void* a, const void* b ) noexcept {
		auto result = impl::mismatch_vector<N>( ( const uint8_t* ) a, ( const uint8_t* ) b );
		if constexpr ( sizeof( result ) <= 8 ) {
			return result == 0;
		} else {
#if AMD64_TARGET && defined( __SSE4_1__ ) && __has_builtin( __builtin_ia32_ptestz128 )
			if constexpr ( sizeof( result ) == 16 )
				return ( bool ) __builtin_ia32_ptestz128( result, result );
#endif
#if AMD64_TARGET && defined( __AVX__ ) && __has_builtin( __builtin_ia32_ptestz256 )
			if constexpr ( sizeof( result ) == 32 )
				return ( bool ) __builtin_ia32_ptestz256( result, result );
#endif
			uint64_t acc = 0;
			for ( size_t n = 0; n != ( sizeof( result ) / sizeof( result[ 0 ] ) ); n++ )
				acc |= result[ n ];
			return acc == 0;
		}
	}
	template<typename T, typename T2 = T> requires ( sizeof( T ) == sizeof( T2 ) )
	FORCE_INLINE inline constexpr bool trivial_equals( const T& a, const T2& b ) noexcept {
		if ( std::is_constant_evaluated() )
			return to_bytes( a ) == to_bytes( b );
		else
			return trivial_equals_n<sizeof( T )>( &a, &b );
	}
	template<Unsigned T, auto N>
	FORCE_INLINE inline constexpr T trivial_read_n( const uint8_t* src ) noexcept {
		if constexpr ( N <= 0 ) {
			return T( 0 );
		} else {
			constexpr size_t L = std::min<size_t>( ( size_t ) N, sizeof( T ) );

			T result = 0;
			if ( std::is_constant_evaluated() ) {
				for ( size_t i = 0; i != L; i++ )
					result |= T( src[ i ] ) << ( 8 * i );
			} else {
				if constexpr ( L == sizeof( T ) ) {
					result = *( const T* ) src;
				} else if constexpr ( L >= 4 ) {
					result = T( *( const uint32_t* ) src );
					if constexpr ( L == 7 )
						result |= T( *( const uint32_t* ) &src[ 3 ] ) << 24;
					else if constexpr ( L == 6 )
						result |= T( *( const uint16_t* ) &src[ 4 ] ) << 32;
					else if constexpr ( L == 5 )
						result |= T( src[ 4 ] ) << 32;
				} else if constexpr ( L >= 2 ) {
					result = T( *( const uint16_t* ) src );
					if constexpr ( L == 3 )
						result |= T( src[ 2 ] ) << 16;
				} else if constexpr ( L == 1 ) {
					result = T( *( const uint8_t* ) src );
				}
			}
			return result;
		}
	}

	// Member reference helpers.
	//
	template<typename C, typename M>
	using member_reference_t = M C::*;
	template<typename V, typename C>
	FORCE_INLINE inline constexpr size_t member_size( member_reference_t<C, V> ) noexcept {
		return sizeof( V );
	}

	// Simple void pointer implementation with arithmetic and free casts, comes useful
	// when you can't infer the type of an argument pointer or if you want to const initialize
	// an architecture specific pointer.
	//
	struct TRIVIAL_ABI any_ptr {
		uintptr_t address = 0;

		// Default construct, copy and move.
		//
		constexpr any_ptr() noexcept                       = default;
		constexpr any_ptr( any_ptr&& ) noexcept            = default;
		constexpr any_ptr( const any_ptr& )                = default;
		constexpr any_ptr& operator=( any_ptr&& ) noexcept = default;
		constexpr any_ptr& operator=( const any_ptr& )     = default;

		// Constructed by any kind of pointer or a number.
		//
		inline constexpr any_ptr( std::nullptr_t ) noexcept : address( 0 ) {}
		inline constexpr any_ptr( uintptr_t address ) noexcept : address( address ) {}
		template<typename T> inline constexpr any_ptr( T* address ) noexcept : address( uintptr_t( address ) ) {}

		// Can decay to any pointer or an integer.
		//
		inline constexpr operator uintptr_t() const noexcept { return address; }
		template<typename T> inline constexpr operator T*() const noexcept { return ( T* ) ( address ); }

		inline constexpr any_ptr& operator++() noexcept {
			address++;
			return *this;
		}
		inline constexpr any_ptr operator++( int ) noexcept {
			auto s = *this;
			operator++();
			return s;
		}
		inline constexpr any_ptr& operator--() noexcept {
			address--;
			return *this;
		}
		inline constexpr any_ptr operator--( int ) noexcept {
			auto s = *this;
			operator--();
			return s;
		}

		template<Integral T> inline constexpr any_ptr operator+( T d ) const noexcept { return address + d; }
		template<Integral T> inline constexpr any_ptr operator-( T d ) const noexcept { return address - d; }
		template<Integral T> inline constexpr any_ptr& operator+=( T d ) noexcept {
			address += d;
			return *this;
		}
		template<Integral T> inline constexpr any_ptr& operator-=( T d ) noexcept {
			address -= d;
			return *this;
		}
	};

	// Gets the type at the given offset.
	//
	template<typename T = void>
	CONST_FN FORCE_INLINE inline auto ptr_at( any_ptr base, ptrdiff_t off = 0 ) noexcept {
		if constexpr ( Void<T> )
			return any_ptr( base + off );
		else
			return carry_const( base, ( T* ) ( base + off ) );
	}
	template<typename T>
	CONST_FN FORCE_INLINE inline auto& ref_at( any_ptr base, ptrdiff_t off = 0 ) noexcept {
		return *ptr_at<T>( base, off );
	}

	// Byte distance between two pointers.
	//
	CONST_FN FORCE_INLINE inline constexpr int64_t distance( any_ptr src, any_ptr dst ) noexcept { return dst - src; }

	// Wrapper around assume aligned builtin.
	//
	template<size_t N, typename T> requires ( Pointer<T> || Same<T, any_ptr> )
	FORCE_INLINE inline constexpr T assume_aligned( T ptr ) {
#if __has_builtin( __builtin_assume_aligned )
		if ( !std::is_constant_evaluated() )
			return T( __builtin_assume_aligned( ( const void* ) ptr, N ) );
#endif
		return ptr;
	}

	// Implement helpers for basic series creation.
	//
	namespace impl {
		template<typename Ti, template<typename...> typename Tr, typename T, Ti... I>
		FLATTEN FORCE_INLINE inline constexpr auto make_tuple_series( T&& f, [[maybe_unused]] std::integer_sequence<Ti, I...> seq ) {
			if constexpr ( Void<decltype( f( const_tag<( Ti ) 0>{} ) )> ) {
#if __cpp_expansion_statements >= 202506L
				template for ( auto tag : { const_tag<I>{}... } ) { f( tag ); }
#else
				auto eval = [ & ]<Ti X>( const_tag<X> tag, auto&& self ) FORCE_INLINE {
					f( tag );
					if constexpr ( ( X + 1 ) != ( sizeof...( I ) ) )
						self( const_tag<X + 1>{}, self );
				};
				eval( const_tag<Ti( 0 )>{}, eval );
#endif
			} else {
				using Tp = Tr<decltype( f( const_tag<I>{} ) )...>;
#if MS_COMPILER
				// Needs to be default initializable on MSVC, fuck this.
				Tp arr      = {};
				auto assign = [ & ]<Ti X>( const_tag<X> tag, auto&& self ) FORCE_INLINE {
					std::get<X>( arr ) = f( tag );
					if constexpr ( ( X + 1 ) != ( sizeof...( I ) ) )
						self( const_tag<X + 1>{}, self );
				};
				assign( const_tag<Ti( 0 )>{}, assign );
				return arr;
#else
				return Tp{ f( const_tag<I>{} )... };
#endif
			}
		}
		template<typename Ti, typename T, Ti... I>
		FLATTEN FORCE_INLINE inline constexpr auto make_constant_series( T&& f, [[maybe_unused]] std::integer_sequence<Ti, I...> seq ) {
			using R = decltype( f( const_tag<( Ti ) 0>{} ) );

			if constexpr ( Void<R> ) {
#if __cpp_expansion_statements >= 202506L
				static_assert( sizeof...( I ) != 0 );
				template for ( auto tag : { const_tag<I>{}... } ) { f( tag ); }
#else
				auto eval = [ & ]<Ti X>( const_tag<X> tag, auto&& self ) FORCE_INLINE {
					f( tag );
					if constexpr ( ( X + 1 ) != ( sizeof...( I ) ) )
						self( const_tag<X + 1>{}, self );
				};
				eval( const_tag<Ti( 0 )>{}, eval );
#endif
			} else {
#if MS_COMPILER
				// Needs to be default initializable on MSVC, fuck this.
				std::array<R, sizeof...( I )> arr = {};
				auto assign                       = [ & ]<Ti X>( const_tag<X> tag, auto&& self ) FORCE_INLINE {
					std::get<X>( arr ) = f( tag );
					if constexpr ( ( X + 1 ) != ( sizeof...( I ) ) )
						self( const_tag<X + 1>{}, self );
				};
				assign( const_tag<Ti( 0 )>{}, assign );
				return arr;
#else
				return std::array<R, sizeof...( I )>{ f( const_tag<I>{} )... };
#endif
			}
		}
		template<typename Ti, typename T, Ti... I>
		FLATTEN FORCE_INLINE inline constexpr bool make_constant_search( T&& f, [[maybe_unused]] std::integer_sequence<Ti, I...> seq ) {
#if __cpp_expansion_statements >= 202506L
			static_assert( sizeof...( I ) != 0 );
			template for ( auto tag : { const_tag<I>{}... } ) {
				if ( f( tag ) )
					return true;
			}
			return false;
#else
			auto eval = [ & ]<Ti X>( const_tag<X> tag, auto&& self ) FORCE_INLINE {
				if ( f( tag ) )
					return true;
				else if constexpr ( ( X + 1 ) != ( sizeof...( I ) ) )
					return self( const_tag<X + 1>{}, self );
				else
					return false;
			};
			return eval( const_tag<Ti( 0 )>{}, eval );
#endif
		}
	};
	template<auto N, template<typename...> typename Tr = std::tuple, typename T>
	FLATTEN FORCE_INLINE inline constexpr auto make_tuple_series( T&& f ) {
		if constexpr ( N != 0 )
			return impl::make_tuple_series<decltype( N ), Tr>( std::forward<T>( f ), std::make_integer_sequence<decltype( N ), N>{} );
		else
			return Tr<>{};
	}
	template<auto N, typename T>
	FLATTEN FORCE_INLINE inline constexpr auto make_constant_series( T&& f ) {
		return impl::make_constant_series<decltype( N )>( std::forward<T>( f ), std::make_integer_sequence<decltype( N ), N>{} );
	}
	template<auto N, typename T>
	FLATTEN FORCE_INLINE inline constexpr bool make_constant_search( T&& f ) {
		return impl::make_constant_search<decltype( N )>( std::forward<T>( f ), std::make_integer_sequence<decltype( N ), N>{} );
	}

	// Visit strategies:
	//
	namespace impl {
#define __visit_8( i, x )                                                                                                                                                                                                                      \
	case ( i + 0 ): x( i + 0 );                                                                                                                                                                                                                \
	case ( i + 1 ): x( i + 1 );                                                                                                                                                                                                                \
	case ( i + 2 ): x( i + 2 );                                                                                                                                                                                                                \
	case ( i + 3 ): x( i + 3 );                                                                                                                                                                                                                \
	case ( i + 4 ): x( i + 4 );                                                                                                                                                                                                                \
	case ( i + 5 ): x( i + 5 );                                                                                                                                                                                                                \
	case ( i + 6 ): x( i + 6 );                                                                                                                                                                                                                \
	case ( i + 7 ): x( i + 7 );
#define __visit_64( i, x )                                                                                                                                                                                                                     \
	__visit_8( i + ( 8 * 0 ), x ) __visit_8( i + ( 8 * 1 ), x ) __visit_8( i + ( 8 * 2 ), x ) __visit_8( i + ( 8 * 3 ), x ) __visit_8( i + ( 8 * 4 ), x ) __visit_8( i + ( 8 * 5 ), x ) __visit_8( i + ( 8 * 6 ), x )                          \
		__visit_8( i + ( 8 * 7 ), x )
#define __visit_512( i, x )                                                                                                                                                                                                                    \
	__visit_64( i + ( 64 * 0 ), x ) __visit_64( i + ( 64 * 1 ), x ) __visit_64( i + ( 64 * 2 ), x ) __visit_64( i + ( 64 * 3 ), x ) __visit_64( i + ( 64 * 4 ), x ) __visit_64( i + ( 64 * 5 ), x ) __visit_64( i + ( 64 * 6 ), x )            \
		__visit_64( i + ( 64 * 7 ), x )
#define __visitor( i )                                                                                                                                                                                                                         \
	if constexpr ( ( i ) < Lim ) {                                                                                                                                                                                                             \
		return fn( const_tag<size_t( i )>{} );                                                                                                                                                                                                 \
	}                                                                                                                                                                                                                                          \
	unreachable();

		template<size_t Lim, typename F> FORCE_INLINE inline constexpr decltype( auto ) numeric_visit_8( size_t n, F&& fn ) {
			switch ( n ) {
				__visit_8( 0, __visitor );
				default: unreachable();
			}
		}
		template<size_t Lim, typename F> FORCE_INLINE inline constexpr decltype( auto ) numeric_visit_64( size_t n, F&& fn ) {
			switch ( n ) {
				__visit_64( 0, __visitor );
				default: unreachable();
			}
		}
		template<size_t Lim, typename F> FORCE_INLINE inline constexpr decltype( auto ) numeric_visit_512( size_t n, F&& fn ) {
			switch ( n ) {
				__visit_512( 0, __visitor );
				default: unreachable();
			}
		}
#undef __visitor
	};

	// Strict numeric visit.
	//
	template<size_t Count, typename F>
	FORCE_INLINE inline constexpr decltype( auto ) visit_index( size_t n, F&& fn ) {
		if constexpr ( Count <= 8 )
			return impl::numeric_visit_8<Count>( n, std::forward<F>( fn ) );
		else if constexpr ( Count <= 64 )
			return impl::numeric_visit_64<Count>( n, std::forward<F>( fn ) );
		else if constexpr ( Count <= 512 )
			return impl::numeric_visit_512<Count>( n, std::forward<F>( fn ) );
		else {
			// Binary search.
			//
			constexpr size_t Midline = Count / 2;
			if ( n >= Midline )
				return visit_index<Count - Midline>( n - Midline, [ & ]<size_t N>( const_tag<N> ) { fn( const_tag<N + Midline>{} ); } );
			else
				return visit_index<Midline>( n, std::forward<F>( fn ) );
		}
	}

	// Implement helper for visit on numeric range.
	//
	template<auto First, auto Last, typename T, typename K = decltype( First ), typename R = decltype( std::declval<T>()( const_tag<K( First )>{} ) )>
	FLATTEN FORCE_INLINE inline constexpr auto visit_range( K key, T&& f ) -> std::conditional_t<Void<R>, bool, std::optional<R>> {
		if ( First <= key && key <= Last ) {
			return visit_index<size_t( Last ) - size_t( First ) + 1>( size_t( key ) - size_t( First ), [ & ]<size_t N>( const_tag<N> ) {
				using Tag = const_tag<K( N + size_t( First ) )>;
				if constexpr ( Void<R> ) {
					f( Tag{} );
					return true;
				} else {
					return std::optional{ f( Tag{} ) };
				}
			} );
		} else {
			if constexpr ( Void<R> )
				return false;
			else
				return std::nullopt;
		}
	}

	// Implement helper for visiting/transforming every element of a tuple-like.
	//
	template<typename T, typename F>
	FLATTEN FORCE_INLINE inline constexpr decltype( auto ) visit_tuple( F&& f, T&& tuple ) {
		return make_tuple_series<std::tuple_size_v<std::decay_t<T>>>( [ & ]<auto I>( const_tag<I> ) -> decltype( auto ) {
			using Tv = decltype( std::get<I>( tuple ) );
			if constexpr ( InvocableWith<F&&, Tv, size_t> )
				return f( std::get<I>( tuple ), I );
			else
				return f( std::get<I>( tuple ) );
		} );
	}

	// Helper for resolving the minimum integer type that can store the given value.
	//
	namespace impl {
		template<auto V>
		static constexpr auto integral_shrink() {
			if constexpr ( V < 0 ) {
				using T = decltype( integral_shrink<-V>() );
				return ( std::make_signed_t<T> ) V;
			} else if constexpr ( V <= UINT8_MAX )
				return ( uint8_t ) V;
			else if constexpr ( V <= UINT16_MAX )
				return ( uint16_t ) V;
			else if constexpr ( V <= UINT32_MAX )
				return ( uint32_t ) V;
			else
				return ( size_t ) V;
		}
	};
	template<auto V>
	using integral_shrink_t = decltype( impl::integral_shrink<V>() );

	// Initializer list with rvalue iterator.
	//
	template<typename T>
	struct rvalue_wrap {
		mutable T value;

		template<typename... Tx> requires Constructible<T, Tx...>
		constexpr rvalue_wrap( Tx&&... args ) noexcept : value{ std::forward<Tx>( args )... } {}

		// Copy by move.
		//
		constexpr rvalue_wrap( const rvalue_wrap& o ) noexcept : value( o.get() ) {}
		constexpr rvalue_wrap& operator=( const rvalue_wrap& o ) noexcept {
			value = o.get();
			return *this;
		}

		// Default move.
		//
		constexpr rvalue_wrap( rvalue_wrap&& ) noexcept            = default;
		constexpr rvalue_wrap& operator=( rvalue_wrap&& ) noexcept = default;

		// Getter.
		//
		constexpr T&& get() const noexcept { return std::move( value ); }
		constexpr operator T&&() const noexcept { return std::move( value ); }
	};
	template<typename T> rvalue_wrap( T ) -> rvalue_wrap<T>;

	template<typename T>
	using rvalue_initializer_list = std::initializer_list<rvalue_wrap<T>>;

	// Compares explicit or aggregate member ties for equality.
	//
	struct tie_equal_to {
		template<typename T>
		bool operator()( const T& a, const T& b ) const noexcept {
			if constexpr ( Tiable<T> )
				return tie_members( make_mutable( a ) ) == tie_members( make_mutable( b ) );
			else
				return tie_members( a ) == tie_members( b );
		}
	};
	// Compares explicit or aggregate member ties lexicographically.
	//
	struct tie_less_than {
		template<typename T>
		bool operator()( const T& a, const T& b ) const noexcept {
			if constexpr ( Tiable<T> )
				return tie_members( make_mutable( a ) ) < tie_members( make_mutable( b ) );
			else
				return tie_members( a ) < tie_members( b );
		}
	};

	// A null type that takes no space, ignores assignments and always decays to the default value.
	//
	template<typename T>
	struct null_store {
		template<typename... Tx>
		constexpr null_store( [[maybe_unused]] Tx&&... args ) {}
		template<typename Ty>
		constexpr null_store& operator=( [[maybe_unused]] Ty&& arg ) {
			return *this;
		}
		constexpr operator const T&() const noexcept { return make_default<T>(); }
	};
	template<typename T, bool C>
	using conditional_store = std::conditional_t<C, T, null_store<T>>;

	// Emits an unrolled loop for a constant length.
	//
	template<size_t N, typename F>
	FORCE_INLINE inline static void unroll( F&& fn ) {
		__hint_unroll() for ( size_t i = 0; i != N; i++ ) fn();
	}

	// Emits an unrolled loop (upto N times) for a dynamic length.
	// -- Exhaust variant takes a reference to N and will not handle leftovers.
	// -- Scaled version iterates in the given unit size, returns the leftover length.
	//
	template<size_t N, typename F>
	FORCE_INLINE inline static bool unroll_exhaust_n( F&& fn, size_t& n ) {
		for ( size_t i = n / N; i != 0; i-- )
			unroll<N>( fn );
		n %= N;
		return !n;
	}
	template<auto... N, typename F>
	FORCE_INLINE inline static void unroll_n( F&& fn, size_t n ) {
		( unroll_exhaust_n<N>( fn, n ) || ... );
		for ( ; n; n-- )
			fn();
	}
	template<size_t S, auto... N, typename F>
	FORCE_INLINE inline static size_t unroll_scaled_n( F&& fn, size_t n ) {
		unroll_n<( N / S )...>( fn, n / S );
		return n % S;
	}

	// Identity function that hints to the compiler to be maximally pessimistic about the operation.
	//
	template<typename T>
	FORCE_INLINE inline static T black_box( T value ) {
#if GNU_COMPILER
		if constexpr ( Integral<T> || Pointer<T> || Enum<T> || FloatingPoint<T> )
			asm volatile( "" : "+r"( value ) );
		else
			asm volatile( "" : "+m"( value ) );
		return value;
#else
		volatile T* dummy = &value;
		return *dummy;
#endif
	}

	// Cold call allows you to call out whilist making sure the target does not get inlined.
	//
	template<typename F, typename... Tx>
	NO_INLINE COLD static decltype( auto ) cold_call( F&& fn, Tx&&... args ) {
		return std::invoke( std::forward<F>( fn ), std::forward<Tx>( args )... );
	}

	// Runs the given lambda only if it's the first time.
	//
	template<typename F> requires ( !Pointer<F> )
	FORCE_INLINE inline decltype( auto ) run_once( F&& fn ) {
		// Traits of the result.
		//
		using R  = decltype( fn() );
		using Rx = std::conditional_t<Void<R>, std::monostate, R>;

		// Storage of the state and the result.
		//
		static volatile uint8_t status = 1;  // 1 = first time, 2 = in-progress, 0 = complete
		alignas( Rx ) static uint8_t result[ sizeof( Rx ) ];

		// If not complete:
		//
		if ( status != 0 ) [[unlikely]] {
			cold_call( [ & ] {
				uint8_t expected = 1;
				if ( cmpxchg<uint8_t>( status, expected, 2 ) ) {
					if constexpr ( !Void<R> )
						std::construct_at<R>( ( R* ) &result[ 0 ], fn() );
					else
						fn();
					status = 0;
				} else {
					while ( expected != 0 ) {
						yield_cpu();
						expected = status;
					}
				}
			} );
		}
		if constexpr ( !Void<R> )
			return *( const R* ) &result[ 0 ];
	}

	// Creates a deleter from a given allocator type.
	//
	namespace impl {
		template<typename A>
		struct allocator_delete : A {
			using type = allocator_delete<A>;
			using A::A;
			template<typename Tv>
			void operator()( Tv* p ) const noexcept {
				A::deallocate( p );
			}
		};
		template<Empty A>
		struct allocator_delete<A> {
			using type = allocator_delete<A>;
			template<typename Tv>
			void operator()( Tv* p ) const noexcept {
				A{}.deallocate( p );
			}
		};
		template<typename T>
		struct allocator_delete<std::allocator<T>> {
			using type = std::default_delete<T>;
			template<typename Tv>
			void operator()( Tv* p ) const noexcept {
				std::default_delete<T>{}( p );
			}
		};
	};
	template<typename T>
	using allocator_delete = typename impl::allocator_delete<T>::type;

	// Swaps the given container's allocator with [A].
	//
	template<typename T, typename A>
	struct swap_allocator {
		using type = void;
	};
	template<template<typename...> typename C, typename... T, typename A>
	struct swap_allocator<C<T...>, A> {
		using type = C<typename std::conditional_t<Same<T, typename C<T...>::allocator_type>, A, T>...>;
	};
	template<typename T, typename A>
	using swap_allocator_t = typename swap_allocator<T, A>::type;

	// Optimized helpers for STL-like containers.
	//
	template<typename T> concept ShrinkResizable = requires( T&& x ) { x.shrink_resize( 0 ); };

	template<typename C>
	FORCE_INLINE inline constexpr void shrink_resize( C& ref, size_t length ) {
#if DEBUG_BUILD
		if ( !std::is_constant_evaluated() ) {
			if ( std::size( ref ) < length )
				fastfail( 0 );
		}
#endif

		if constexpr ( ShrinkResizable<C> ) {
			ref.shrink_resize( length );
			return;
		}

		if ( !std::is_constant_evaluated() ) {
#if USING_MS_STL
			if constexpr ( StdVector<C> ) {
				using T = iterable_val_t<C>;
				if constexpr ( !std::is_same_v<T, bool> && sizeof( std::vector<T> ) == sizeof( std::_Vector_val<std::_Simple_types<T>> ) ) {
					auto& vec   = ( std::_Vector_val<std::_Simple_types<T>>& ) ref;
					vec._Mylast = vec._Myfirst + length;
					return;
				}
			}
#endif
			size_t prev_length = std::size( ref );
			assume( prev_length >= length );
		}

		ref.resize( length );
	}
	template<typename C>
	FORCE_INLINE inline constexpr void uninitialized_resize( C& ref, size_t length ) {
		if ( !std::is_constant_evaluated() ) {
#if USING_MS_STL
			if constexpr ( StdVector<C> ) {
				using T = iterable_val_t<C>;
				if constexpr ( !std::is_same_v<T, bool> && sizeof( std::vector<T> ) == sizeof( std::_Vector_val<std::_Simple_types<T>> ) ) {
					auto& vec = ( std::_Vector_val<std::_Simple_types<T>>& ) ref;
	#ifdef __XSTD_NO_BIG_ALLOC_SENTINEL
					size_t capacity = vec._Myend - vec._Myfirst;
					if ( capacity < length ) [[unlikely]] {
						size_t new_capacity = length + ( capacity >> 1 );
						T* buffer           = ( T* ) realloc( vec._Myfirst, new_capacity * sizeof( T ) );
						vec._Myfirst        = buffer;
						vec._Mylast         = buffer + length;
						vec._Myend          = buffer + new_capacity;
					}
	#else
					ref.reserve( length );
	#endif
					vec._Mylast = vec._Myfirst + length;
					return;
				}
			}
#endif
			// Strings: the standard (C++23) or libstdc++'s pre-C++23 spelling keeps
			// the old prefix and leaves the grown tail uninitialized.
			//
			constexpr auto keep_all = []( auto*, size_t n ) { return n; };
			if constexpr ( requires( C& c ) { c.resize_and_overwrite( length, keep_all ); } ) {
				ref.resize_and_overwrite( length, keep_all );
				return;
			} else if constexpr ( requires( C& c ) { c.__resize_and_overwrite( length, keep_all ); } ) {
				ref.__resize_and_overwrite( length, keep_all );
				return;
			}
		}
		ref.resize( length );
	}
	template<typename T>
	FORCE_INLINE inline constexpr std::vector<T> make_uninitialized_vector( size_t length ) {
		std::vector<T> result = {};
		uninitialized_resize( result, length );
		return result;
	}
};

// Expose any_ptr.
//
using any_ptr = xstd::any_ptr;

// Expose literals.
//
namespace xstd::literals {
	constexpr inline size_t operator""_kb( unsigned long long n ) { return ( size_t ) ( n * 1024ull ); }
	constexpr inline size_t operator""_mb( unsigned long long n ) { return ( size_t ) ( n * 1024ull * 1024ull ); }
	constexpr inline size_t operator""_gb( unsigned long long n ) { return ( size_t ) ( n * 1024ull * 1024ull * 1024ull ); }
	constexpr inline size_t operator""_tb( unsigned long long n ) { return ( size_t ) ( n * 1024ull * 1024ull * 1024ull * 1024ull ); }
};
using namespace std::literals;
using namespace xstd::literals;