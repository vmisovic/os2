K = kernel
U = user
B = build
# where to store disks
D = $B
fs = $B/fs.img

SRCS = $(wildcard $K/*.S) $(wildcard $K/*.c)
OBJS = $(patsubst $K/%.c,$B/$K/%.o,$(patsubst $K/%.S,$B/$K/%.o,$(SRCS)))

target = $B/target

# riscv64-unknown-elf- or riscv64-linux-gnu-
# perhaps in /opt/riscv/bin
#TOOLPREFIX = 

# Try to infer the correct TOOLPREFIX if not set
ifndef TOOLPREFIX
TOOLPREFIX := $(shell if riscv64-unknown-elf-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-unknown-elf-'; \
	elif riscv64-linux-gnu-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-linux-gnu-'; \
	elif riscv64-unknown-linux-gnu-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-unknown-linux-gnu-'; \
	else echo "***" 1>&2; \
	echo "*** Error: Couldn't find a riscv64 version of GCC/binutils." 1>&2; \
	echo "*** To turn off this error, run 'gmake TOOLPREFIX= ...'." 1>&2; \
	echo "***" 1>&2; exit 1; fi)
endif

ifndef DISKS
DISKS := 2 # How many RAID disks
endif

#size of block is 1K
ifndef BLOCKS_PER_DISK
BLOCKS_PER_DISK:= 128
endif

RAID_DISKS = $(shell count=`expr $(DISKS)`; for i in `seq 1 $$count`; do echo -n "$D/disk_$$i.img "; done)

$(RAID_DISKS):
	mkdir -p $D
	qemu-img create $@ $(BLOCKS_PER_DISK)K

QEMU = qemu-system-riscv64

CC = $(TOOLPREFIX)gcc
AS = $(TOOLPREFIX)gas
LD = $(TOOLPREFIX)ld
OBJCOPY = $(TOOLPREFIX)objcopy
OBJDUMP = $(TOOLPREFIX)objdump

CFLAGS = -Wall -Werror -O0 -fno-omit-frame-pointer -ggdb -gdwarf-2
CFLAGS += -DDISKS=$(DISKS) -DBLOCKS_PER_DISK=$(BLOCKS_PER_DISK) #-DMEM=$(MEM)
CFLAGS += -MD
CFLAGS += -mcmodel=medany
CFLAGS += -ffreestanding -fno-common -nostdlib -mno-relax
CFLAGS += -I.
CFLAGS += $(shell $(CC) -fno-stack-protector -E -x c /dev/null >/dev/null 2>&1 && echo -fno-stack-protector)

# Disable PIE when possible (for Ubuntu 16.10 toolchain)
ifneq ($(shell $(CC) -dumpspecs 2>/dev/null | grep -e '[^f]no-pie'),)
CFLAGS += -fno-pie -no-pie
endif
ifneq ($(shell $(CC) -dumpspecs 2>/dev/null | grep -e '[^f]nopie'),)
CFLAGS += -fno-pie -nopie
endif

LDFLAGS = -z max-page-size=4096

$B:
	mkdir -p $B
	mkdir -p $B/$K
	mkdir -p $B/$U

$B/$K/%.o: $K/%.c | $B
	$(CC) $(CFLAGS) -c $< -o $@

$B/$K/%.o: $K/%.S | $B
	$(CC) $(CFLAGS) -c $< -o $@

$(target): $(OBJS) $K/kernel.ld $U/initcode
	$(LD) $(LDFLAGS) -T $K/kernel.ld -o $(target) $(OBJS)
	$(OBJDUMP) -S $(target) > $(target).asm
	$(OBJDUMP) -t $(target) | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $(target).sym

$U/initcode: $U/initcode.S
	$(CC) $(CFLAGS) -march=rv64g -nostdinc -c $U/initcode.S -o $U/initcode.o
	$(LD) $(LDFLAGS) -N -e start -Ttext 0 -o $U/initcode.out $U/initcode.o
	$(OBJCOPY) -S -O binary $U/initcode.out $U/initcode
	$(OBJDUMP) -S $U/initcode.o > $U/initcode.asm

tags: $(OBJS) _init
	etags *.S *.c

ULIB = $U/ulib.o $U/usys.o $U/printf.o $U/umalloc.o

_%: %.o $(ULIB)
	$(LD) $(LDFLAGS) -T $U/user.ld -o $@ $^
	$(OBJDUMP) -S $@ > $*.asm
	$(OBJDUMP) -t $@ | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $*.sym

$U/usys.S : $U/usys.pl
	perl $U/usys.pl > $U/usys.S

$U/usys.o : $U/usys.S
	$(CC) $(CFLAGS) -c -o $U/usys.o $U/usys.S

$U/_forktest: $U/forktest.o $(ULIB)
	# forktest has less library code linked in - needs to be small
	# in order to be able to max out the proc table.
	$(LD) $(LDFLAGS) -N -e main -Ttext 0 -o $U/_forktest $U/forktest.o $U/ulib.o $U/usys.o
	$(OBJDUMP) -S $U/_forktest > $U/forktest.asm

mkfs/mkfs: mkfs/mkfs.c $K/fs.h $K/param.h
	gcc -Werror -Wall -I. -o mkfs/mkfs mkfs/mkfs.c

# Prevent deletion of intermediate files, e.g. cat.o, after first build, so
# that disk image changes after first build are persistent until clean.  More
# details:
# http://www.gnu.org/software/make/manual/html_node/Chained-Rules.html
.PRECIOUS: %.o

UPROGS=\
	$U/_cat\
	$U/_echo\
	$U/_forktest\
	$U/_grep\
	$U/_init\
	$U/_kill\
	$U/_ln\
	$U/_ls\
	$U/_mkdir\
	$U/_rm\
	$U/_sh\
	$U/_stressfs\
	$U/_usertests\
	$U/_grind\
	$U/_wc\
	$U/_zombie\
	$U/_maxout_vm\
	$U/_javni_test

$(fs): mkfs/mkfs README $(UPROGS)
	mkfs/mkfs $(fs) README $(UPROGS)

clean: 
	rm -rf build
	rm -f *.tex *.dvi *.idx *.aux *.log *.ind *.ilg \
	*/*.o */*.d */*.asm */*.sym \
	$U/initcode $U/initcode.out $(fs) \
	mkfs/mkfs .gdbinit \
	$U/usys.S \
	$(UPROGS) \
	$(RAID_DISKS)

# try to generate a unique GDB port
GDBPORT = $(shell expr `id -u` % 5000 + 25000)
# QEMU's gdb stub command line changed in 0.11
QEMUGDB = $(shell if $(QEMU) -help | grep -q '^-gdb'; \
	then echo "-gdb tcp::$(GDBPORT)"; \
	else echo "-s -p $(GDBPORT)"; fi)

ifndef CPUS
CPUS := 1
endif

ifndef MEM
MEM := 16M
endif

QEMUOPTS = -machine virt -bios none -kernel $(target) -m $(MEM) -smp $(CPUS) -nographic
QEMUOPTS += -global virtio-mmio.force-legacy=false
QEMUOPTS += -drive file=$(fs),if=none,format=raw,id=x0
QEMUOPTS += -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0

QEMUOPTS += $(shell count=`expr $(DISKS)`; for i in `seq 1 $$count`;\
	do \
	did=`expr $$i`; echo -n "-drive file=$D/disk_$$i.img,if=none,format=raw,id=x$$did ";\
	echo -n "-device virtio-blk-device,drive=x$$did,bus=virtio-mmio-bus.$$did ";\
	done)

qemu: $(target) $(fs) $(RAID_DISKS)
	$(QEMU) $(QEMUOPTS)

.gdbinit: .gdbinit.tmpl-riscv
	sed "s/:1234/:$(GDBPORT)/" < $^ > $@

qemu-gdb: $(target) .gdbinit $(fs) $(RAID_DISKS)
	@echo "*** Now run 'gdb' in another window." 1>&2
	$(QEMU) $(QEMUOPTS) -S $(QEMUGDB)

-include $(OBJS:.o=.d)

$B/$K/%.d: $K/%.c | $B
	$(CC) -MM $(CFLAGS) $< -MF $@ -MT '$(patsubst %.d,%.o,$@)'

$B/$K/%.d: $K/%.S | $B
	$(CC) -MM $(CFLAGS) $< -MF $@ -MT '$(patsubst %.d,%.o,$@)'

-include $B/*/*.d $U/*.d
