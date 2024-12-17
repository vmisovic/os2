#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "spinlock.h"
#include "proc.h"
#include "sleeplock.h"
#include "fs.h"
#include "buf.h"
#include "file.h"

static enum RAID_TYPE type;

void init_raid(enum RAID_TYPE raid) {
	type = raid;
}

int read_raid(int blkn, uchar *buff) {
	return 0;
}

int write_raid(int blkn, uchar *buff) {
	return 0;
}

int disk_fail_raid(int diskn) {
	if (diskn < 0 || diskn >= DISKS)
		return -1;
	return 0;
}

int disk_repaired_raid(int diskn) {
	if (diskn < 0 || diskn >= DISKS)
		return -1;
	return 0;
}

void info_raid(uint *blkn, uint *blks, uint *diskn) {

}

void destroy_raid() {

}
