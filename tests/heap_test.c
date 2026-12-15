#include <stdint.h>
#include <stdio.h>

#include "../heap.h"

enum { STRESS_SLOTS = 128, STRESS_ITERATIONS = 5000 };

struct stress_allocation {
    unsigned char *pointer;
    unsigned int size;
    unsigned char value;
};

static unsigned int stress_state = 0xA341316CU;

static unsigned int stress_next(void)
{
    stress_state ^= stress_state << 13;
    stress_state ^= stress_state >> 17;
    stress_state ^= stress_state << 5;
    return stress_state;
}

static int fail(const char *message)
{
    fprintf(stderr, "heap test failed: %s\n", message);
    return 1;
}

static int stress_allocator(void)
{
    struct stress_allocation allocations[STRESS_SLOTS] = {0};
    struct kernel_heap_stats stats;
    unsigned int active = 0U;

    for (unsigned int iteration = 0U; iteration < STRESS_ITERATIONS;
         ++iteration) {
        unsigned int slot = stress_next() % STRESS_SLOTS;
        struct stress_allocation *allocation = &allocations[slot];
        if (allocation->pointer != 0) {
            if (allocation->pointer[0] != allocation->value ||
                allocation->pointer[allocation->size - 1U] != allocation->value) {
                return fail("stress allocation contents remain isolated");
            }
            if (kfree(allocation->pointer) != 1) {
                return fail("stress allocation frees");
            }
            allocation->pointer = 0;
            --active;
        } else {
            unsigned int size = 1U + stress_next() % 2048U;
            unsigned char *pointer = kmalloc(size);
            if (pointer != 0) {
                unsigned char value = (unsigned char)(iteration | 1U);
                allocation->pointer = pointer;
                allocation->size = size;
                allocation->value = value;
                pointer[0] = value;
                pointer[size - 1U] = value;
                ++active;
            }
        }
        if (!heap_get_stats(&stats) || stats.allocations != active) {
            return fail("stress allocation accounting");
        }
    }

    for (unsigned int i = 0U; i < STRESS_SLOTS; ++i) {
        if (allocations[i].pointer != 0) {
            if (allocations[i].pointer[0] != allocations[i].value ||
                allocations[i].pointer[allocations[i].size - 1U] !=
                    allocations[i].value || kfree(allocations[i].pointer) != 1) {
                return fail("stress cleanup and content verification");
            }
        }
    }
    if (!heap_get_stats(&stats) || stats.allocations != 0U ||
        stats.free != stats.capacity || stats.largest_free != stats.free) {
        return fail("stress frees coalesce the heap");
    }
    return 0;
}

int main(void)
{
    struct kernel_heap_stats stats;
    unsigned char *first;
    unsigned char *second;
    unsigned char *third;

    if (!heap_initialize()) {
        return fail("initialization");
    }
    if (kmalloc(0U) != 0) {
        return fail("zero-size allocation should fail");
    }
    first = kmalloc(1U);
    second = kmalloc(17U);
    third = kmalloc(500U);
    if (first == 0 || second == 0 || third == 0) {
        return fail("ordinary allocations");
    }
    if (((uintptr_t)first & 15U) != 0U ||
        ((uintptr_t)second & 15U) != 0U ||
        ((uintptr_t)third & 15U) != 0U) {
        return fail("16-byte alignment");
    }
    first[0] = 0xa5U;
    second[16] = 0x5aU;
    third[499] = 0x3cU;
    if (first[0] != 0xa5U || second[16] != 0x5aU || third[499] != 0x3cU) {
        return fail("allocated memory is writable");
    }
    if (!heap_get_stats(&stats) || stats.allocations != 3U || stats.used == 0U) {
        return fail("allocation statistics");
    }
    if (kfree(second) != 1 || kfree(third) != 1 || kfree(first) != 1) {
        return fail("free allocated blocks");
    }
    if (!heap_get_stats(&stats) || stats.allocations != 0U ||
        stats.free != stats.capacity || stats.largest_free != stats.free) {
        return fail("free blocks coalesce back to one block");
    }
    if (kfree((void *)(uintptr_t)0x1234U) != 0) {
        return fail("invalid free should be rejected");
    }
    if (kfree(first) != 0) {
        return fail("double free should be rejected");
    }
    if (!heap_get_stats(&stats) || stats.allocations != 0U) {
        return fail("heap remains consistent after rejected frees");
    }
    if (stress_allocator() != 0) {
        return 1;
    }
#ifdef HEAP_DEBUG
    if (!stats.debug_enabled || stats.invalid_frees != 1U ||
        stats.double_frees != 1U) {
        return fail("debug invalid and double-free counters");
    }
#else
    if (stats.debug_enabled) {
        return fail("normal heap build should not enable debug tracking");
    }
#endif
    puts("Heap allocator tests passed (5,000 deterministic operations).");
    return 0;
}
