#include <stdio.h>
#include <string.h>

#include "../elf.h"

enum {
    TEST_IMAGE_SIZE = 88,
    ELF_HEADER_SIZE = 52,
    PROGRAM_HEADER_SIZE = 32,
    USER_ADDRESS = 0x00400000U
};

static unsigned int fuzz_state = 0x6D2B79F5U;

static unsigned int fuzz_next(void)
{
    fuzz_state ^= fuzz_state << 13;
    fuzz_state ^= fuzz_state >> 17;
    fuzz_state ^= fuzz_state << 5;
    return fuzz_state;
}

static void put_u16(unsigned char *bytes, unsigned int value)
{
    bytes[0] = (unsigned char)value;
    bytes[1] = (unsigned char)(value >> 8);
}

static void put_u32(unsigned char *bytes, unsigned int value)
{
    bytes[0] = (unsigned char)value;
    bytes[1] = (unsigned char)(value >> 8);
    bytes[2] = (unsigned char)(value >> 16);
    bytes[3] = (unsigned char)(value >> 24);
}

static void make_image(unsigned char *image)
{
    memset(image, 0, TEST_IMAGE_SIZE);
    image[0] = 0x7fU;
    image[1] = 'E';
    image[2] = 'L';
    image[3] = 'F';
    image[4] = 1U;
    image[5] = 1U;
    image[6] = 1U;
    put_u16(&image[16], 2U);
    put_u16(&image[18], 3U);
    put_u32(&image[20], 1U);
    put_u32(&image[24], USER_ADDRESS);
    put_u32(&image[28], ELF_HEADER_SIZE);
    put_u16(&image[40], ELF_HEADER_SIZE);
    put_u16(&image[42], PROGRAM_HEADER_SIZE);
    put_u16(&image[44], 1U);
    put_u32(&image[52], 1U);
    put_u32(&image[56], 84U);
    put_u32(&image[60], USER_ADDRESS);
    put_u32(&image[68], 4U);
    put_u32(&image[72], 8U);
    put_u32(&image[76], 5U);
    put_u32(&image[80], 1U);
    image[84] = 0x90U;
    image[85] = 0x90U;
    image[86] = 0x90U;
    image[87] = 0xc3U;
}

static int expect_result(const char *name, const unsigned char *image,
                         unsigned int size, enum elf32_result expected)
{
    struct elf32_image_info info;
    enum elf32_result actual = elf32_validate(image, size, &info);
    if (actual != expected) {
        fprintf(stderr, "%s: expected result %d, got %d\n",
                name, (int)expected, (int)actual);
        return 0;
    }
    return 1;
}

static int parsed_image_is_safe(const unsigned char *image,
                                unsigned int size)
{
    struct elf32_image_info info;
    if (elf32_validate(image, size, &info) != ELF32_VALID) {
        return 1;
    }
    if (info.load_segment_count == 0U ||
        info.load_segment_count > ELF32_MAX_LOAD_SEGMENTS ||
        info.lowest_address >= info.highest_address) {
        return 0;
    }
    for (unsigned int i = 0U; i < info.load_segment_count; ++i) {
        const struct elf32_load_segment *segment = &info.segments[i];
        if (segment->offset > size || segment->file_size > size - segment->offset ||
            segment->memory_size < segment->file_size ||
            segment->virtual_address < 0x00400000U ||
            segment->memory_size > 0xC0000000U - segment->virtual_address ||
            (segment->flags & 3U) == 3U) {
            return 0;
        }
    }
    return 1;
}

static int mutation_stress(void)
{
    unsigned char seed[TEST_IMAGE_SIZE];
    unsigned char input[512];
    make_image(seed);

    for (unsigned int iteration = 0U; iteration < 20000U; ++iteration) {
        unsigned int size = fuzz_next() % (sizeof(input) + 1U);
        for (unsigned int i = 0U; i < size; ++i) {
            input[i] = (unsigned char)fuzz_next();
        }
        if ((iteration & 1U) != 0U) {
            unsigned int copy_size = size < sizeof(seed) ? size : sizeof(seed);
            memcpy(input, seed, copy_size);
            for (unsigned int change = 0U; change < 1U + fuzz_next() % 4U;
                 ++change) {
                if (size != 0U) {
                    unsigned int index = fuzz_next() % size;
                    input[index] ^= (unsigned char)(1U << (fuzz_next() & 7U));
                }
            }
        }
        if (!parsed_image_is_safe(input, size)) {
            fprintf(stderr, "ELF parser returned unsafe metadata at mutation %u\n",
                    iteration);
            return 0;
        }
    }
    return 1;
}

int main(void)
{
    unsigned char image[TEST_IMAGE_SIZE];
    struct elf32_image_info info;

    make_image(image);
    if (elf32_validate(image, sizeof(image), &info) != ELF32_VALID ||
        info.entry != USER_ADDRESS || info.load_segment_count != 1U ||
        info.lowest_address != USER_ADDRESS ||
        info.highest_address != USER_ADDRESS + 8U ||
        info.segments[0].file_size != 4U ||
        info.segments[0].memory_size != 8U) {
        fputs("valid ELF32 image was not parsed correctly\n", stderr);
        return 1;
    }

    if (!expect_result("null image", 0, sizeof(image), ELF32_BAD_ARGUMENT) ||
        !expect_result("short header", image, ELF_HEADER_SIZE - 1U,
                       ELF32_TRUNCATED_HEADER)) {
        return 1;
    }
    image[0] = 0U;
    if (!expect_result("bad magic", image, sizeof(image), ELF32_BAD_MAGIC)) {
        return 1;
    }
    make_image(image);
    put_u32(&image[28], 0xfffffff0U);
    if (!expect_result("out-of-range program table", image, sizeof(image),
                       ELF32_BAD_PROGRAM_TABLE)) {
        return 1;
    }
    make_image(image);
    put_u32(&image[68], 9U);
    if (!expect_result("file size exceeds memory size", image, sizeof(image),
                       ELF32_BAD_LOAD_SEGMENT)) {
        return 1;
    }
    make_image(image);
    put_u32(&image[76], 7U);
    if (!expect_result("writable executable segment", image, sizeof(image),
                       ELF32_BAD_LOAD_SEGMENT)) {
        return 1;
    }
    make_image(image);
    put_u32(&image[24], USER_ADDRESS + 16U);
    if (!expect_result("entry outside executable bytes", image, sizeof(image),
                       ELF32_ENTRY_NOT_EXECUTABLE)) {
        return 1;
    }
    if (!elf32_validation_demo()) {
        fputs("built-in ELF validation regression demo failed\n", stderr);
        return 1;
    }
    if (!mutation_stress()) {
        return 1;
    }
    puts("ELF parser tests passed (20,000 deterministic mutations).");
    return 0;
}
