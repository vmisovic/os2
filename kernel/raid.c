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
#include "block_desc.h"

#define RETURN(r) do { ret = (r); goto defer; } while (0)
typedef struct block_desc block_desc;

enum RAID_STATE { NONE, HEALTY, RECOVERABLE, FAILED };
#define MAX_RAID_DISKS (RAID_DEV_END + 1 - RAID_DEV_START)

struct {
	struct spinlock lock;
	enum RAID_TYPE type;
	enum RAID_STATE state;
	int disk_healty[MAX_RAID_DISKS];
	uint map[MAX_RAID_DISKS]; // disk to dev map
	uint disk_num;
	uint block_num;
	block_desc (*data_desc)(uint);
	block_desc (*parity_desc)(uint);
} raid;

// called from kernel main()
void raidinit() {
	raid.state = NONE;
	initlock(&raid.lock, "raid");
	// all disks on startup are HEALTY
	raid.disk_num = MAX_RAID_DISKS;
	raid.block_num = MAX_RAID_DISKS * (BLOCKS_PER_DISK - 1);
	for (uint i = 0; i < MAX_RAID_DISKS; i++) {
		raid.disk_healty[i] = 1;
		raid.map[i] = RAID_DEV_START + i;
	}
}

block_desc raid0_data_desc(uint blockno);
block_desc raid1_data_desc(uint blockno);
block_desc raid01_data_desc(uint blockno);
block_desc raid4_data_desc(uint blockno);
block_desc raid5_data_desc(uint blockno);

block_desc raid01_mirror_block(uint blockno);

block_desc raid4_parity_desc(uint blockno);
block_desc raid5_parity_desc(uint blockno);

void raid_init(enum RAID_TYPE type) {
	acquire(&raid.lock);

	raid.type = type;
	raid.state = HEALTY;
	switch (raid.type) {
		case RAID0:
			raid.data_desc = raid0_data_desc;
			raid.parity_desc = 0;
			break;
		case RAID1:
			raid.data_desc = raid1_data_desc;
			raid.parity_desc = 0;
			break;
		case RAID0_1:
			raid.data_desc = raid01_data_desc;
			raid.parity_desc = 0;
			break;
		case RAID4:
			raid.data_desc = raid4_data_desc;
			raid.parity_desc = raid4_parity_desc;
			break;
		case RAID5:
			raid.data_desc = raid5_data_desc;
			raid.parity_desc = raid5_parity_desc;
			break;
	}
	for (uint i = 0; i < raid.disk_num; i++) {
		raid.map[i] = RAID_DEV_START + i;
		// write metadata
	}

	release(&raid.lock);
}

uint dev_to_disk(uint dev) {
	for (uint i = 0; i < raid.disk_num; i++) {
		if (raid.map[i] == dev)
			return i;
	}
	return MAX_RAID_DISKS;
}

int raid_read(uint blockno, uchar *buff) {
	if (raid.state == NONE)
		return -1;
	if (blockno >= raid.block_num)
		return -2;
	if (raid.state == FAILED)
		return -3;
	return 0;
}

int raid_write(uint blockno, uchar *buff) {
	if (raid.state == NONE)
		return -1;
	if (blockno >= raid.block_num)
		return -2;
	if (raid.state == FAILED)
		return -3;
	return 0;
}

int raid_disk_fail(uint dev) {
	virtio_disk_failed(dev);

	int ret = 0;
	acquire(&raid.lock);

	uint diskn = dev_to_disk(dev);
	if (diskn == MAX_RAID_DISKS)
		RETURN(-1);
	raid.disk_healty[diskn] = 0;
	// purge cache?
defer:
	release(&raid.lock);
	return ret;
}

int raid_disk_repaired(uint dev) {
	virtio_disk_repaired(dev);

	int ret = 0;
	acquire(&raid.lock);

	uint diskn = dev_to_disk(dev);
	if (diskn == MAX_RAID_DISKS)
		RETURN(-1);
	raid.disk_healty[diskn] = 1;
	// recover data
defer:
	release(&raid.lock);
	return ret;
}

void raid_info(uint *blkn, uint *blks, uint *diskn) {
	acquire(&raid.lock);
	*blkn = raid.block_num;
	*blks = BSIZE;
	*diskn = raid.disk_num;
	release(&raid.lock);
}

void raid_destroy() {
	acquire(&raid.lock);

	release(&raid.lock);
}

block_desc raid0_data_desc(uint blockno) {
	return (block_desc){
		.dev = raid.map[blockno % raid.disk_num],
		.blockno = 1 + blockno / raid.disk_num,
		.data = 0,
		.ignore_read = 0
	};
}

block_desc raid1_data_desc(uint blockno) {
	uint i = 0;
	while (raid.disk_healty[i] == 0) i++;
	return (block_desc) {
		.dev = raid.map[i],
		.blockno = 1 + blockno,
		.data = 0,
		.ignore_read = 0
	};
}

block_desc raid01_data_desc(uint blockno) {
	uint strife = raid.disk_num / 2;
	uint disk = blockno % strife;
	if (raid.disk_healty[disk] == 0) // disk not HEALTY
		disk += strife;
	return (block_desc){
		.dev = raid.map[disk],
		.blockno = 1 + blockno / strife,
		.data = 0,
		.ignore_read = 0
	};
}

block_desc raid01_mirror_block(uint blockno) {
	// mirror or copy block is either failed block
	// or in second half if data disk in first is healty
	uint strife = raid.disk_num / 2;
	uint disk = blockno % strife;
	if (raid.disk_healty[disk] == 1)
		disk += strife;
	return (block_desc){
		.dev = raid.map[disk],
		.blockno = 1 + blockno / strife,
		.data = 0,
		.ignore_read = 1
	};
}

block_desc raid4_data_desc(uint blockno) {
	uint strife = raid.disk_num - 1;
	return (block_desc){
		.dev = raid.map[blockno % strife],
		.blockno = 1 + blockno / strife,
		.data = 0,
		.ignore_read = 0
	};
}

block_desc raid4_parity_desc(uint blockno) {
	uint strife = raid.disk_num - 1;
	return (block_desc){
		.dev = raid.map[raid.disk_num],
		.blockno = 1 + blockno / strife,
		.data = 0,
		.ignore_read = 0
	};
}

block_desc raid5_data_desc(uint blockno) {
	uint strife = raid.disk_num - 1;
	uint disk_blockno = blockno / strife;
	uint disk = (blockno % strife >= disk_blockno % raid.disk_num);
	return (block_desc){
		.dev = raid.map[disk],
		.blockno = 1 + disk_blockno,
		.data = 0,
		.ignore_read = 0
	};
}

block_desc raid5_parity_desc(uint blockno) {
	uint strife = raid.disk_num - 1;
	uint disk_blockno = blockno / strife;
	uint disk = disk_blockno / raid.disk_num;
	return (block_desc){
		.dev = raid.map[disk],
		.blockno = 1 + disk_blockno,
		.data = 0,
		.ignore_read = 0
	};
}
