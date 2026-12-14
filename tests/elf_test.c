#include <stdio.h>
#include <string.h>

#include "../elf.h"

enum {
    TEST_IMAGE_SIZE = 88,
    ELF_HEADER_SIZE = 52,
    PROGRAM_HEADER_SIZE = 32,
    USER_ADDRESS = 0x00400000U
};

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
    puts("ELF parser tests passed.");
    return 0;
}
