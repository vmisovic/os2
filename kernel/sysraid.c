#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "syscall.h"
#include "defs.h"

uint64 sys_init_raid(void) {
	int raid_type;
	argint(0, &raid_type);
	if (raid_type < RAID0 || raid_type > RAID5)
		return -1;
	init_raid((enum RAID_TYPE)raid_type);
	return 0;
}

uint64 sys_read_raid(void) {
	int blkn;
	uint64 pdata;
	argint(0, &blkn);
	argaddr(1, &pdata);
	return read_raid(blkn, pdata);
}

uint64 sys_write_raid(void) {
	int blkn;
	uint64 pdata;
	argint(0, &blkn);
	argaddr(1, &pdata);
	return write_raid(blkn, pdata);
}

uint64 sys_disk_fail_raid(void) {
	int diskn;
	argint(0, &diskn);
	return disk_fail_raid(diskn);
}

uint64 sys_disk_repaired_raid(void) {
	int diskn;
	argint(0, &diskn);
	return disk_repaired_raid(diskn);
}

uint64 sys_info_raid(void) {
	uint blkn, blks, diskn;
	info_raid(&blkn, &blks, &diskn);

	uint64 blknva;
	uint64 blksva;
	uint64 disknva;
	argaddr(0, &blknva);
	argaddr(1, &blksva);
	argaddr(2, &disknva);
	struct proc *p = myproc();
	if (copyout(p->pagetable, blknva, (char*)&blkn, sizeof(blkn)) < 0 ||
	    copyout(p->pagetable, blksva, (char*)&blks, sizeof(blks)) < 0 ||
	    copyout(p->pagetable, disknva, (char*)&diskn, sizeof(diskn)) < 0)
		return -1;

	return 0;
}

uint64 sys_destroy_raid(void) {
	destroy_raid();
	return 0;
}
