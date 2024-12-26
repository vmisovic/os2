#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "syscall.h"
#include "defs.h"
#include "fs.h"

#define RETURN(r) do { ret = (r); goto defer; } while (0)

uint64 sys_init_raid(void) {
	int raid_type;
	argint(0, &raid_type);
	if (raid_type < RAID0 || raid_type > RAID5)
		return -1;
	raid_init((enum RAID_TYPE)raid_type);
	return 0;
}


uint64 sys_read_raid(void) {
	int blkn;
	uint64 dstva;
	argint(0, &blkn);
	argaddr(1, &dstva);

	uchar *buff = kalloc();
	if (buff != 0) {
		int ret = raid_read(blkn, buff);
		if (ret < 0)
			RETURN(ret);
		struct proc *p = myproc();
		if (copyout(p->pagetable, dstva, (char*)buff, BSIZE) < 0)
			RETURN(-4);
	defer:
		kfree(buff);
		return ret;
	}
	return -5;
}

uint64 sys_write_raid(void) {
	int blkn;
	uint64 srcva;
	argint(0, &blkn);
	argaddr(1, &srcva);

	uchar *buff = kalloc();
	if (buff != 0) {
		int ret = 0;
		struct proc *p = myproc();
		if (copyin(p->pagetable, (char*)buff, srcva, BSIZE) < 0)
			RETURN(-4);
		RETURN(raid_write(blkn, buff));
	defer:
		kfree(buff);
		return ret;
	}
	return -5;
}

uint64 sys_disk_fail_raid(void) {
	int dev;
	argint(0, &dev);
	virtio_disk_failed(dev);
	return raid_disk_fail(dev);
}

uint64 sys_disk_repaired_raid(void) {
	int dev;
	argint(0, &dev);
	virtio_disk_repaired(dev);
	return raid_disk_repaired(dev);
}

uint64 sys_info_raid(void) {
	uint blkn, blks, diskn;
	raid_info(&blkn, &blks, &diskn);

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
	raid_destroy();
	return 0;
}
