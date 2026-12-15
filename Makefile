BUILD_DIR := build
ISO_ROOT := $(BUILD_DIR)/isodir
KERNEL := $(BUILD_DIR)/kernel.elf
ISO := $(BUILD_DIR)/tinyos.iso
DISK_IMAGE := disk/tinyos.img
RECOVERY_DISK_IMAGE := disk/tinyos-recovery.img
DISK_SIZE_MB := 16
QEMU_NETWORK := -netdev user,id=net0 -device rtl8139,netdev=net0
QEMU_AUDIO ?= -audiodev pa,id=tinyos-speaker -machine pc,pcspk-audiodev=tinyos-speaker
HOST_CC ?= cc
HOST_CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2 -no-pie
SANITIZER_FLAGS ?= -fsanitize=address,undefined -fno-omit-frame-pointer -g

CC := gcc
AS := nasm
LD := ld
CFLAGS := -m32 -std=c11 -ffreestanding -O2 -Wall -Wextra -Werror \
          -fno-stack-protector -fno-pic -fno-pie \
          -fno-asynchronous-unwind-tables -fno-unwind-tables

ifeq ($(DEBUG),1)
CFLAGS += -DHEAP_DEBUG
endif

.PHONY: all iso test sanitize-test check vm-check run serial-run compat-run no-net-run debug debug-run recovery-run clean disk-image

all: iso

$(BUILD_DIR)/tests:
	mkdir -p $@

$(BUILD_DIR)/tests/elf-test: tests/elf_test.c elf.c elf.h | $(BUILD_DIR)/tests
	$(HOST_CC) $(HOST_CFLAGS) tests/elf_test.c elf.c -o $@

$(BUILD_DIR)/tests/heap-test: tests/heap_test.c heap.c heap.h | $(BUILD_DIR)/tests
	$(HOST_CC) $(HOST_CFLAGS) tests/heap_test.c heap.c -o $@

$(BUILD_DIR)/tests/heap-debug-test: tests/heap_test.c heap.c heap.h | $(BUILD_DIR)/tests
	$(HOST_CC) $(HOST_CFLAGS) -DHEAP_DEBUG tests/heap_test.c heap.c -o $@

$(BUILD_DIR)/tests/elf-sanitize-test: tests/elf_test.c elf.c elf.h | $(BUILD_DIR)/tests
	$(HOST_CC) $(HOST_CFLAGS) $(SANITIZER_FLAGS) tests/elf_test.c elf.c -o $@

$(BUILD_DIR)/tests/heap-sanitize-test: tests/heap_test.c heap.c heap.h | $(BUILD_DIR)/tests
	$(HOST_CC) $(HOST_CFLAGS) $(SANITIZER_FLAGS) tests/heap_test.c heap.c -o $@

$(BUILD_DIR)/tests/heap-debug-sanitize-test: tests/heap_test.c heap.c heap.h | $(BUILD_DIR)/tests
	$(HOST_CC) $(HOST_CFLAGS) $(SANITIZER_FLAGS) -DHEAP_DEBUG tests/heap_test.c heap.c -o $@

test: $(BUILD_DIR)/tests/elf-test $(BUILD_DIR)/tests/heap-test $(BUILD_DIR)/tests/heap-debug-test
	$(BUILD_DIR)/tests/elf-test
	$(BUILD_DIR)/tests/heap-test
	$(BUILD_DIR)/tests/heap-debug-test

sanitize-test: $(BUILD_DIR)/tests/elf-sanitize-test \
		$(BUILD_DIR)/tests/heap-sanitize-test \
		$(BUILD_DIR)/tests/heap-debug-sanitize-test
	$(BUILD_DIR)/tests/elf-sanitize-test
	$(BUILD_DIR)/tests/heap-sanitize-test
	$(BUILD_DIR)/tests/heap-debug-sanitize-test

check: test
	$(MAKE) -B iso

vm-check: iso
	python3 tools/vm_regression.py --iso $(ISO)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/boot.o: boot.asm | $(BUILD_DIR)
	$(AS) -f elf32 $< -o $@

$(BUILD_DIR)/interrupts.o: interrupts.asm | $(BUILD_DIR)
	$(AS) -f elf32 $< -o $@

$(BUILD_DIR)/kernel.o: kernel.c block.h disk.h heap.h gdt.h elf.h pci.h rtl8139.h net.h power.h audio.h display.h keyboard.h timer.h pic.h serial.h mouse.h framebuffer.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/block.o: block.c block.h disk.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/display.o: display.c display.h framebuffer.h font8x16.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/keyboard.o: keyboard.c keyboard.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/timer.o: timer.c timer.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/pic.o: pic.c pic.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/serial.o: serial.c serial.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/mouse.o: mouse.c mouse.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/framebuffer.o: framebuffer.c framebuffer.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/elf.o: elf.c elf.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/pci.o: pci.c pci.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/rtl8139.o: rtl8139.c rtl8139.h pci.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/net.o: net.c net.h rtl8139.h timer.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/power.o: power.c power.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/audio.o: audio.c audio.h timer.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/hello_app.o: apps/hello.asm | $(BUILD_DIR)
	$(AS) -f elf32 $< -o $@

$(BUILD_DIR)/hello.elf: $(BUILD_DIR)/hello_app.o apps/user.ld
	$(LD) -m elf_i386 -T apps/user.ld -nostdlib -o $@ $(BUILD_DIR)/hello_app.o

$(BUILD_DIR)/filedemo_app.o: apps/filedemo.asm | $(BUILD_DIR)
	$(AS) -f elf32 $< -o $@

$(BUILD_DIR)/filedemo.elf: $(BUILD_DIR)/filedemo_app.o apps/user.ld
	$(LD) -m elf_i386 -T apps/user.ld -nostdlib -o $@ $(BUILD_DIR)/filedemo_app.o

$(BUILD_DIR)/disk.o: disk.c disk.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/heap.o: heap.c heap.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/gdt.o: gdt.c gdt.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KERNEL): $(BUILD_DIR)/boot.o $(BUILD_DIR)/interrupts.o $(BUILD_DIR)/kernel.o $(BUILD_DIR)/block.o $(BUILD_DIR)/disk.o $(BUILD_DIR)/display.o $(BUILD_DIR)/keyboard.o $(BUILD_DIR)/timer.o $(BUILD_DIR)/pic.o $(BUILD_DIR)/serial.o $(BUILD_DIR)/mouse.o $(BUILD_DIR)/framebuffer.o $(BUILD_DIR)/heap.o $(BUILD_DIR)/gdt.o $(BUILD_DIR)/elf.o $(BUILD_DIR)/pci.o $(BUILD_DIR)/rtl8139.o $(BUILD_DIR)/net.o $(BUILD_DIR)/power.o $(BUILD_DIR)/audio.o linker.ld
	$(LD) -m elf_i386 -T linker.ld -nostdlib -o $@ $(BUILD_DIR)/boot.o $(BUILD_DIR)/interrupts.o $(BUILD_DIR)/kernel.o $(BUILD_DIR)/block.o $(BUILD_DIR)/disk.o $(BUILD_DIR)/display.o $(BUILD_DIR)/keyboard.o $(BUILD_DIR)/timer.o $(BUILD_DIR)/pic.o $(BUILD_DIR)/serial.o $(BUILD_DIR)/mouse.o $(BUILD_DIR)/framebuffer.o $(BUILD_DIR)/heap.o $(BUILD_DIR)/gdt.o $(BUILD_DIR)/elf.o $(BUILD_DIR)/pci.o $(BUILD_DIR)/rtl8139.o $(BUILD_DIR)/net.o $(BUILD_DIR)/power.o $(BUILD_DIR)/audio.o
	grub-file --is-x86-multiboot $@

iso: $(KERNEL) $(BUILD_DIR)/hello.elf $(BUILD_DIR)/filedemo.elf grub.cfg
	set -eu; \
	staging=$$(mktemp -d /tmp/tinyos-isodir.XXXXXX); \
	image=$$(mktemp /tmp/tinyos-image.XXXXXX.iso); \
	trap 'rm -rf "$$staging"; rm -f "$$image"' EXIT; \
	mkdir -p "$$staging/boot/grub" "$$staging/boot/apps" "$(ISO_ROOT)/boot/grub" "$(ISO_ROOT)/boot/apps"; \
	cp "$(KERNEL)" "$$staging/boot/kernel.elf"; \
	cp "$(BUILD_DIR)/hello.elf" "$$staging/boot/apps/hello.elf"; \
	cp "$(BUILD_DIR)/filedemo.elf" "$$staging/boot/apps/filedemo.elf"; \
	cp grub.cfg "$$staging/boot/grub/grub.cfg"; \
	grub-mkrescue -o "$$image" "$$staging"; \
	xorriso -osirrox on -indev "$$image" -extract /boot/kernel.elf "$$staging/kernel.checked"; \
	cmp "$(KERNEL)" "$$staging/kernel.checked"; \
	xorriso -osirrox on -indev "$$image" -extract /boot/grub/grub.cfg "$$staging/grub.checked"; \
	cmp grub.cfg "$$staging/grub.checked"; \
	xorriso -osirrox on -indev "$$image" -extract /boot/apps/hello.elf "$$staging/hello.checked"; \
	cmp "$(BUILD_DIR)/hello.elf" "$$staging/hello.checked"; \
	xorriso -osirrox on -indev "$$image" -extract /boot/apps/filedemo.elf "$$staging/filedemo.checked"; \
	cmp "$(BUILD_DIR)/filedemo.elf" "$$staging/filedemo.checked"; \
	cp "$(KERNEL)" "$(ISO_ROOT)/boot/kernel.elf"; \
	cp "$(BUILD_DIR)/hello.elf" "$(ISO_ROOT)/boot/apps/hello.elf"; \
	cp "$(BUILD_DIR)/filedemo.elf" "$(ISO_ROOT)/boot/apps/filedemo.elf"; \
	cp grub.cfg "$(ISO_ROOT)/boot/grub/grub.cfg"; \
	cp "$$image" "$(ISO)"

disk-image:
	mkdir -p disk
	if [ ! -f "$(DISK_IMAGE)" ]; then truncate -s $(DISK_SIZE_MB)M "$(DISK_IMAGE)"; fi

run: iso disk-image
	qemu-system-i386 -boot order=d -cdrom $(ISO) -drive file=$(DISK_IMAGE),format=raw,if=ide,index=0,media=disk -m 128M $(QEMU_NETWORK) $(QEMU_AUDIO)

serial-run: iso disk-image
	qemu-system-i386 -boot order=d -cdrom $(ISO) -drive file=$(DISK_IMAGE),format=raw,if=ide,index=0,media=disk -serial stdio -m 128M $(QEMU_NETWORK) $(QEMU_AUDIO)

# Compatibility profile: older emulated i386 CPU model, still with supported devices.
compat-run: iso disk-image
	qemu-system-i386 -boot order=d -cdrom $(ISO) -drive file=$(DISK_IMAGE),format=raw,if=ide,index=0,media=disk -serial stdio -m 128M -cpu qemu32 -smp 1 $(QEMU_NETWORK) $(QEMU_AUDIO)

# Missing-NIC profile: verify the kernel remains usable without an RTL8139 device.
no-net-run: iso disk-image
	qemu-system-i386 -boot order=d -cdrom $(ISO) -drive file=$(DISK_IMAGE),format=raw,if=ide,index=0,media=disk -serial stdio -m 128M -cpu qemu32 -smp 1 -net none $(QEMU_AUDIO)

debug:
	$(MAKE) clean
	$(MAKE) DEBUG=1 iso

debug-run: debug disk-image
	qemu-system-i386 -boot order=d -cdrom $(ISO) -drive file=$(DISK_IMAGE),format=raw,if=ide,index=0,media=disk -m 128M $(QEMU_NETWORK) $(QEMU_AUDIO)

recovery-run: iso
	mkdir -p disk
	if [ ! -f "$(RECOVERY_DISK_IMAGE)" ]; then truncate -s $(DISK_SIZE_MB)M "$(RECOVERY_DISK_IMAGE)"; fi
	qemu-system-i386 -boot order=d -cdrom $(ISO) -drive file=$(RECOVERY_DISK_IMAGE),format=raw,if=ide,index=0,media=disk -m 128M $(QEMU_NETWORK) $(QEMU_AUDIO)

clean:
	rm -rf $(BUILD_DIR)
