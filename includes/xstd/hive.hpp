// Copyright (c) 2026, Matthew Bentley (mattreecebentley@gmail.com) www.plflib.org

// zLib license (https://www.zlib.net/zlib_license.html):
// This software is provided 'as-is', without any express or implied
// warranty. In no event will the authors be held liable for any damages
// arising from the use of this software.
//
// Permission is granted to anyone to use this software for any purpose,
// including commercial applications, and to alter it and redistribute it
// freely, subject to the following restrictions:
//
// 1. The origin of this software must not be misrepresented; you must not
// 	claim that you wrote the original software. If you use this software
// 	in a product, an acknowledgement in the product documentation would be
// 	appreciated but is not required.
// 2. Altered source versions must be plainly marked as such, and must not be
// 	misrepresented as being the original software.
// 3. This notice may not be removed or altered from any source distribution.

// Adapted for xstd from plf_hive (revision 5bdd842b73ec47168e05b79a2a189d6f1a559c0e).

#pragma once
#include <version>

#if defined(__cpp_lib_hive)
	#include <hive>

namespace xstd
{
	using std::hive;
	using std::hive_limits;
	using std::erase;
	using std::erase_if;
	using std::swap;
	namespace pmr { using std::pmr::hive; }
}

#else
#include <algorithm> // std::sort, std::swap
#include <cstdint> // uint_least16_t etc
#include <cassert>	// assert
#include <cstring>	// memset, memcpy, size_t
#include <limits>  // std::numeric_limits
#include <memory>
#include <new>
#include <iterator>
#include <stdexcept>
#include <functional> // std::less
#include <cstddef>
#include <type_traits> // std::is_trivially_destructible, enable_if_t, type_identity_t, etc
#include <utility> // std::move
#include <initializer_list>
#include <concepts>
#include <compare> // std::strong_ordering
#include <ranges>
#include <memory_resource>


#define PLF_HIVE_EXCEPTIONS_SUPPORT

#if !(defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND))
	#undef PLF_HIVE_EXCEPTIONS_SUPPORT
	#include <exception> // std::terminate
#endif


namespace xstd
{
namespace impl
{
	template <class Range, class T>
	concept hive_compatible_range = std::ranges::input_range<Range> && std::convertible_to<std::ranges::range_reference_t<Range>, T>;
}
struct hive_limits // for use in block_capacity setting/getting functions and constructors
{
	size_t min, max;
	constexpr hive_limits(const size_t minimum, const size_t maximum) noexcept : min(minimum), max(maximum) {}
};



template <class element_type, class Allocator = std::allocator<element_type> >
class hive
{
	typedef std::conditional_t<(sizeof(element_type) > 10 || alignof(element_type) > 10), uint_least16_t, uint_least8_t> skipfield_type;
	static constexpr bool needs_destroy = !std::is_trivially_destructible_v<element_type> ||
		requires(Allocator &alloc, element_type *p) { alloc.destroy(p); };

	template <bool is_const> class hive_iterator;

public:
	// Standard container typedefs:
	typedef Allocator allocator_type;
	typedef element_type value_type;
	typedef typename std::allocator_traits<Allocator>::size_type 			size_type;
	typedef typename std::allocator_traits<Allocator>::difference_type 	difference_type;
	typedef element_type &														reference;
	typedef const element_type &												const_reference;
	typedef typename std::allocator_traits<Allocator>::pointer				pointer;
	typedef typename std::allocator_traits<Allocator>::const_pointer		const_pointer;

	// Iterator types:
	typedef hive_iterator<false>			iterator;
	typedef hive_iterator<true> 			const_iterator;
	friend iterator;
	friend const_iterator;

	typedef std::reverse_iterator<iterator> reverse_iterator;
	typedef std::reverse_iterator<const_iterator> const_reverse_iterator;

private:

	// The element as allocated in memory needs to be at-least 2*skipfield_type width in order to support free list indexes in erased element memory space, so:
	// make the size of this struct the larger of alignof(T), sizeof(T) or 2*skipfield_type (the latter is only relevant for type char/uchar), and
	// align both element objects and the skipfield indices stored in erased slots.
	// This type is used mainly for correct pointer arithmetic while iterating over elements in memory.
	struct alignas(element_type) alignas(skipfield_type) aligned_element_struct
	{
		 // Using char as sizeof is always guaranteed to be 1 byte regardless of the number of bits in a byte on given computer, whereas for example, uint8_t would fail on machines where there are more than 8 bits in a byte eg. Texas Instruments C54x DSPs.
		char data[
		(sizeof(element_type) < (sizeof(skipfield_type) * 2)) ?
		((sizeof(skipfield_type) * 2) < alignof(element_type) ? alignof(element_type) : (sizeof(skipfield_type) * 2)) :
		((sizeof(element_type) < alignof(element_type)) ? alignof(element_type) : sizeof(element_type))
		];
	};


	// We combine the allocation of elements and skipfield into one allocation to save performance. This memory must be allocated as an aligned type with the same alignment as T in order for the elements to align with memory boundaries correctly (which won't happen if we allocate as char or uint_8). But the larger the sizeof in the type we use for allocation, the greater the chance of creating a lot of unused memory in the skipfield portion of the allocated block. So we create a type that is sizeof(alignof(T)), as in most cases alignof(T) < sizeof(T). If alignof(t) >= sizeof(t) this makes no difference.
	struct alignas(aligned_element_struct) aligned_allocation_struct
	{
	  		char data[alignof(aligned_element_struct)];
	};


	// Calculate the capacity of a group's elements+skipfield memory block when expressed in multiples of the value_type's alignment (rounding up).
	static size_type get_aligned_block_capacity(const skipfield_type elements_per_group) noexcept
	{
		return ((elements_per_group * (sizeof(aligned_element_struct) + sizeof(skipfield_type))) + sizeof(skipfield_type) + sizeof(aligned_allocation_struct) - 1) / sizeof(aligned_allocation_struct);
	}



	// forward declarations for typedefs below
	struct group;
	struct item_index_tuple; // for use in sort()


	// These two need to be raw pointers as instances of this type have pointer arithmetic done to them:
	typedef aligned_element_struct *	aligned_pointer_type; // pointer to the (potentially overaligned) element type, not the original element type
	typedef skipfield_type *			skipfield_pointer_type;

	typedef typename std::allocator_traits<Allocator>::template rebind_alloc<group>							group_allocator_type;
	typedef typename std::allocator_traits<Allocator>::template rebind_alloc<aligned_allocation_struct> aligned_struct_allocator_type;
	typedef typename std::allocator_traits<Allocator>::template rebind_alloc<item_index_tuple> 			tuple_allocator_type;

	typedef typename std::allocator_traits<group_allocator_type>::pointer				group_pointer_type;
	typedef typename std::allocator_traits<aligned_struct_allocator_type>::pointer	aligned_struct_pointer_type;



	// To simplify conversion when allocator supplies non-raw pointers:
	template <class destination_pointer_type, class source_pointer_type>
	static constexpr destination_pointer_type pointer_cast(const source_pointer_type source_pointer) noexcept
	{
		return reinterpret_cast<destination_pointer_type>(std::to_address(source_pointer));
	}




	// group == element memory block + skipfield + block metadata

	// Skipfield implementation notes:
	// (1) Follows low-complexity jump-counting pattern rules as described here: archive.org/details/matt_bentley_-_the_low_complexity_jump-counting_pattern
	// (2) Initialized to 0 by-default, which means 'non-erased' ie. either no element has ever been constructed there, or an element has been constructed there. Whereas non-zero means an element has been constructed there and subsequently erased. The value of the first and last non-zero nodes in a run of non-zero nodes determines jump length. See the paper for details.
	// (3) This definition means we can bulk-initialize each group's skipfield to 0, rather than bulk-initialize to non-zero then subsequently change individual skipfield nodes to 0 upon insertion - which is obviously slower. Defining unconstructed elements as 0 has no impact on iteration since they're after end(). Note that this definition is violated slightly during splice: unconstructed element nodes at the end of the destination hive's back block will have their corresponding skipfield nodes flipped to 'erased' in order to make iteration work, because they will not longer be after end() once the source hive's blocks are appended.
	// (4) There will always be one additional skipfield node allocated compared to the group's number of elements. This ensures a faster ++ iterator operation (fewer checks are required when it is present). The extra node is unused and always 0, but checked, and not having it will result in out-of-bounds memory errors.


	struct group
	{
		skipfield_pointer_type					skipfield;			// Skipfield storage. The element and skipfield arrays are allocated contiguously, in a single allocation, in this implementation, hence the skipfield pointer also functions as a 'one-past-end' pointer for the elements array. This is present before elements in the group struct as it is referenced constantly by the ++ operator, hence having it first results in a minor performance increase.
		group_pointer_type						next_group;			// Next group in the linked list of all groups. nullptr if no following group. 2nd in struct because it is so frequently used during iteration.
		const aligned_struct_pointer_type	elements;			// Element storage.
		group_pointer_type						previous_group;		// Previous group in the linked list of all groups. nullptr if no preceding group. And yes, there is a small but repeatable benchmark performance difference to placing the member here, instead of with next_group, due to the fact that it's used less. Not an arbitrary decision.
		skipfield_type 							free_list_head;		// The index of the last erased element in the group. The last erased element will, in turn, contain the number of the index of the next erased element, and so on. If this is == maximum skipfield_type value then free_list is empty ie. no erasures have occurred in the group (or if they have, the erased locations have subsequently been reused via insert/emplace/assign).
		const skipfield_type 					capacity;			// The element capacity of this particular group - can also be calculated from reinterpret_cast<aligned_pointer_type>(group->skipfield) - group->elements, however this space is effectively free due to struct padding and the sizeof(skipfield_type), and calculating it once is faster in benchmarking.
		skipfield_type 							size; 				// The total number of active elements in group - changes with insert and erase commands - used to check for empty group in erase function, as an indication to remove the group. Also used in combination with capacity to check if group is full, which is used in the next/previous/advance/distance overloads, and range-erase.
		group_pointer_type						erasures_list_next_group, erasures_list_previous_group; // The next and previous groups in the list of groups with erasures ie. with active erased-element free lists. nullptr if no next or previous group.
		size_type									group_number;		// Used for comparison (> < >= <= <=>) iterator operators (used by distance function and user).



		group(aligned_struct_allocator_type &aligned_struct_allocator, const skipfield_type elements_per_group, const group_pointer_type previous):
			next_group(nullptr),
			elements(std::allocator_traits<aligned_struct_allocator_type>::allocate(aligned_struct_allocator, get_aligned_block_capacity(elements_per_group))),
			previous_group(previous),
			free_list_head(std::numeric_limits<skipfield_type>::max()),
			capacity(elements_per_group),
			size(1),
			erasures_list_next_group(nullptr),
			erasures_list_previous_group(nullptr),
			group_number((previous == nullptr) ? 0 : previous->group_number + 1u)
		{
			skipfield = pointer_cast<skipfield_pointer_type>(front() + elements_per_group);
			std::memset(std::to_address(skipfield), 0, sizeof(skipfield_type) * (static_cast<size_type>(elements_per_group) + 1u));
		}



		void reset(const skipfield_type increment, const group_pointer_type next, const group_pointer_type previous, const size_type group_num) noexcept
		{
			next_group = next;
			free_list_head = std::numeric_limits<skipfield_type>::max();
			previous_group = previous;
			size = increment;
			erasures_list_next_group = nullptr;
			erasures_list_previous_group = nullptr;
			group_number = group_num;

			std::memset(std::to_address(skipfield), 0, sizeof(skipfield_type) * static_cast<size_type>(capacity)); // capacity + 1 is not necessary here as the final skipfield node is never written to after initialization
		}



		bool no_erasures() const noexcept
		{
			return free_list_head == std::numeric_limits<skipfield_type>::max();
		}



		aligned_pointer_type front() const noexcept
		{
			return pointer_cast<aligned_pointer_type>(elements);
		}



		aligned_pointer_type first_element() const noexcept
		{
			return front() + *skipfield;
		}



		aligned_pointer_type past_back() const noexcept
		{
			return pointer_cast<aligned_pointer_type>(skipfield);
		}
	};



	// Hive member variables:

	[[no_unique_address]] Allocator element_allocator;
	iterator 				end_iterator, begin_iterator;
	group_pointer_type	erasure_groups_head,		// Head of doubly-linked list of groups which have erased-element memory locations available for re-use
								unused_groups_head;		// Head of singly-linked list of reserved groups retained by erase()/clear() or created by reserve()
	size_type				total_size, total_capacity;
	skipfield_type 		min_block_capacity, max_block_capacity;

	[[no_unique_address]] group_allocator_type group_allocator;
	[[no_unique_address]] aligned_struct_allocator_type aligned_struct_allocator;
	[[no_unique_address]] tuple_allocator_type tuple_allocator;



	static constexpr size_t max_size_static() noexcept
	{
		if constexpr (requires { typename std::integral_constant<size_t, std::allocator_traits<Allocator>::max_size(Allocator())>; })
			return std::allocator_traits<Allocator>::max_size(Allocator());
		else
			return std::numeric_limits<size_type>::max() / sizeof(element_type);
	}



	// Adaptive minimum based around aligned size, sizeof(group) and sizeof(hive):
	static constexpr skipfield_type block_capacity_default_min() noexcept
	{
		const skipfield_type adaptive_size = static_cast<skipfield_type>(((sizeof(hive) + sizeof(group)) * 2) / sizeof(aligned_element_struct));
		const skipfield_type max_block_capacity = block_capacity_default_max(); // Necessary to check against in situations with > 64bit pointer sizes and small sizeof(T)
		return std::min(std::max(static_cast<skipfield_type>(8), adaptive_size), max_block_capacity);
	}



	// Adaptive maximum based on numeric_limits and best outcome from multiple benchmark's (on balance) in terms of memory usage and performance:
	static constexpr skipfield_type block_capacity_default_max() noexcept
	{
		return static_cast<skipfield_type>(std::min(std::min(static_cast<size_t>(std::numeric_limits<skipfield_type>::max()), static_cast<size_t>(8192u)), max_size_static()));
	}



	static constexpr void check_capacities_conformance(const hive_limits capacities)
	{
		if (!is_within_hard_limits(capacities))
		{
			#ifdef PLF_HIVE_EXCEPTIONS_SUPPORT
				throw std::invalid_argument("Invalid hive block capacity limits");
			#else
				std::terminate();
			#endif
		}
	}



	void blank() noexcept
	{
		end_iterator = {};
		begin_iterator = {};
		erasure_groups_head = nullptr;
		unused_groups_head = nullptr;
		total_size = 0;
		total_capacity = 0;
	}



		template <class InputIterator>
	void append(InputIterator first, size_type size)
	{
		reserve(size);
		for (; size != 0; --size, ++first)
			emplace(*first);
	}


public:

	static constexpr hive_limits block_capacity_default_limits() noexcept
	{
		return hive_limits(block_capacity_default_min(), block_capacity_default_max());
	}


	constexpr explicit hive(const Allocator &alloc) noexcept:
		element_allocator(alloc),
		erasure_groups_head(nullptr),
		unused_groups_head(nullptr),
		total_size(0),
		total_capacity(0),
		min_block_capacity(block_capacity_default_min()),
		max_block_capacity(block_capacity_default_max()),
		group_allocator(alloc),
		aligned_struct_allocator(alloc),
		tuple_allocator(alloc)
	{}


	constexpr hive() noexcept(noexcept(Allocator())):
		hive(Allocator())
	{}


	constexpr hive(hive_limits block_limits, const Allocator &alloc):
		hive(alloc)
	{
		check_capacities_conformance(block_limits);
		min_block_capacity = static_cast<skipfield_type>(block_limits.min);
		max_block_capacity = static_cast<skipfield_type>(block_limits.max);
	}


	constexpr explicit hive(hive_limits block_limits):
		hive(block_limits, Allocator())
	{}


	hive(const hive &source, const std::type_identity_t<Allocator> &alloc):
		hive(source.block_capacity_limits(), alloc)
	{
		append(source.begin(), source.size());
	}


	hive(const hive &source):
		hive(source, std::allocator_traits<Allocator>::select_on_container_copy_construction(source.element_allocator))
	{}


	hive(hive &&source, const std::type_identity_t<Allocator> &alloc):
		hive(source.block_capacity_limits(), alloc)
	{
		if constexpr (std::allocator_traits<Allocator>::is_always_equal::value)
			take_blocks(source);
		else if (alloc == source.get_allocator())
			take_blocks(source);
		else
		{
			append(std::make_move_iterator(source.begin()), source.size());
			source.reset();
		}
	}


	hive(hive &&source) noexcept:
		element_allocator(std::move(source.element_allocator)),
		end_iterator(source.end_iterator),
		begin_iterator(source.begin_iterator),
		erasure_groups_head(source.erasure_groups_head),
		unused_groups_head(source.unused_groups_head),
		total_size(source.total_size),
		total_capacity(source.total_capacity),
		min_block_capacity(source.min_block_capacity),
		max_block_capacity(source.max_block_capacity),
		group_allocator(std::move(source.group_allocator)),
		aligned_struct_allocator(std::move(source.aligned_struct_allocator)),
		tuple_allocator(std::move(source.tuple_allocator))
	{
		source.blank();
	}


	hive(size_type n, const element_type &value, hive_limits limits, const Allocator &alloc = Allocator()):
		hive(limits, alloc)
	{
		insert(n, value);
	}


	hive(size_type n, const element_type &value, const Allocator &alloc = Allocator()):
		hive(n, value, block_capacity_default_limits(), alloc)
	{}


	hive(size_type n, hive_limits limits, const Allocator &alloc = Allocator()):
		hive(limits, alloc)
	{
		reserve(n);
		for (; n != 0; --n)
			emplace();
	}


	explicit hive(size_type n, const Allocator &alloc = Allocator()):
		hive(n, block_capacity_default_limits(), alloc)
	{}


	template <class InputIterator> requires (!std::is_integral_v<InputIterator>)
	hive(InputIterator first, InputIterator last, hive_limits limits, const Allocator &alloc = Allocator()):
		hive(limits, alloc)
	{
		insert(std::move(first), std::move(last));
	}


	template <class InputIterator> requires (!std::is_integral_v<InputIterator>)
	hive(InputIterator first, InputIterator last, const Allocator &alloc = Allocator()):
		hive(std::move(first), std::move(last), block_capacity_default_limits(), alloc)
	{}


	hive(std::initializer_list<element_type> elements, hive_limits limits, const Allocator &alloc = Allocator()):
		hive(limits, alloc)
	{
		append(elements.begin(), static_cast<size_type>(elements.size()));
	}


	hive(std::initializer_list<element_type> elements, const Allocator &alloc = Allocator()):
		hive(elements, block_capacity_default_limits(), alloc)
	{}


	#ifdef __cpp_lib_ranges_to_container
	template <impl::hive_compatible_range<element_type> Range>
	hive(std::from_range_t, Range &&range, hive_limits limits, const Allocator &alloc = Allocator()):
		hive(limits, alloc)
	{
		insert_range(std::forward<Range>(range));
	}


	template <impl::hive_compatible_range<element_type> Range>
	hive(std::from_range_t, Range &&range, const Allocator &alloc = Allocator()):
		hive(std::from_range, std::forward<Range>(range), block_capacity_default_limits(), alloc)
	{}
	#endif


	// Iterators:

	iterator begin() noexcept
	{
		return total_size == 0 ? iterator{} : begin_iterator;
	}



	const_iterator begin() const noexcept
	{
		return cbegin();
	}



	iterator end() noexcept
	{
		return total_size == 0 ? iterator{} : end_iterator;
	}



	const_iterator end() const noexcept
	{
		return cend();
	}



	const_iterator cbegin() const noexcept
	{
		return total_size == 0 ? const_iterator{} : const_iterator(begin_iterator);
	}



	const_iterator cend() const noexcept
	{
		return total_size == 0 ? const_iterator{} : const_iterator(end_iterator);
	}



	reverse_iterator rbegin() noexcept
	{
		return reverse_iterator(end());
	}



	const_reverse_iterator rbegin() const noexcept
	{
		return crbegin();
	}



	reverse_iterator rend() noexcept
	{
		return reverse_iterator(begin());
	}



	const_reverse_iterator rend() const noexcept
	{
		return crend();
	}



	const_reverse_iterator crbegin() const noexcept
	{
		return const_reverse_iterator(cend());
	}



	const_reverse_iterator crend() const noexcept
	{
		return const_reverse_iterator(cbegin());
	}



	~hive() noexcept
	{
		destroy_all_data();
	}




private:

	group_pointer_type allocate_new_group(const skipfield_type elements_per_group, const group_pointer_type previous = nullptr)
	{
		if (max_size() - total_capacity < elements_per_group) // Just in case max_size is a lower amount than the actual memory available (uncommon platform). Comparison avoids overflow.
		{
			#ifdef PLF_HIVE_EXCEPTIONS_SUPPORT
				throw std::length_error("New block allocation would create capacity greater than max_size()");
			#else
				std::terminate();
			#endif
		}

		const group_pointer_type new_group = std::allocator_traits<group_allocator_type>::allocate(group_allocator, 1);
		total_capacity += elements_per_group;

		#ifdef PLF_HIVE_EXCEPTIONS_SUPPORT
			try
			{
				std::allocator_traits<group_allocator_type>::construct(group_allocator, std::to_address(new_group), aligned_struct_allocator, elements_per_group, previous);
			}
			catch (...)
			{
				std::allocator_traits<group_allocator_type>::deallocate(group_allocator, new_group, 1);
				total_capacity -= elements_per_group;
				throw;
			}
		#else
			std::allocator_traits<group_allocator_type>::construct(group_allocator, std::to_address(new_group), aligned_struct_allocator, elements_per_group, previous);
		#endif

		return new_group;
	}



	void deallocate_group(const group_pointer_type the_group) noexcept
	{
		std::allocator_traits<aligned_struct_allocator_type>::deallocate(aligned_struct_allocator, the_group->elements, get_aligned_block_capacity(the_group->capacity));
		std::allocator_traits<group_allocator_type>::destroy(group_allocator, std::to_address(the_group));
		std::allocator_traits<group_allocator_type>::deallocate(group_allocator, the_group, 1);
	}



	void deallocate_group_remove_capacity(const group_pointer_type the_group) noexcept
	{
		total_capacity -= the_group->capacity;
		deallocate_group(the_group);
	}



	constexpr void destroy_element([[maybe_unused]] const aligned_pointer_type element) noexcept
	{
		if constexpr (needs_destroy) // to avoid codegen in this function for trivial types
		{
			std::allocator_traits<Allocator>::destroy(element_allocator, std::launder(reinterpret_cast<element_type *>(element)));
		}
	}



	void destroy_remainder([[maybe_unused]] const_iterator it) noexcept
	{
		if constexpr (needs_destroy)
		{
			if (it == end_iterator) return;

			// Destroy from the supplied position through the end of its group.
			destroy_via_skipfield(it, (it.group_pointer == end_iterator.group_pointer) ? end_iterator.element_pointer : it.group_pointer->past_back());

			while (it.group_pointer != end_iterator.group_pointer) // The remaining groups are destroyed a group at a time, so that groups without erasures are destroyed as plain arrays
			{
				it.group_pointer = it.group_pointer->next_group;
				it.set_to_first_element_in_group();
				destroy_group(it, (it.group_pointer == end_iterator.group_pointer) ? end_iterator.element_pointer : it.group_pointer->past_back());
			}
		}
	}



	// Destroys the non-erased elements in [current, end) of current's group, via the skipfield:
	void destroy_via_skipfield(const_iterator current, const aligned_pointer_type end) noexcept
	{
		if constexpr (needs_destroy)
		{
			do
			{
				destroy_element(current.element_pointer);
				current.element_pointer += static_cast<size_type>(*++current.skipfield_pointer) + 1u;
				current.skipfield_pointer += *current.skipfield_pointer;
			} while (current.element_pointer != end);
		}
	}



	// Destroys the non-erased elements in [current, end) of current's group. A group without erasures is destroyed as a plain array:
	void destroy_group(const_iterator current, const aligned_pointer_type end) noexcept
	{
		if constexpr (needs_destroy)
		{
			if (current.group_pointer->no_erasures())
			{
				aligned_pointer_type element = current.element_pointer;

				do
				{
					destroy_element(element);
				} while (++element != end);
			}
			else
			{
				destroy_via_skipfield(current, end);
			}
		}
	}



	void destroy_dealloc_begin_group(const aligned_pointer_type end) noexcept
	{
		destroy_group(begin_iterator, end);
		deallocate_group(begin_iterator.group_pointer);
	}



	void destroy_all_data() noexcept
	{
		if (begin_iterator.group_pointer != nullptr)
		{
			end_iterator.group_pointer->next_group = unused_groups_head; // Link used and unused_group lists together

			if constexpr (needs_destroy)
			{
				if (total_size != 0)
				{
					while (begin_iterator.group_pointer != end_iterator.group_pointer) // Erase elements without bothering to update skipfield - much faster:
					{
						const group_pointer_type next_group = begin_iterator.group_pointer->next_group;
						destroy_dealloc_begin_group(begin_iterator.group_pointer->past_back());
						begin_iterator.group_pointer = next_group;
						begin_iterator.set_to_first_element_in_group();
					}

					destroy_dealloc_begin_group(end_iterator.element_pointer);
					begin_iterator.group_pointer = unused_groups_head;
				}
			}

			while (begin_iterator.group_pointer != nullptr)
			{
				const group_pointer_type next_group = begin_iterator.group_pointer->next_group;
				deallocate_group(begin_iterator.group_pointer);
				begin_iterator.group_pointer = next_group;
			}
		}
	}



	void initialize(const skipfield_type first_group_size)
	{
		end_iterator.group_pointer = begin_iterator.group_pointer = allocate_new_group(first_group_size);
		end_iterator.element_pointer = begin_iterator.element_pointer = begin_iterator.group_pointer->front();
		end_iterator.skipfield_pointer = begin_iterator.skipfield_pointer = begin_iterator.group_pointer->skipfield;
	}



	void edit_free_list(const skipfield_pointer_type location, const skipfield_type value) noexcept
	{
		std::construct_at(location, value);
	}



	void edit_free_list_prev(const aligned_pointer_type location, const skipfield_type value) noexcept // Write to the 'previous erased element' index in the erased element memory location
	{
		edit_free_list(pointer_cast<skipfield_pointer_type>(location), value);
	}



	void edit_free_list_next(const aligned_pointer_type location, const skipfield_type value) noexcept // Ditto 'next'
	{
		edit_free_list(pointer_cast<skipfield_pointer_type>(location) + 1, value);
	}



	void edit_free_list_head(const aligned_pointer_type location, const skipfield_type value) noexcept
	{
		const skipfield_pointer_type converted_location = pointer_cast<skipfield_pointer_type>(location);
		edit_free_list(converted_location, value);
		edit_free_list(converted_location + 1, std::numeric_limits<skipfield_type>::max());
	}



	void reset() noexcept
	{
		destroy_all_data();
		blank();
	}



	void update_skipblock(const iterator &new_location, const skipfield_type prev_free_list_index) noexcept
	{
		const skipfield_type new_value = static_cast<skipfield_type>(*(new_location.skipfield_pointer) - 1);

		if (new_value != 0) // ie. skipfield was not originally length 1, hence we need to truncate it
		{
			// set (new) start and (original) end of skipblock to new value:
			*(new_location.skipfield_pointer + new_value) = *(new_location.skipfield_pointer + 1) = new_value;

			// transfer free list node to new start node:
			++(erasure_groups_head->free_list_head);

			if (prev_free_list_index != std::numeric_limits<skipfield_type>::max()) // ie. not the tail free list node
			{
				edit_free_list_next(new_location.group_pointer->front() + prev_free_list_index, erasure_groups_head->free_list_head);
			}

			edit_free_list_head(new_location.element_pointer + 1, prev_free_list_index);
		}
		else // single-node skipblock, remove skipblock
		{
			erasure_groups_head->free_list_head = prev_free_list_index;

			if (prev_free_list_index != std::numeric_limits<skipfield_type>::max()) // ie. not the last free list node
			{
				edit_free_list_next(new_location.group_pointer->front() + prev_free_list_index, std::numeric_limits<skipfield_type>::max());
			}
			else // remove this group from the list of groups with erasures
			{
				erasure_groups_head = erasure_groups_head->erasures_list_next_group; // update_skipblock is only used within insert/emplace, where the head group is being used, so no need for additional checks here
			}
		}

		*(new_location.skipfield_pointer) = 0;
		++(new_location.group_pointer->size);

		if (new_location.group_pointer == begin_iterator.group_pointer && new_location.element_pointer < begin_iterator.element_pointer)
		{ /* ie. begin_iterator was moved forwards as the result of an erasure at some point, this erased element is before the current begin, hence, set current begin iterator to this element */
			begin_iterator = new_location;
		}

		++total_size;
	}



	void update_subsequent_group_numbers(size_type current_group_number, group_pointer_type update_group) noexcept
	{
		do
		{
			update_group->group_number = current_group_number++;
			update_group = update_group->next_group;
		} while (update_group != nullptr);
	}



	void reset_group_numbers() noexcept
	{
		update_subsequent_group_numbers(0, begin_iterator.group_pointer);
	}



	void reset_group_numbers_if_necessary() noexcept
	{
		if (end_iterator.group_pointer->group_number == std::numeric_limits<size_type>::max()) [[unlikely]]
		{
			reset_group_numbers();
		}
	}



	group_pointer_type reuse_unused_group() noexcept
	{
		const group_pointer_type reused_group = unused_groups_head;
		unused_groups_head = reused_group->next_group;
		reused_group->reset(1, nullptr, end_iterator.group_pointer, end_iterator.group_pointer->group_number + 1u);
		return reused_group;
	}



	template<typename pointer_type, typename... arguments>
	constexpr void construct_element(const pointer_type location, arguments &&... parameters)
		noexcept(noexcept(std::allocator_traits<Allocator>::construct(std::declval<Allocator &>(), static_cast<element_type *>(nullptr), std::declval<arguments>()...)))
	{
		std::allocator_traits<Allocator>::construct(element_allocator, reinterpret_cast<element_type *>(std::to_address(location)), std::forward<arguments>(parameters) ...);
	}



	template<typename... arguments>
	iterator emplace_implementation(arguments &&... parameters)
	{
		if (end_iterator.element_pointer != nullptr)
		{
			if (erasure_groups_head == nullptr)
			{
				if (end_iterator.element_pointer != end_iterator.group_pointer->past_back())
				{
					construct_element(end_iterator.element_pointer, std::forward<arguments>(parameters) ...);

					const iterator return_iterator = end_iterator;
					++end_iterator.element_pointer;
					++end_iterator.skipfield_pointer;
					++(end_iterator.group_pointer->size);
					++total_size;

					return return_iterator;
				}

				reset_group_numbers_if_necessary();
				group_pointer_type next_group;

				if (unused_groups_head == nullptr)
				{
					next_group = allocate_new_group(static_cast<skipfield_type>(std::min(total_size, static_cast<size_type>(max_block_capacity))), end_iterator.group_pointer);

					#ifdef PLF_HIVE_EXCEPTIONS_SUPPORT
						if constexpr (!noexcept(construct_element(next_group->elements, std::forward<arguments>(parameters)...)))
						{
							try
							{
								construct_element(next_group->elements, std::forward<arguments>(parameters) ...);
							}
							catch (...)
							{
								deallocate_group_remove_capacity(next_group);
								throw;
							}
						}
						else
					#endif
					{
						construct_element(next_group->elements, std::forward<arguments>(parameters) ...);
					}
				}
				else
				{
					construct_element(unused_groups_head->elements, std::forward<arguments>(parameters) ...);
					next_group = reuse_unused_group();
				}

				end_iterator.group_pointer->next_group = next_group;
				end_iterator.group_pointer = next_group;
				end_iterator.element_pointer = next_group->front() + 1;
				end_iterator.skipfield_pointer = next_group->skipfield + 1;
				++total_size;

				return iterator(next_group, next_group->front(), next_group->skipfield);
			}
			else
			{
				const iterator new_location(erasure_groups_head, erasure_groups_head->front() + erasure_groups_head->free_list_head, erasure_groups_head->skipfield + erasure_groups_head->free_list_head);

				// We always reuse the element at the start of the skipblock, this is also where the free-list information for that skipblock is stored. Get the previous free-list node's index from this memory space, before we write to our element to it. 'Next' index is always the free_list_head in this situation (as represented by the maximum value of the skipfield type) here so we don't need to obtain it:
				const skipfield_type prev_free_list_index = *pointer_cast<skipfield_pointer_type>(new_location.element_pointer);

				#ifdef PLF_HIVE_EXCEPTIONS_SUPPORT
					if constexpr (!noexcept(construct_element(new_location.element_pointer, std::forward<arguments>(parameters)...)))
					{
						try
						{
							construct_element(new_location.element_pointer, std::forward<arguments>(parameters) ...);
						}
						catch (...)
						{
							edit_free_list_head(new_location.element_pointer, prev_free_list_index);
							throw;
						}
					}
					else
				#endif
				{
					construct_element(new_location.element_pointer, std::forward<arguments>(parameters) ...);
				}

				update_skipblock(new_location, prev_free_list_index);
				return new_location;
			}
		}
		else
		{
			initialize(min_block_capacity);

			#ifdef PLF_HIVE_EXCEPTIONS_SUPPORT
				if constexpr (!noexcept(construct_element(end_iterator.element_pointer, std::forward<arguments>(parameters)...)))
				{
					try
					{
						construct_element(end_iterator.element_pointer++, std::forward<arguments>(parameters) ...);
					}
					catch (...)
					{
						reset();
						throw;
					}
				}
				else
			#endif
			{
				construct_element(end_iterator.element_pointer++, std::forward<arguments>(parameters) ...);
			}

			++end_iterator.skipfield_pointer;
			total_size = 1;
			return begin_iterator;
		}
	}




public:


	template<typename... arguments>
	iterator emplace(arguments &&... parameters)
	{
		return emplace_implementation(std::forward<arguments>(parameters) ...);
	}



	template<typename... arguments>
	iterator emplace_hint([[maybe_unused]] const_iterator hint, arguments &&... parameters) // Note: hint is ignored, it exists purely to serve other standard library functions like insert_iterator
	{
		return emplace_implementation(std::forward<arguments>(parameters) ...);
	}



	iterator insert(const element_type &element)
	{
		return emplace_implementation(element);
	}



	iterator insert([[maybe_unused]] const_iterator hint, const element_type &element)
	{
		return emplace_implementation(element);
	}



	iterator insert(element_type &&element)
	{
		return emplace_implementation(std::move(element));
	}



	iterator insert([[maybe_unused]] const_iterator hint, element_type &&element)
	{
		return emplace_implementation(std::move(element));
	}



private:


	void add_to_groups_with_erasures_list(const group_pointer_type group_to_add) noexcept
	{
		group_to_add->erasures_list_next_group = erasure_groups_head;

		if (erasure_groups_head != nullptr)
		{
			erasure_groups_head->erasures_list_previous_group = group_to_add;
		}

		erasure_groups_head = group_to_add;
	}



	void remove_from_groups_with_erasures_list(const group_pointer_type group_pointer) noexcept
	{
		if (group_pointer != erasure_groups_head)
		{
			group_pointer->erasures_list_previous_group->erasures_list_next_group = group_pointer->erasures_list_next_group;

			if (group_pointer->erasures_list_next_group != nullptr)
			{
				group_pointer->erasures_list_next_group->erasures_list_previous_group = group_pointer->erasures_list_previous_group;
			}
		}
		else
		{
			erasure_groups_head = erasure_groups_head->erasures_list_next_group;
		}
	}



	void remove_from_groups_with_erasures_list_if_necessary(const group_pointer_type group_pointer) noexcept
	{
		if (!group_pointer->no_erasures()) remove_from_groups_with_erasures_list(group_pointer);
	}



	void reset_only_group_left(const group_pointer_type group_pointer) noexcept
	{
		erasure_groups_head = nullptr;
		group_pointer->reset(0, nullptr, nullptr, 0);

		// Reset begin and end iterators:
		end_iterator.element_pointer = begin_iterator.element_pointer = group_pointer->front();
		end_iterator.skipfield_pointer = begin_iterator.skipfield_pointer = group_pointer->skipfield;
	}



	void add_to_unused_groups_list(group * const group_pointer) noexcept
	{
		group_pointer->next_group = unused_groups_head;
		unused_groups_head = group_pointer;
	}



public:

	iterator erase(const_iterator it) // if uninitialized/invalid iterator supplied, function could generate an exception
	{
		assert(total_size != 0);
		assert(it.group_pointer != nullptr); // ie. not uninitialized iterator
		assert(it.element_pointer != end_iterator.element_pointer); // ie. != end()
		assert(*(it.skipfield_pointer) == 0); // ie. element pointed to by iterator has not been erased previously

		if constexpr (needs_destroy)
		{
			destroy_element(it.element_pointer);
		}

		--total_size;

		if (--(it.group_pointer->size) != 0) // ie. non-empty group at this point in time, don't consolidate
		{
			// Code logic for following section:
			// ---------------------------------
			// If current skipfield node has no skipblock on either side, create new skipblock of size 1
			// If node only has skipblock on left, set current node and start node of the skipblock to left node value + 1.
			// If node only has skipblock on right, make this node the start node of the skipblock and update end node
			// If node has skipblocks on left and right, set start node of left skipblock and end node of right skipblock to the values of the left + right nodes + 1

			// Optimization explanation:
			// The contextual logic below is the same as that in the insert() functions but in this case the value of the current skipfield node will always be
			// zero (since it is not yet erased), meaning no additional manipulations are necessary for the previous skipfield node comparison - we only have to check against zero
			const skipfield_type prev_skipfield = *(it.skipfield_pointer - (it.skipfield_pointer != it.group_pointer->skipfield)); // true if previous node is erased or this node is at beginning of skipfield
			const skipfield_type after_skipfield = *(it.skipfield_pointer + 1);	// NOTE: boundary test (checking against end-of-elements) is able to be skipped due to the extra skipfield node (compared to element field) - which is present to enable faster iterator operator ++ operations

			if ((prev_skipfield == 0) & (after_skipfield == 0)) // no consecutive erased elements
			{
				*it.skipfield_pointer = 1; // solo skipped node
				const skipfield_type index = static_cast<skipfield_type>(it.element_pointer - it.group_pointer->front());

				if (!it.group_pointer->no_erasures())
				{
					edit_free_list_next(it.group_pointer->front() + it.group_pointer->free_list_head, index); // set prev free list head's 'next index' number to the index of the current element
				}
				else
				{
					add_to_groups_with_erasures_list(it.group_pointer);
				}

				edit_free_list_head(it.element_pointer, it.group_pointer->free_list_head);
				it.group_pointer->free_list_head = index;
			}
			else if ((prev_skipfield != 0) & (after_skipfield == 0)) // previous erased consecutive elements, none following
			{
				*(it.skipfield_pointer - prev_skipfield) = *it.skipfield_pointer = static_cast<skipfield_type>(prev_skipfield + 1);
			}
			else if ((prev_skipfield == 0) & (after_skipfield != 0)) // following erased consecutive elements, none preceding
			{
				*(it.skipfield_pointer + after_skipfield) = *(it.skipfield_pointer) = after_skipfield + 1;

				const skipfield_type following_previous = *(pointer_cast<skipfield_pointer_type>(it.element_pointer + 1));
				const skipfield_type following_next = *(pointer_cast<skipfield_pointer_type>(it.element_pointer + 1) + 1);
				edit_free_list_prev(it.element_pointer, following_previous);
				edit_free_list_next(it.element_pointer, following_next);

				const skipfield_type index = static_cast<skipfield_type>(it.element_pointer - it.group_pointer->front());

				if (following_previous != std::numeric_limits<skipfield_type>::max())
				{
					edit_free_list_next(it.group_pointer->front() + following_previous, index); // Set next index of previous free list node to this node's 'next' index
				}

				if (following_next != std::numeric_limits<skipfield_type>::max())
				{
					edit_free_list_prev(it.group_pointer->front() + following_next, index);	// Set previous index of next free list node to this node's 'previous' index
				}
				else
				{
					it.group_pointer->free_list_head = index;
				}
			}
			else // both preceding and following consecutive erased elements - erased element is between two skipblocks
			{
				*(it.skipfield_pointer) = 1; // This line necessary in order for get_iterator() to work - ensures that erased element skipfield nodes are always non-zero

				// Join the skipblocks
				*(it.skipfield_pointer - prev_skipfield) = *(it.skipfield_pointer + after_skipfield) = static_cast<skipfield_type>(prev_skipfield + after_skipfield + 1);

				// Remove the following skipblock's entry from the free list
				const skipfield_type following_previous = *(pointer_cast<skipfield_pointer_type>(it.element_pointer + 1));
				const skipfield_type following_next = *(pointer_cast<skipfield_pointer_type>(it.element_pointer + 1) + 1);

				if (following_previous != std::numeric_limits<skipfield_type>::max())
				{
					edit_free_list_next(it.group_pointer->front() + following_previous, following_next); // Set next index of previous free list node to this node's 'next' index
				}

				if (following_next != std::numeric_limits<skipfield_type>::max())
				{
					edit_free_list_prev(it.group_pointer->front() + following_next, following_previous); // Set previous index of next free list node to this node's 'previous' index
				}
				else
				{
					it.group_pointer->free_list_head = following_previous;
				}
			}

			iterator return_iterator(it.group_pointer, it.element_pointer + after_skipfield + 1, it.skipfield_pointer + after_skipfield + 1);

			if (return_iterator.element_pointer == it.group_pointer->past_back() && it.group_pointer != end_iterator.group_pointer)
			{
				return_iterator.group_pointer = it.group_pointer->next_group;
				return_iterator.set_to_first_element_in_group();
			}

			if (it.element_pointer == begin_iterator.element_pointer) begin_iterator = return_iterator; // If original iterator was first element in hive, update it's value with the next non-erased element:

			return return_iterator;
		}

		// else: group is empty, consolidate groups
		const bool in_back_group = (it.group_pointer == end_iterator.group_pointer), in_front_group = (it.group_pointer == begin_iterator.group_pointer);

		if (in_back_group & in_front_group) // ie. only group in hive
		{
			// Reset skipfield and free list rather than clearing - leads to fewer allocations/deallocations:
			reset_only_group_left(it.group_pointer);
			return {};
		}
		else if ((!in_back_group) & in_front_group) // ie. Remove first group, change first group to next group
		{
			begin_iterator.group_pointer = it.group_pointer->next_group; // Make the next group the first group
			begin_iterator.set_to_first_element_in_group();
			begin_iterator.group_pointer->previous_group = nullptr; // Cut off this group from the chain
			// note: end iterator only needs to be changed if the deleted group was the final group in the chain ie. not in this case

			remove_from_groups_with_erasures_list(it.group_pointer); // Not a back group, so will always have prior erasures at this point.
			deallocate_group_remove_capacity(it.group_pointer);

			return begin_iterator;
		}
		else if (!(in_back_group | in_front_group)) // this is a non-first group but not final group in chain: delete the group, then link previous group to the next group in the chain:
		{
			it.group_pointer->next_group->previous_group = it.group_pointer->previous_group;
			const group_pointer_type return_group = it.group_pointer->previous_group->next_group = it.group_pointer->next_group; // close the chain, removing this group from it
			remove_from_groups_with_erasures_list(it.group_pointer); // As above, not a back group, so will always have prior erasures here.

			if (it.group_pointer->next_group != end_iterator.group_pointer)
			{
				deallocate_group_remove_capacity(it.group_pointer);
			}
			else
			{
				add_to_unused_groups_list(it.group_pointer);
			}

			// Return next group's first non-erased element:
			return iterator(return_group, return_group->front() + *(return_group->skipfield), return_group->skipfield + *(return_group->skipfield));
		}
		else // this is a non-first group and the final group in the chain
		{
			remove_from_groups_with_erasures_list_if_necessary(it.group_pointer); // Will not have prior erasures if only one element was ever inserted into this group and that was the element we erased.
			it.group_pointer->previous_group->next_group = nullptr;
			end_iterator.group_pointer = it.group_pointer->previous_group; // end iterator needs to be changed as element supplied was the back element of the hive
			end_iterator.set_to_past_back_of_group();
			add_to_unused_groups_list(it.group_pointer);
			return end_iterator;
		}
	}



private:


	void partially_erase_group(const const_iterator &start, const aligned_pointer_type end)
	{
		// For the partial block erasures, we have to remove the existing skipblocks within the range from the intra-block free list of skipblocks. However if there're no erasures in the block, we can avoid doing so.
		const_iterator current = start;
		skipfield_type erasure_count = 0;

		// First erase all elements until end of block & remove all skipblocks post-initial position from the free_list. Then, either update preceding skipblock or create new one:

		if (start.group_pointer->no_erasures())
		{
			erasure_count += static_cast<skipfield_type>(end - start.element_pointer);
			add_to_groups_with_erasures_list(start.group_pointer);

			if constexpr (needs_destroy)
			{
				do // Avoid checking skipfield as there are no erased elements
				{
					destroy_element(current.element_pointer);
				} while (++current.element_pointer != end);
			}
		}
		else
		{
			do // we already know here that first element is not erased
			{
				if constexpr (needs_destroy) destroy_element(current.element_pointer);

				++erasure_count;
				++current.element_pointer;
				++current.skipfield_pointer;

				if (*current.skipfield_pointer != 0)
				{
					// jump over and remove skipblock
					const skipfield_type prev_free_list_index = *(pointer_cast<skipfield_pointer_type>(current.element_pointer));
					const skipfield_type next_free_list_index = *(pointer_cast<skipfield_pointer_type>(current.element_pointer) + 1);

					current.element_pointer += *(current.skipfield_pointer);
					current.skipfield_pointer += *(current.skipfield_pointer);

					if (next_free_list_index == std::numeric_limits<skipfield_type>::max() && prev_free_list_index == std::numeric_limits<skipfield_type>::max()) // if this is the last skipblock in the free list
					{
						current.group_pointer->free_list_head = std::numeric_limits<skipfield_type>::max();
						erasure_count += static_cast<skipfield_type>(end - current.element_pointer);

						if constexpr (needs_destroy)
						{
							while (current.element_pointer != end) destroy_element(current.element_pointer++); // Avoids checking skipfield, as there are no erased elements left in block
						}

						break; // end overall while loop
					}
					else if (next_free_list_index == std::numeric_limits<skipfield_type>::max()) // if this is the head of the free list
					{
						current.group_pointer->free_list_head = prev_free_list_index; // make free list head equal to next free list node
						edit_free_list_next(current.group_pointer->front() + prev_free_list_index, std::numeric_limits<skipfield_type>::max());
					}
					else // either a tail or middle free list node
					{
						edit_free_list_prev(current.group_pointer->front() + next_free_list_index, prev_free_list_index);

						if (prev_free_list_index != std::numeric_limits<skipfield_type>::max()) // ie. not the tail free list node
						{
							edit_free_list_next(current.group_pointer->front() + prev_free_list_index, next_free_list_index);
						}
					}
				}
			} while (current.element_pointer != end);
		}


		// Update jump-counting skipfield:
		const size_type distance_to_end = static_cast<skipfield_type>(end - start.element_pointer);
		const skipfield_type start_index = static_cast<skipfield_type>(start.element_pointer - start.group_pointer->front());
		const size_type previous_node_value = (start_index == 0) ? 0 : *(start.skipfield_pointer - 1);

		if (previous_node_value == 0) // start element is either at start of block, or previous element is non-erased so no adjacent skipblock
		{
			*(start.skipfield_pointer) = *(start.skipfield_pointer + distance_to_end - 1) = static_cast<skipfield_type>(distance_to_end); // set start and end node of skipblock

			if (!start.group_pointer->no_erasures())
			{
				edit_free_list_next(start.group_pointer->front() + start.group_pointer->free_list_head, start_index);
			}

			edit_free_list_head(start.element_pointer, start.group_pointer->free_list_head);
			start.group_pointer->free_list_head = start_index;

			if (distance_to_end > 2) // if the skipblock is longer than 2 nodes, fill in the middle nodes with non-zero values so that get_iterator() will work
			{
				std::memset(std::to_address(start.skipfield_pointer + 1), 1, sizeof(skipfield_type) * (distance_to_end - 2));
			}
		}
		else
		{
			// Just update existing skipblock, no need to create new free list node:
			*(start.skipfield_pointer - previous_node_value) = *(start.skipfield_pointer + distance_to_end - 1) = static_cast<skipfield_type>(previous_node_value + distance_to_end);

			if (distance_to_end > 1) // the start node is now a middle node of the joined skipblock, so fill it and any following middle nodes with non-zero values so that get_iterator() will work
			{
				std::memset(std::to_address(start.skipfield_pointer), 1, sizeof(skipfield_type) * (distance_to_end - 1));
			}
		}

		// Update group and hive size:
		start.group_pointer->size -= erasure_count;
		total_size -= erasure_count;
	}



public:


	// Range erase:

	iterator erase(const_iterator iterator1, const_iterator iterator2)
	{
		// General code logic: if iterator1 and iterator2 point to elements in the same block, we skip to code section 3 (final block).
		// If they aren't and iterator1 isn't the first non-erased element in first block, we erase part of that block and update accordingly in code Section 1.
		// If it is the first non-erased element, it gets handled in code section 2.
		// In code Section 2 we fully erase and remove all intermediate blocks which aren't the final block. This's optimal as we can just discard the blocks and not do any skipfield or free list updating.
		// In code Section 3 we either partially or fully erase (if iterator2 == end()) the final block in the supplied sequence. If iterator2 was the first non-erased element in it's block or iterator1 == iterator2, this is caught at this point and no action is taken.

		if (empty()) return {};
		assert(iterator1 <= iterator2);

		const_iterator current = iterator1;

		if (iterator1.group_pointer != iterator2.group_pointer)
		{
			// Section 1: process first block, if partial block erasure
			// ========================================================
			if (current.element_pointer != current.group_pointer->first_element()) // most common case
			{
				partially_erase_group(iterator1, iterator1.group_pointer->past_back());
				current.group_pointer = current.group_pointer->next_group;
			}


			// Section 2: remove all intermediate blocks before final block (including first block if it's a full block erasure rather than partial)
			// ====================================================================================================================================
			const group_pointer_type previous_group = current.group_pointer->previous_group;

			while (current.group_pointer != iterator2.group_pointer)
			{
				if constexpr (needs_destroy)
				{
					current.set_to_first_element_in_group();
					destroy_group(current, current.group_pointer->past_back());
				}

				remove_from_groups_with_erasures_list_if_necessary(current.group_pointer);
				total_size -= current.group_pointer->size;
				const group_pointer_type current_group = current.group_pointer;
				current.group_pointer = current.group_pointer->next_group;

				if (current_group != end_iterator.group_pointer && current_group->next_group != end_iterator.group_pointer)
				{
					deallocate_group_remove_capacity(current_group);
				}
				else
				{
					add_to_unused_groups_list(current_group);
				}
			}

			current.set_to_first_element_in_group();
			current.group_pointer->previous_group = previous_group; // Join this group to the previous non-removed group

			if (previous_group != nullptr)
			{
				previous_group->next_group = current.group_pointer;
			}
			else
			{
				begin_iterator = iterator(iterator2.group_pointer, iterator2.element_pointer, iterator2.skipfield_pointer); // This line is included primarily to avoid a secondary if statement within the if block below - it is not needed otherwise
			}
		}


		// Section 3: final block
		// =======================================================================
		// Code logic:
		// If not erasing entire final block, 1. Destruct elements (if non-trivial destructor), 2. add skipblock location to group's free list of skipblocks, and 3. update skipfield.
		// If erasing entire block, 1. Destruct elements (if non-trivial destructor), 2. if no elements left in hive reset the group, otherwise 3. reset end_iterator and remove group from groups-with-erasures list (if prior erasures are present).
		// Note: only way that entire block can be erased is if iterator2 == end() in this case, hence why we reset end_iterator.

		if (current.element_pointer != iterator2.element_pointer) // in case iterator2 was at beginning of it's block - also covers empty range case (first == last)
		{
			if (iterator2.element_pointer != end_iterator.element_pointer || current.element_pointer != current.group_pointer->first_element()) // ie. not erasing entire block. Second condition can only (potentially) be true if iterator1 & iterator2 are in same block.
			{
				partially_erase_group(current, iterator2.element_pointer);
				// Note: there is no need to check for an immediately-adjacent skipblock following the range, as that would imply that iterator2 pointed to an erased element,
				// making it an invalid iterator and unable to be supplied to erase().

				if (iterator1.element_pointer == begin_iterator.element_pointer)
				{
					begin_iterator = iterator(iterator2.group_pointer, iterator2.element_pointer, iterator2.skipfield_pointer);
				}
			}
			else // ie. full block erasure - this can only happen if iterator2 = end() - as it's not valid for an iterator to be pointing one-past the end of a block unless that is the current end().
			{
				if constexpr (needs_destroy)
				{
					destroy_group(current, iterator2.element_pointer);
				}

				if ((total_size -= current.group_pointer->size) != 0) // ie. hive is not empty
				{
					remove_from_groups_with_erasures_list_if_necessary(current.group_pointer);
					current.group_pointer->previous_group->next_group = current.group_pointer->next_group;
					end_iterator.group_pointer = current.group_pointer->previous_group;
					end_iterator.set_to_past_back_of_group();
					add_to_unused_groups_list(current.group_pointer);
				}
				else // ie. hive is now empty
				{
					// Reset skipfield and free list rather than clearing - leads to fewer allocations/deallocations:
					reset_only_group_left(current.group_pointer);
				}

				return end();
			}
		}

		return iterator(iterator2.group_pointer, iterator2.element_pointer, iterator2.skipfield_pointer);
	}



	void insert(size_type n, const element_type &value)
	{
		reserve_for_insert(n);
		for (; n != 0; --n)
			emplace(value);
	}


	template <class InputIterator> requires (!std::is_integral_v<InputIterator>)
	void insert(InputIterator first, InputIterator last)
	{
		for (; first != last; ++first)
			emplace(*first);
	}


	void insert(std::initializer_list<element_type> elements)
	{
		insert_range(elements);
	}


	template <impl::hive_compatible_range<element_type> Range>
	void insert_range(Range &&range)
	{
		if constexpr (std::ranges::sized_range<Range>)
			reserve_for_insert(std::ranges::size(range));

		for (auto &&element : range)
			emplace(std::forward<decltype(element)>(element));
	}


	void assign(size_type n, const element_type &value)
	{
		clear();
		insert(n, value);
	}


	template <class InputIterator> requires (!std::is_integral_v<InputIterator>)
	void assign(InputIterator first, InputIterator last)
	{
		clear();
		insert(std::move(first), std::move(last));
	}


	void assign(std::initializer_list<element_type> elements)
	{
		assign_range(elements);
	}


	template <impl::hive_compatible_range<element_type> Range>
	void assign_range(Range &&range)
	{
		clear();
		insert_range(std::forward<Range>(range));
	}


	[[nodiscard]] bool empty() const noexcept
	{
		return total_size == 0;
	}



	size_type size() const noexcept
	{
		return total_size;
	}



	size_type max_size() const noexcept
	{
		return std::allocator_traits<Allocator>::max_size(element_allocator);
	}



	size_type capacity() const noexcept
	{
		return total_capacity;
	}



private:

	static bool fits(hive_limits limits, const group_pointer_type &block) noexcept
	{
		return limits.min <= block->capacity && block->capacity <= limits.max;
	}


	void release_incompatible_reserved(hive_limits limits) noexcept
	{
		for (auto *link = &unused_groups_head; *link != nullptr;)
		{
			const auto block = *link;
			if (fits(limits, block))
				link = &block->next_group;
			else
			{
				*link = block->next_group;
				deallocate_group_remove_capacity(block);
			}
		}

		if (empty() && begin_iterator.group_pointer != nullptr && !fits(limits, begin_iterator.group_pointer))
		{
			deallocate_group_remove_capacity(begin_iterator.group_pointer);
			begin_iterator = end_iterator = {};
			if (unused_groups_head != nullptr)
			{
				begin_iterator.group_pointer = unused_groups_head;
				end_iterator.group_pointer = unused_groups_head;
				unused_groups_head = unused_groups_head->next_group;
				reset_only_group_left(begin_iterator.group_pointer);
			}
		}
	}


	void release_active_block(const group_pointer_type &block) noexcept
	{
		const auto previous = block->previous_group;
		const auto next = block->next_group;
		const_iterator first;
		first.group_pointer = block;
		first.set_to_first_element_in_group();
		destroy_group(first, next == nullptr ? end_iterator.element_pointer : block->past_back());
		remove_from_groups_with_erasures_list_if_necessary(block);
		total_size -= block->size;

		if (previous != nullptr)
			previous->next_group = next;
		else if (next != nullptr)
		{
			begin_iterator.group_pointer = next;
			begin_iterator.set_to_first_element_in_group();
		}
		else
			begin_iterator = {};

		if (next != nullptr)
			next->previous_group = previous;
		else if (previous != nullptr)
		{
			end_iterator.group_pointer = previous;
			end_iterator.set_to_past_back_of_group();
		}
		else
			end_iterator = {};

		deallocate_group_remove_capacity(block);
	}


public:

	void reshape(hive_limits limits)
	{
		check_capacities_conformance(limits);
		size_type relocating = 0, discarded_capacity = 0;
		if (!empty())
		{
			for (auto block = begin_iterator.group_pointer; block != nullptr; block = block->next_group)
			{
				if (!fits(limits, block))
				{
					relocating += block->size;
					discarded_capacity += block->capacity;
				}
			}
		}

		if (relocating != 0)
		{
			hive replacement(limits, get_allocator());
			replacement.reserve(relocating);
			for (auto block = unused_groups_head; block != nullptr; block = block->next_group)
				if (!fits(limits, block))
					discarded_capacity += block->capacity;

			if (total_capacity - discarded_capacity > max_size() - replacement.capacity())
				throw_capacity_error();

			for (auto it = begin(); it != end();)
			{
				const auto block = it.group_pointer;
				if (fits(limits, block))
				{
					it.group_pointer = block->next_group;
					if (it.group_pointer == nullptr)
						break;
					it.set_to_first_element_in_group();
				}
				else
				{
					do
					{
						replacement.emplace(std::move(*it));
						++it;
					} while (it.group_pointer == block && it != end());
				}
			}

			release_incompatible_reserved(limits);
			for (auto block = begin_iterator.group_pointer; block != nullptr;)
			{
				const auto next = block->next_group;
				if (!fits(limits, block))
					release_active_block(block);
				block = next;
			}

			min_block_capacity = static_cast<skipfield_type>(limits.min);
			max_block_capacity = static_cast<skipfield_type>(limits.max);
			splice(replacement);
		}
		else
		{
			release_incompatible_reserved(limits);
			min_block_capacity = static_cast<skipfield_type>(limits.min);
			max_block_capacity = static_cast<skipfield_type>(limits.max);
		}
	}


	constexpr hive_limits block_capacity_limits() const noexcept
	{
		return hive_limits(static_cast<size_t>(min_block_capacity), static_cast<size_t>(max_block_capacity));
	}



	static constexpr hive_limits block_capacity_hard_limits() noexcept
	{
		return hive_limits(3, std::min(static_cast<size_t>(std::numeric_limits<skipfield_type>::max()), max_size_static()));
	}


	static constexpr bool is_within_hard_limits(hive_limits limits) noexcept
	{
		const auto hard = block_capacity_hard_limits();
		return hard.min <= limits.min && limits.min <= limits.max && limits.max <= hard.max;
	}



	void clear() noexcept
	{
		if (total_size == 0) return;

		// Destroy all elements if element type is non-trivial:
		if constexpr (needs_destroy) destroy_remainder(begin_iterator);

		if (begin_iterator.group_pointer != end_iterator.group_pointer)
		{ // Move all other groups onto the unused_groups list
			end_iterator.group_pointer->next_group = unused_groups_head;
			unused_groups_head = begin_iterator.group_pointer->next_group;
			end_iterator.group_pointer = begin_iterator.group_pointer; // other parts of iterator reset in the function below
		}

		reset_only_group_left(begin_iterator.group_pointer);
		erasure_groups_head = nullptr;
		total_size = 0;
	}



	hive & operator = (const hive &source)
	{
		if (this == &source)
			return *this;

		if constexpr (std::allocator_traits<Allocator>::propagate_on_container_copy_assignment::value)
		{
			if (get_allocator() != source.get_allocator())
				reset();
			element_allocator = source.element_allocator;
			group_allocator = source.group_allocator;
			aligned_struct_allocator = source.aligned_struct_allocator;
			tuple_allocator = source.tuple_allocator;
		}

		clear();
		append(source.begin(), source.size());
		return *this;
	}


private:

	void take_blocks(hive &source) noexcept
	{
		end_iterator = source.end_iterator;
		begin_iterator = source.begin_iterator;
		erasure_groups_head = source.erasure_groups_head;
		unused_groups_head = source.unused_groups_head;
		total_size = source.total_size;
		total_capacity = source.total_capacity;
		min_block_capacity = source.min_block_capacity;
		max_block_capacity = source.max_block_capacity;
		source.blank();
	}


public:

	hive & operator = (hive &&source) noexcept(std::allocator_traits<Allocator>::propagate_on_container_move_assignment::value || std::allocator_traits<Allocator>::is_always_equal::value)
	{
		if (this == &source)
			return *this;

		if constexpr (std::allocator_traits<Allocator>::propagate_on_container_move_assignment::value)
		{
			destroy_all_data();
			element_allocator = std::move(source.element_allocator);
			group_allocator = std::move(source.group_allocator);
			aligned_struct_allocator = std::move(source.aligned_struct_allocator);
			tuple_allocator = std::move(source.tuple_allocator);
			take_blocks(source);
		}
		else if constexpr (std::allocator_traits<Allocator>::is_always_equal::value)
		{
			destroy_all_data();
			take_blocks(source);
		}
		else if (get_allocator() == source.get_allocator())
		{
			destroy_all_data();
			take_blocks(source);
		}
		else
		{
			clear();
			append(std::make_move_iterator(source.begin()), source.size());
			source.reset();
		}
		return *this;
	}


	hive & operator = (std::initializer_list<element_type> elements)
	{
		assign(elements);
		return *this;
	}


	void shrink_to_fit()
	{
		if (total_size == total_capacity)
			return;

		trim_capacity();

		if (total_size == total_capacity)
			return;

		const auto blocks = total_size / max_block_capacity + (total_size % max_block_capacity != 0);
		if (blocks > (total_capacity - 1) / min_block_capacity)
			return;

		hive replacement(block_capacity_limits(), get_allocator());
		replacement.append(std::make_move_iterator(begin()), size());
		destroy_all_data();
		take_blocks(replacement);
	}


	void trim_capacity() noexcept
	{
		if (end_iterator.element_pointer == nullptr) return; // empty hive

		while(unused_groups_head != nullptr)
		{
			const group_pointer_type next_group = unused_groups_head->next_group;
			deallocate_group_remove_capacity(unused_groups_head);
			unused_groups_head = next_group;
		}

		if (begin_iterator.element_pointer == end_iterator.element_pointer) // ie. clear() has been called prior
		{
			deallocate_group(begin_iterator.group_pointer);
			blank();
		}
	}



	void trim_capacity(const size_type capacity_retain) noexcept
	{
		const size_type capacity_difference = total_capacity - capacity_retain;

		if (total_capacity <= capacity_retain || capacity_difference < min_block_capacity) return;

		size_type capacity_to_remove_remaining = capacity_difference;

		for (group_pointer_type current_group = unused_groups_head, previous_group = nullptr; current_group != nullptr;)
		{
			const group_pointer_type next_group = current_group->next_group;

			if (capacity_to_remove_remaining >= current_group->capacity)
			{
				capacity_to_remove_remaining -= current_group->capacity;
				deallocate_group(current_group);

				if (previous_group == nullptr)
				{
					unused_groups_head = next_group;
				}
				else
				{
					previous_group->next_group = next_group;
				}

				if (capacity_to_remove_remaining < min_block_capacity)
				{
					break;
				}
			}
			else
			{
				previous_group = current_group;
			}

			current_group = next_group;
		}


		if (begin_iterator.element_pointer == end_iterator.element_pointer) // ie. clear() has been called prior
		{
			if (capacity_to_remove_remaining >= begin_iterator.group_pointer->capacity)
			{
				capacity_to_remove_remaining -= begin_iterator.group_pointer->capacity;
				deallocate_group(begin_iterator.group_pointer);

				if (unused_groups_head != nullptr) // some of the reserved blocks were not removed as they were too large, so use one of these to make the new begin group
				{
					end_iterator.group_pointer = begin_iterator.group_pointer = unused_groups_head;
					unused_groups_head = unused_groups_head->next_group;
					reset_only_group_left(begin_iterator.group_pointer); // Groups on the unused list are not reset, so reset it here, as reuse_unused_group() does
				}
				else
				{
					blank();
					return;
				}
			}
		}

		total_capacity -= capacity_difference - capacity_to_remove_remaining;
	}



	void reserve(size_type n)
	{
		if (n <= total_capacity)
			return;

		const auto remaining = max_size() - total_capacity;
		if (n > max_size())
			throw_capacity_error();

		n -= total_capacity;
		auto blocks = n / max_block_capacity + (n % max_block_capacity != 0);
		if (blocks > remaining / min_block_capacity)
			throw_capacity_error();

		n = std::max(n, blocks * min_block_capacity);
		while (blocks != 0)
		{
			const auto capacity = static_cast<skipfield_type>(std::min<size_type>(max_block_capacity, n - (--blocks * min_block_capacity)));
			if (begin_iterator.group_pointer == nullptr)
			{
				initialize(capacity);
				begin_iterator.group_pointer->size = 0;
			}
			else
				add_to_unused_groups_list(allocate_new_group(capacity));

			n -= capacity;
		}
	}


private:

	[[noreturn]] static void throw_capacity_error()
	{
		#ifdef PLF_HIVE_EXCEPTIONS_SUPPORT
			throw std::length_error("Hive block capacity would exceed max_size()");
		#else
			std::terminate();
		#endif
	}


	void reserve_for_insert(size_type n)
	{
		if (n > max_size() - size())
			throw_capacity_error();
		reserve(size() + n);
	}


	template <bool is_const>
	hive_iterator<is_const> get_it(const_pointer element_pointer) const noexcept
	{
		if (end_iterator.group_pointer != nullptr)
		{
			const aligned_pointer_type aligned_element_pointer = reinterpret_cast<aligned_pointer_type>(const_cast<element_type *>(std::to_address(element_pointer)));
			// Note: we start with checking the back group first, as it will be the largest group in most cases, so there's a statistically-higher chance of the element being within it.

			// Special case for back group in case the element was in a group which became empty and got moved to the unused_groups list or was deallocated, and then that memory was re-used (ie. it became the current back group). The following prevents the function from mistakenly returning an iterator which is beyond the back element of the hive:
			if (std::greater_equal()(aligned_element_pointer, end_iterator.group_pointer->front()) && std::less()(aligned_element_pointer, end_iterator.element_pointer))
			{
				const skipfield_pointer_type skipfield_pointer = end_iterator.group_pointer->skipfield + (aligned_element_pointer - end_iterator.group_pointer->front());
				return (*skipfield_pointer == 0) ? hive_iterator<is_const>(end_iterator.group_pointer, aligned_element_pointer, skipfield_pointer) : end_iterator;
			}

			// All other groups, if any exist:
			for (group_pointer_type current_group = end_iterator.group_pointer->previous_group; current_group != nullptr; current_group = current_group->previous_group)
			{
				if (std::greater_equal()(aligned_element_pointer, current_group->front()) && std::less()(aligned_element_pointer, current_group->past_back()))
				{
					const skipfield_pointer_type skipfield_pointer = current_group->skipfield + (aligned_element_pointer - current_group->front());
					return (*skipfield_pointer == 0) ? hive_iterator<is_const>(current_group, aligned_element_pointer, skipfield_pointer) : end_iterator;
				}
			}
		}

		return end_iterator;
	}



public:

	iterator get_iterator(const_pointer element_pointer) noexcept
	{
		return get_it<false>(element_pointer);
	}



	const_iterator get_iterator(const const_pointer element_pointer) const noexcept
	{
		return get_it<true>(element_pointer);
	}



	Allocator get_allocator() const noexcept
	{
		return element_allocator;
	}



private:

	void source_blocks_incompatible()
	{
		#ifdef PLF_HIVE_EXCEPTIONS_SUPPORT
			throw std::length_error("A source memory block capacity is outside of the destination's minimum or maximum memory block capacity limits - please change either the source or the destination's min/max block capacity limits using reshape() before calling splice() in this case");
		#else
			std::terminate();
		#endif
	}



public:

	void splice(hive &source)
	{
		// Process: if there are unused memory spaces at the end of the current back group of the chain, convert them
		// to skipped elements and add the locations to the group's free list.
		// Then link the destination's groups to the source's groups and nullify the source.

		assert(this != &source && get_allocator() == source.get_allocator());
		if (this == &source || source.empty()) return;

		// Throw if incompatible block capacities found in source:
		if (source.min_block_capacity > max_block_capacity || source.max_block_capacity < min_block_capacity) // ie. source blocks cannot possibly fit within *this's block capacity limits
		{
			source_blocks_incompatible();
		}
		else if (source.min_block_capacity < min_block_capacity || source.max_block_capacity > max_block_capacity) // ie. source blocks may or may not fit
		{
			for (group_pointer_type current_group = source.begin_iterator.group_pointer; current_group != nullptr; current_group = current_group->next_group)
			{
				if (current_group->capacity < min_block_capacity || current_group->capacity > max_block_capacity) source_blocks_incompatible();
			}
		}


				size_type transferred = source.total_capacity;
		for (auto block = source.unused_groups_head; block != nullptr; block = block->next_group)
			transferred -= block->capacity;

		if (transferred > max_size() - total_capacity)
			throw_capacity_error();

		if (!empty())
		{
			// Add source list of groups-with-erasures to destination list of groups-with-erasures:
			if (source.erasure_groups_head != nullptr)
			{
				if (erasure_groups_head != nullptr)
				{
					group_pointer_type tail_group = erasure_groups_head;

					while (tail_group->erasures_list_next_group != nullptr)
					{
						tail_group = tail_group->erasures_list_next_group;
					}

					tail_group->erasures_list_next_group = source.erasure_groups_head;
					source.erasure_groups_head->erasures_list_previous_group = tail_group;
				}
				else
				{
					erasure_groups_head = source.erasure_groups_head;
				}
			}


			const skipfield_type distance_to_end = static_cast<skipfield_type>(end_iterator.group_pointer->past_back() - end_iterator.element_pointer);

			if (distance_to_end != 0) // 0 == edge case
			{	 // Mark unused element memory locations from back group as skipped/erased:
				// Update skipfield:
				const skipfield_type previous_node_value = *(end_iterator.skipfield_pointer - 1);

				if (previous_node_value == 0) // no previous skipblock
				{
					*end_iterator.skipfield_pointer = distance_to_end;
					*(end_iterator.skipfield_pointer + distance_to_end - 1) = distance_to_end;

					if (distance_to_end > 2) // make erased middle nodes non-zero for get_iterator
					{
						std::memset(std::to_address(end_iterator.skipfield_pointer + 1), 1, sizeof(skipfield_type) * (distance_to_end - 2));
					}

					const skipfield_type index = static_cast<skipfield_type>(end_iterator.element_pointer - end_iterator.group_pointer->front());

					if (!end_iterator.group_pointer->no_erasures())
					{
						edit_free_list_next(end_iterator.group_pointer->front() + end_iterator.group_pointer->free_list_head, index); // set prev free list head's 'next index' number to the index of the current element
					}
					else
					{
						add_to_groups_with_erasures_list(end_iterator.group_pointer);
					}

					edit_free_list_head(end_iterator.element_pointer, end_iterator.group_pointer->free_list_head);
					end_iterator.group_pointer->free_list_head = index;
				}
				else
				{ // update previous skipblock, no need to update free list:
					*(end_iterator.skipfield_pointer - previous_node_value) = *(end_iterator.skipfield_pointer + distance_to_end - 1) = static_cast<skipfield_type>(previous_node_value + distance_to_end);

					if (distance_to_end > 1) // make erased middle nodes non-zero for get_iterator
					{
						std::memset(std::to_address(end_iterator.skipfield_pointer), 1, sizeof(skipfield_type) * (distance_to_end - 1));
					}
				}
			}


			// Join the destination and source group chains:
			end_iterator.group_pointer->next_group = source.begin_iterator.group_pointer;
			source.begin_iterator.group_pointer->previous_group = end_iterator.group_pointer;

			// Update group numbers if necessary:
			if (source.begin_iterator.group_pointer->group_number <= end_iterator.group_pointer->group_number)
			{
				size_type source_group_count = 0;

				for (group_pointer_type current_group = source.begin_iterator.group_pointer; current_group != nullptr; current_group = current_group->next_group, ++source_group_count) {}

				if ((std::numeric_limits<size_type>::max() - end_iterator.group_pointer->group_number) >= source_group_count)
				{
					update_subsequent_group_numbers(end_iterator.group_pointer->group_number + 1u, source.begin_iterator.group_pointer);
				}
				else [[unlikely]]
				{
					reset_group_numbers();
				}
			}

			end_iterator = source.end_iterator;
			total_size += source.total_size;
		}
		else
		{
			if (begin_iterator.group_pointer != nullptr)
				add_to_unused_groups_list(begin_iterator.group_pointer);

			begin_iterator = source.begin_iterator;
			end_iterator = source.end_iterator;
			erasure_groups_head = source.erasure_groups_head;
			total_size = source.total_size;
		}

		total_capacity += transferred;
		const auto reserved = source.unused_groups_head;
		const auto reserved_capacity = source.total_capacity - transferred;
		source.blank();
		if (reserved != nullptr)
		{
			source.total_capacity = reserved_capacity;
			source.unused_groups_head = reserved->next_group;
			source.begin_iterator.group_pointer = source.end_iterator.group_pointer = reserved;
			source.reset_only_group_left(reserved);
		}
	}



	void splice(hive &&source)
	{
		splice(source); // source is an lvalue here, so this calls splice(hive &). std::move(source) would call this function again
	}



private:

	struct item_index_tuple
	{
		element_type *original_location;
		size_type original_index;
	};


	struct sort_storage
	{
		using traits = std::allocator_traits<tuple_allocator_type>;
		tuple_allocator_type &allocator;
		size_type size;
		typename traits::pointer entries;

		sort_storage(tuple_allocator_type &alloc, size_type n):
			allocator(alloc), size(n), entries(traits::allocate(alloc, n))
		{}

		~sort_storage() { traits::deallocate(allocator, entries, size); }

		sort_storage(const sort_storage &) = delete;
		sort_storage &operator=(const sort_storage &) = delete;
	};


public:

	template <class Compare = std::less<element_type>>
	void sort(Compare compare = Compare())
	{
		if (size() < 2)
			return;

		sort_storage storage(tuple_allocator, size());
		auto *sorted = std::to_address(storage.entries);
		size_type index = 0;
		for (auto &element : *this)
		{
			std::construct_at(sorted + index, item_index_tuple{std::addressof(element), index});
			++index;
		}

		std::sort(sorted, sorted + size(), [&](const auto &a, const auto &b) {
			return compare(*a.original_location, *b.original_location);
		});

		for (index = 0; index != size(); ++index)
		{
			if (sorted[index].original_index == index)
				continue;

			// Each permutation cycle is resolved by swapping neighboring elements in the cycle.
			using std::swap;
			auto current = index;
			auto next = sorted[current].original_index;
			while (next != index)
			{
				swap(*sorted[current].original_location, *sorted[next].original_location);
				sorted[current].original_index = current;
				current = next;
				next = sorted[current].original_index;
			}
			sorted[current].original_index = current;
		}
	}


	template <class BinaryPredicate = std::equal_to<element_type>>
	size_type unique(BinaryPredicate compare = BinaryPredicate())
	{
		if (empty())
			return 0;

		const auto original_size = size();
		auto previous = cbegin();
		for (auto current = std::next(previous); current != cend();)
		{
			if (compare(*current, *previous))
				current = erase(current);
			else
				previous = current++;
		}
		return original_size - size();
	}


	void swap(hive &source) noexcept(std::allocator_traits<Allocator>::propagate_on_container_swap::value || std::allocator_traits<Allocator>::is_always_equal::value)
	{
		using std::swap;
		if constexpr (std::allocator_traits<Allocator>::propagate_on_container_swap::value)
		{
			swap(element_allocator, source.element_allocator);
			swap(group_allocator, source.group_allocator);
			swap(aligned_struct_allocator, source.aligned_struct_allocator);
			swap(tuple_allocator, source.tuple_allocator);
		}
		else
			assert(get_allocator() == source.get_allocator());

		swap(begin_iterator, source.begin_iterator);
		swap(end_iterator, source.end_iterator);
		swap(erasure_groups_head, source.erasure_groups_head);
		swap(unused_groups_head, source.unused_groups_head);
		swap(total_size, source.total_size);
		swap(total_capacity, source.total_capacity);
		swap(min_block_capacity, source.min_block_capacity);
		swap(max_block_capacity, source.max_block_capacity);
	}


private:

	// Iterators:
	template <bool is_const>
	class hive_iterator
	{
	private:
		typedef typename hive::group_pointer_type 		group_pointer_type;
		typedef typename hive::aligned_pointer_type 		aligned_pointer_type;
		typedef typename hive::skipfield_pointer_type 	skipfield_pointer_type;

		group_pointer_type		group_pointer {nullptr};
		aligned_pointer_type 	element_pointer {nullptr};
		skipfield_pointer_type	skipfield_pointer {nullptr};



		void set_to_front_of_group() noexcept
		{
			element_pointer = group_pointer->front();
			skipfield_pointer = group_pointer->skipfield;
		}



		void set_to_first_element_in_group() noexcept
		{
			element_pointer = group_pointer->front() + *(group_pointer->skipfield);
			skipfield_pointer = group_pointer->skipfield + *(group_pointer->skipfield);
		}



		void set_to_past_back_of_group() noexcept
		{
			element_pointer = group_pointer->past_back();
			skipfield_pointer = group_pointer->skipfield + group_pointer->capacity;
		}



	public:
		typedef std::bidirectional_iterator_tag		iterator_category;
		typedef std::bidirectional_iterator_tag		iterator_concept;
		typedef typename hive::value_type 			value_type;
		typedef typename hive::difference_type		difference_type;
		typedef typename std::conditional_t<is_const, typename hive::const_pointer, typename hive::pointer>		pointer;
		typedef typename std::conditional_t<is_const, typename hive::const_reference, typename hive::reference>	reference;

		friend class hive;
		hive_iterator() noexcept = default;



		hive_iterator (const hive_iterator &source) noexcept = default;



		template <bool is_const_it = is_const, class = std::enable_if_t<is_const_it> >
		hive_iterator(const hive_iterator<false> &source) noexcept:
			group_pointer(source.group_pointer),
			element_pointer(source.element_pointer),
			skipfield_pointer(source.skipfield_pointer)
		{}



		hive_iterator(hive_iterator &&source) noexcept = default;



		template <bool is_const_it = is_const, class = std::enable_if_t<is_const_it> >
		hive_iterator(hive_iterator<false> &&source) noexcept:
			group_pointer(std::move(source.group_pointer)),
			element_pointer(std::move(source.element_pointer)),
			skipfield_pointer(std::move(source.skipfield_pointer))
		{}



		hive_iterator & operator = (const hive_iterator &source) noexcept = default;



		template <bool is_const_it = is_const, class = std::enable_if_t<is_const_it> >
		hive_iterator & operator = (const hive_iterator<false> &source) noexcept
		{
			group_pointer = source.group_pointer;
			element_pointer = source.element_pointer;
			skipfield_pointer = source.skipfield_pointer;
			return *this;
		}



		hive_iterator & operator = (hive_iterator &&source) noexcept = default;



		template <bool is_const_it = is_const, class = std::enable_if_t<is_const_it> >
		hive_iterator & operator = (hive_iterator<false> &&source) noexcept
		{
			group_pointer = std::move(source.group_pointer);
			element_pointer = std::move(source.element_pointer);
			skipfield_pointer = std::move(source.skipfield_pointer);
			return *this;
		}



		bool operator == (const hive_iterator &rh) const noexcept
		{
			return (element_pointer == rh.element_pointer);
		}



		bool operator == (const hive_iterator<!is_const> &rh) const noexcept
		{
			return (element_pointer == rh.element_pointer);
		}



		bool operator != (const hive_iterator &rh) const noexcept
		{
			return (element_pointer != rh.element_pointer);
		}



		bool operator != (const hive_iterator<!is_const> &rh) const noexcept
		{
			return (element_pointer != rh.element_pointer);
		}



		reference operator * () const // may cause exception with uninitialized iterator
		{
			using pointed_type = std::conditional_t<is_const, const element_type, element_type>;
			return *std::launder(reinterpret_cast<pointed_type *>(element_pointer));
		}



		pointer operator -> () const
		{
			return std::pointer_traits<pointer>::pointer_to(**this);
		}



		hive_iterator & operator ++ ()
		{
			assert(group_pointer != nullptr); // covers uninitialised hive_iterator

			#if defined(_MSC_VER) && !defined(__clang__) && !defined(__GNUC__) // This version creates faster release code under MSVC in some scenarios, but not other compilers
				element_pointer += *(++skipfield_pointer) + 1;
				skipfield_pointer += *skipfield_pointer;

				if (element_pointer == group_pointer->past_back() && group_pointer->next_group != nullptr) // Second condition allows iterator to reach end(), which may be 1 past end of block, if block has been fully used
				{
					group_pointer = group_pointer->next_group;
					set_to_first_element_in_group();
				}
			#else
				skipfield_type skip = *(++skipfield_pointer);

				if ((element_pointer += static_cast<size_type>(skip) + 1u) == group_pointer->past_back() && group_pointer->next_group != nullptr)
				{
					group_pointer = group_pointer->next_group;
					const aligned_pointer_type elements = group_pointer->front();
					const skipfield_pointer_type skipfield = group_pointer->skipfield;
					skip = *skipfield;
					element_pointer = elements + skip;
					skipfield_pointer = skipfield;
				}

				skipfield_pointer += skip;
			#endif

			return *this;
		}



		hive_iterator operator ++(int)
		{
			const hive_iterator copy(*this);
			++*this;
			return copy;
		}



		hive_iterator & operator -- ()
		{
			assert(group_pointer != nullptr);

			if (skipfield_pointer != group_pointer->skipfield)
			{
				const auto previous = skipfield_pointer - 1;
				const auto skip = *previous;
				if (previous - group_pointer->skipfield >= skip)
				{
					skipfield_pointer = previous - skip;
					element_pointer -= static_cast<size_type>(skip) + 1;
					return *this;
				}
			}

			group_pointer = group_pointer->previous_group;
			const auto previous = group_pointer->skipfield + group_pointer->capacity - 1;
			const auto skip = *previous;
			skipfield_pointer = previous - skip;
			element_pointer = group_pointer->past_back() - 1 - skip;
			return *this;
		}



		hive_iterator operator -- (int)
		{
			const hive_iterator copy(*this);
			--*this;
			return copy;
		}



		// Less-than etc operators retained as GCC codegen synthesis from <=> is slower and bulkier for same operations:
		template <bool is_const_it>
		bool operator > (const hive_iterator<is_const_it> &rh) const noexcept
		{
			return ((group_pointer == rh.group_pointer) & std::greater()(element_pointer, rh.element_pointer)) ||
				(group_pointer != rh.group_pointer && group_pointer->group_number > rh.group_pointer->group_number);
		}



		template <bool is_const_it>
		bool operator < (const hive_iterator<is_const_it> &rh) const noexcept
		{
			return rh > *this;
		}



		template <bool is_const_it>
		bool operator >= (const hive_iterator<is_const_it> &rh) const noexcept
		{
			return !(rh > *this);
		}



		template <bool is_const_it>
		bool operator <= (const hive_iterator<is_const_it> &rh) const noexcept
		{
			return !(*this > rh);
		}



		template <bool is_const_it>
		std::strong_ordering operator <=> (const hive_iterator<is_const_it> &rh) const noexcept
		{
			return (element_pointer == rh.element_pointer) ? std::strong_ordering::equal : ((*this > rh) ? std::strong_ordering::greater : std::strong_ordering::less);
		}



	private:

		// Used by cend(), erase() etc:
		hive_iterator(const group_pointer_type group_p, const aligned_pointer_type element_p, const skipfield_pointer_type skipfield_p) noexcept:
			group_pointer(group_p),
			element_pointer(element_p),
			skipfield_pointer(skipfield_p)
		{}



  			}; // hive_iterator

}; // hive


template <class InputIterator, class Allocator = std::allocator<typename std::iterator_traits<InputIterator>::value_type>>
hive(InputIterator, InputIterator, Allocator = Allocator())
	-> hive<typename std::iterator_traits<InputIterator>::value_type, Allocator>;

template <class InputIterator, class Allocator = std::allocator<typename std::iterator_traits<InputIterator>::value_type>>
hive(InputIterator, InputIterator, hive_limits, Allocator = Allocator())
	-> hive<typename std::iterator_traits<InputIterator>::value_type, Allocator>;

#ifdef __cpp_lib_ranges_to_container
template <std::ranges::input_range Range, class Allocator = std::allocator<std::ranges::range_value_t<Range>>>
hive(std::from_range_t, Range &&, Allocator = Allocator())
	-> hive<std::ranges::range_value_t<Range>, Allocator>;

template <std::ranges::input_range Range, class Allocator = std::allocator<std::ranges::range_value_t<Range>>>
hive(std::from_range_t, Range &&, hive_limits, Allocator = Allocator())
	-> hive<std::ranges::range_value_t<Range>, Allocator>;
#endif


template <class T, class Allocator>
void swap(hive<T, Allocator> &a, hive<T, Allocator> &b) noexcept(noexcept(a.swap(b)))
{
	a.swap(b);
}


template <class T, class Allocator, class Predicate>
typename hive<T, Allocator>::size_type erase_if(hive<T, Allocator> &container, Predicate predicate)
{
	const auto previous_size = container.size();
	for (auto it = container.begin(); it != container.end();)
	{
		if (predicate(*it))
			it = container.erase(it);
		else
			++it;
	}
	return previous_size - container.size();
}


template <class T, class Allocator, class U = T>
typename hive<T, Allocator>::size_type erase(hive<T, Allocator> &container, const U &value)
{
	return xstd::erase_if(container, [&](const auto &element) -> bool { return element == value; });
}


namespace pmr
{
	template <class T>
	using hive = xstd::hive<T, std::pmr::polymorphic_allocator<T>>;
}

} // namespace xstd

#undef PLF_HIVE_EXCEPTIONS_SUPPORT

#endif // __cpp_lib_hive
