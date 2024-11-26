#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"

uint64 sys_init_raid(void) {
	return 0;
}

uint64 sys_read_raid(void) {
	int blkn;
	argint(0, &blkn);
	return 0;
}

uint64 sys_write_raid(void) {
	int blkn;
	argint(0, &blkn);
	return 0;
}

uint64 sys_disk_fail_raid(void) {
	int diskn;
	argint(0, &diskn);
	return 0;
}

uint64 sys_disk_repaired_raid(void) {
	int diskn;
	argint(0, &diskn);
	return 0;
}

uint64 sys_info_raid(void) {
	return 0;
}

uint64 sys_destroy_raid(void) {
	return 0;
}
