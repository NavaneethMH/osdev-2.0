#include <stdint.h>
#include <stdio.h>

#include "../heap.h"

static int fail(const char *message)
{
    fprintf(stderr, "heap test failed: %s\n", message);
    return 1;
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
    puts("Heap allocator tests passed.");
    return 0;
}
