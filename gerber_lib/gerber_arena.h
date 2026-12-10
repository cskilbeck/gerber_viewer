#pragma once

//////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

#include "gerber_log.h"

//////////////////////////////////////////////////////////////////////

namespace gerber_lib
{
    //////////////////////////////////////////////////////////////////////

    bool commit_address_space(void *addr, size_t size);
    std::byte *allocate_address_space(size_t size);
    void deallocate_address_space(void *p, size_t size);
    size_t get_system_page_size();

    extern size_t system_page_size;

    //////////////////////////////////////////////////////////////////////

    template <size_t reserve_size = 1ULL << 30, size_t alignment = 8, size_t min_grow_size = 16 * 1024> struct gerber_arena
    {
        static_assert(reserve_size > 0, "reserve_size must be > 0");
        static_assert(alignment > 0 && (alignment & (alignment - 1)) == 0, "alignment must be a power of 2");

        LOG_CONTEXT("arena", error);

        //////////////////////////////////////////////////////////////////////

        gerber_arena() : base_address(nullptr), used_size(0), committed_size(0)
        {
        }

        //////////////////////////////////////////////////////////////////////

        ~gerber_arena()
        {
            release();
        }

        //////////////////////////////////////////////////////////////////////

        gerber_arena(const gerber_arena&) = delete;
        gerber_arena& operator=(const gerber_arena&) = delete;

        //////////////////////////////////////////////////////////////////////

        bool init()
        {
            if(base_address != nullptr) {
                release();
            }
            base_address = allocate_address_space(reserve_size);
            used_size = 0;
            committed_size = 0;
            return base_address != nullptr;
        }

        //////////////////////////////////////////////////////////////////////

        void *alloc(size_t size)
        {
            if(base_address == nullptr) {
                return nullptr;
            }

            uintptr_t current_ptr = reinterpret_cast<uintptr_t>(base_address) + used_size;
            size_t pad = (alignment - (current_ptr % alignment)) % alignment;

            if(pad > reserve_size - used_size || size > reserve_size - used_size - pad) {
                return nullptr;
            }

            size_t aligned_used = used_size + pad;
            size_t new_used = aligned_used + size;

            if(new_used > committed_size) {
                size_t page_size = get_system_page_size();
                size_t need_to_commit = new_used - committed_size;
                size_t commit_size = (std::max(min_grow_size, need_to_commit) + page_size - 1) & ~(page_size - 1);
                commit_size = std::min(commit_size, reserve_size - committed_size);

                if(!commit_address_space(base_address + committed_size, commit_size)) {
                    return nullptr;
                }
                committed_size += commit_size;
            }
            used_size = new_used;
            return base_address + aligned_used;
        }

        //////////////////////////////////////////////////////////////////////

        void reset()
        {
            used_size = 0;
        }

        //////////////////////////////////////////////////////////////////////

        void release()
        {
            deallocate_address_space(base_address, reserve_size);
            base_address = nullptr;
            used_size = 0;
            committed_size = 0;
        }

        //////////////////////////////////////////////////////////////////////

        double percent_committed() const
        {
            return (double)committed_size / reserve_size * 100.0;
        }

        //////////////////////////////////////////////////////////////////////

        std::byte *base_address;
        size_t used_size;
        size_t committed_size;
    };

    //////////////////////////////////////////////////////////////////////
    // Helper for using it as a one off std::vector replacement

    template <typename U, size_t reserve_size = 1ULL << 32, size_t alignment = alignof(U), size_t min_grow_size = 64 * 1024>
    struct typed_arena : gerber_arena<reserve_size, alignment, min_grow_size>
    {
        static_assert(std::is_trivially_destructible_v<U>, "typed_arena requires trivially destructible types");
        static_assert(sizeof(U) % alignment == 0, "typed_arena requires sizeof(U) to be a multiple of alignment");

        using value_type = U;
        using arena_t = gerber_arena<reserve_size, alignment, min_grow_size>;

        //////////////////////////////////////////////////////////////////////

        typed_arena() : arena_t(), count(0)
        {
        }

        //////////////////////////////////////////////////////////////////////

        bool init()
        {
            count = 0;
            return arena_t::init();
        }

        //////////////////////////////////////////////////////////////////////

        void release()
        {
            arena_t::release();
            count = 0;
        }

        //////////////////////////////////////////////////////////////////////

        typed_arena(const typed_arena&) = delete;
        typed_arena& operator=(const typed_arena&) = delete;

        //////////////////////////////////////////////////////////////////////

        void push_back(U const &item)
        {
            U *p = reinterpret_cast<U *>(this->alloc(sizeof(U)));
            if(p == nullptr) {
                return;
            }
            new(p) U(item);
            count += 1;
        }

        //////////////////////////////////////////////////////////////////////

        template <typename... Args> void emplace_back(Args &&...args)
        {
            U *p = reinterpret_cast<U *>(this->alloc(sizeof(U)));
            if(p == nullptr) {
                return;
            }
            new(p) U(std::forward<Args>(args)...);
            count += 1;
        }

        //////////////////////////////////////////////////////////////////////

        void pop_back()
        {
            if(count == 0) {
                return;
            }
            count -= 1;
            this->used_size = count * sizeof(U);
        }

        //////////////////////////////////////////////////////////////////////

        void truncate(size_t new_count)
        {
            if(new_count < count) {
                count = new_count;
                this->used_size = count * sizeof(U);
            }
        }

        //////////////////////////////////////////////////////////////////////

        U *data()
        {
            return reinterpret_cast<U *>(this->base_address);
        }

        //////////////////////////////////////////////////////////////////////

        U const *data() const
        {
            return reinterpret_cast<U *>(this->base_address);
        }

        //////////////////////////////////////////////////////////////////////

        U & operator[](size_t offset)
        {
            // assert(offset < count);
            return data()[offset];
        }

        //////////////////////////////////////////////////////////////////////

        U const & operator[](size_t offset) const
        {
            // assert(offset < count);
            return data()[offset];
        }

        //////////////////////////////////////////////////////////////////////

        size_t size() const
        {
            return count;
        }

        //////////////////////////////////////////////////////////////////////

        U *begin()
        {
            return data();
        }

        //////////////////////////////////////////////////////////////////////

        U *end()
        {
            return data() + size();
        }

        //////////////////////////////////////////////////////////////////////

        U const *begin() const
        {
            return data();
        }

        //////////////////////////////////////////////////////////////////////

        U const *end() const
        {
            return data() + size();
        }

        //////////////////////////////////////////////////////////////////////

        U &back()
        {
            // assert(count != 0);
            return data()[size() - 1];
        }

        //////////////////////////////////////////////////////////////////////

        U &front()
        {
            // assert(count != 0);
            return data()[0];
        }

        //////////////////////////////////////////////////////////////////////

        bool empty() const
        {
            return size() == 0;
        }

        //////////////////////////////////////////////////////////////////////

        void increase_size_to(size_t n)
        {
            if(n > count) {
                size_t delta = n - count;
                if(delta > reserve_size / sizeof(value_type)) {
                    return;
                }
                // does NOT call any constructors!!!!!!!!!!
                if(this->alloc(sizeof(value_type) * delta) == nullptr) {
                    return;
                }
                count = n;
            }
        }

        //////////////////////////////////////////////////////////////////////

        void clear()
        {
            this->reset();
            count = 0;
        }

        size_t count;
    };

}    // namespace gerber_lib
