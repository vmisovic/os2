#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "spinlock.h"
#include "proc.h"
#include "sleeplock.h"
#include "fs.h"
#include "buf.h"
#include "block_desc.h"

#define RETURN(r) do { ret = (r); goto defer; } while (0)

typedef struct block_desc block_desc;
#define BLOCK_DESC(disk, disk_blockno, disk_data, ir) \
	(block_desc){ \
		.dev = raid.map[(disk)], \
		.blockno = 1 + (disk_blockno), \
		.data = (disk_data), \
		.ignore_read = (ir) \
	}

enum RAID_STATE { NONE, HEALTY, RECOVERABLE, FAILED };
#define MAX_RAID_DISKS (RAID_DEV_END + 1 - RAID_DEV_START)

#define DATA_DEV   8
#define PARITY_DEV 9

static struct {
	struct sleeplock lock;
	enum RAID_TYPE type;
	enum RAID_STATE state;
	int disk_healty[MAX_RAID_DISKS];
	uint map[MAX_RAID_DISKS]; // disk to dev map
	uint disk_num;
	uint block_num;
	block_desc (*data_desc)(uint);
	block_desc (*parity_desc)(uint);
} raid;

static uchar recovery_buff[MAX_RAID_DISKS][BSIZE];

// called from kernel main()
void raidinit() {
	raid.state = NONE;
	initsleeplock(&raid.lock, "raid");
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
block_desc raid4_parity_desc(uint blockno);
block_desc raid5_parity_desc(uint blockno);

block_desc raid01_mirror_desc(uint blockno, uchar *data);

void recalculate_parity(uchar *parity, uchar *old_data, uchar *new_data);
void recover_block(uint failed_disk, uint blockno, uchar *buff);

void raid_init(enum RAID_TYPE type) {
	acquiresleep(&raid.lock);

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

	releasesleep(&raid.lock);
}

uint dev_to_disk(uint dev) {
	for (uint i = 0; i < raid.disk_num; i++) {
		if (raid.map[i] == dev)
			return i;
	}
	return MAX_RAID_DISKS;
}

int raid_read(uint blockno, uchar *buff) {
	int ret = 0;
	acquiresleep(&raid.lock);
	if (raid.state == NONE)
		RETURN(-1);
	if (blockno >= raid.block_num)
		RETURN(-2);
	if (raid.state == FAILED)
		RETURN(-3);

	block_desc request[2];
	request[0] = raid.data_desc(blockno);
	uint request_len = 1;
	if (raid.parity_desc != 0) {
		request[1] = raid.parity_desc(blockno);
		request_len = 2;
	}

	virtio_multi_disk_rw(request, request_len, 0);
	uchar *data = request[0].data;
	memmove(buff, data, BSIZE);
	rrelease();
defer:
	releasesleep(&raid.lock);
	return ret;
}

int raid_write(uint blockno, uchar *buff) {
	int ret = 0;
	acquiresleep(&raid.lock);
	if (raid.state == NONE)
		RETURN(-1);
	if (blockno >= raid.block_num)
		RETURN(-2);
	if (raid.state == FAILED)
		RETURN(-3);

	block_desc request[MAX_RAID_DISKS];
	request[0] = raid.data_desc(blockno);
	uint request_len = 1;
	switch (raid.type) {
	case RAID0:
		break;
	case RAID1:
		for (int i = 0; i < raid.disk_num; i++) {
			if (raid.map[i] == request[0].dev)
				continue;
			request[request_len++] = BLOCK_DESC(i, blockno, buff, 1);
		}
		break;
	case RAID0_1:
		request[1] = raid01_mirror_desc(blockno, buff);
		request_len = 2;
		break;
	case RAID4:
	case RAID5:
		request[1] = raid.parity_desc(blockno);
		request_len = 2;
		virtio_multi_disk_rw(request, request_len, 0);

		recalculate_parity(request[1].data, request[0].data, buff);
		break;
	}
	memmove(request[0].data, buff, BSIZE);
	virtio_multi_disk_rw(request, request_len, 1);
	rrelease();
defer:
	releasesleep(&raid.lock);
	return ret;
}

int raid_disk_fail(uint dev) {
	int ret = 0;
	acquiresleep(&raid.lock);

	uint diskn = dev_to_disk(dev);
	if (diskn == MAX_RAID_DISKS)
		RETURN(-1);
	if (raid.disk_healty[diskn] == 0)
		RETURN(-2);
	raid.disk_healty[diskn] = 0;
	// purge cache?
defer:
	releasesleep(&raid.lock);
	return ret;
}

int raid_disk_repaired(uint dev) {
	int ret = 0;
	acquiresleep(&raid.lock);

	uint diskn = dev_to_disk(dev);
	if (diskn == MAX_RAID_DISKS)
		RETURN(-1);
	if (raid.disk_healty[diskn] == 1)
		RETURN(-2);
	// recover data
	raid.disk_healty[diskn] = 1;
defer:
	releasesleep(&raid.lock);
	return ret;
}

void raid_info(uint *blkn, uint *blks, uint *diskn) {
	acquiresleep(&raid.lock);
	*blkn = raid.block_num;
	*blks = BSIZE;
	*diskn = raid.disk_num;
	releasesleep(&raid.lock);
}

void raid_destroy() {
	acquiresleep(&raid.lock);

	releasesleep(&raid.lock);
}

block_desc raid0_data_desc(uint blockno) {
	uint disk = blockno % raid.disk_num;
	uint disk_blockno = blockno / raid.disk_num;

	uchar *data;
	uint found = rget(DATA_DEV, blockno, &data);
	return BLOCK_DESC(disk, disk_blockno, data, found);
}

block_desc raid1_data_desc(uint blockno) {
	uint disk = 0;
	while (raid.disk_healty[disk] == 0) disk++;
	uint disk_blockno = blockno;

	uchar *data;
	uint found = rget(DATA_DEV, blockno, &data);
	return BLOCK_DESC(disk, disk_blockno, data, found);
}

block_desc raid01_data_desc(uint blockno) {
	uint strife = raid.disk_num / 2;
	uint disk = blockno % strife;
	uint disk_blockno = blockno / strife;
	if (raid.disk_healty[disk] == 0) // disk not HEALTY
		disk += strife;

	uchar *data;
	uint found = rget(DATA_DEV, blockno, &data);
	return BLOCK_DESC(disk, disk_blockno, data, found);
}

block_desc raid01_mirror_desc(uint blockno, uchar *data) {
	// mirror or copy block is either failed block
	// or in second half if data disk in first is healty
	uint strife = raid.disk_num / 2;
	uint disk = blockno % strife;
	uint disk_blockno = blockno / strife;
	if (raid.disk_healty[disk] == 1)
		disk += strife;
	return BLOCK_DESC(disk, disk_blockno, data, 1);
}

block_desc raid4_data_desc(uint blockno) {
	uint strife = raid.disk_num - 1;
	uint disk = blockno % strife;
	uint disk_blockno = blockno / strife;

	uchar *data;
	uint found = rget(DATA_DEV, blockno, &data);
	if (!found && raid.disk_healty[disk] == 0) {
		recover_block(disk, disk_blockno, data);
		found = 1;
	}
	return BLOCK_DESC(disk, disk_blockno, data, found);
}

block_desc raid4_parity_desc(uint blockno) {
	uint strife = raid.disk_num - 1;
	uint disk = raid.disk_num;
	uint disk_blockno = blockno / strife;

	uchar *data;
	uint found = rget(PARITY_DEV, blockno / strife, &data);
	if (!found && raid.disk_healty[disk] == 0) {
		recover_block(disk, disk_blockno, data);
		found = 1;
	}
	return BLOCK_DESC(disk, disk_blockno, data, found);
}

block_desc raid5_data_desc(uint blockno) {
	uint strife = raid.disk_num - 1;
	uint disk_blockno = blockno / strife;
	uint disk = (blockno % strife >= disk_blockno % raid.disk_num);

	uchar *data;
	uint found = rget(DATA_DEV, blockno, &data);
	if (!found && raid.disk_healty[disk] == 0) {
		recover_block(disk, disk_blockno, data);
		found = 1;
	}
	return BLOCK_DESC(disk, disk_blockno, data, found);
}

block_desc raid5_parity_desc(uint blockno) {
	uint strife = raid.disk_num - 1;
	uint disk_blockno = blockno / strife;
	uint disk = disk_blockno / raid.disk_num;

	uchar *data;
	uint found = rget(PARITY_DEV, blockno / strife, &data);
	if (!found && raid.disk_healty[disk] == 0) {
		recover_block(disk, disk_blockno, data);
		found = 1;
	}
	return BLOCK_DESC(disk, disk_blockno, data, found);
}

void recalculate_parity(uchar *parity, uchar *old_data, uchar *new_data) {
	if (parity != 0) {
		for (int i = 0; i < BSIZE; i++)
			parity[i] ^= old_data[i] ^ new_data[i];
	}
}

void recover_block(uint failed_disk, uint blockno, uchar *buff) {
	block_desc request[MAX_RAID_DISKS];
	uint request_len = 0;
	for (uint i = 0; i < raid.disk_num; i++) {
		if (i == failed_disk)
			continue;
		request[request_len++] = BLOCK_DESC(i, blockno, recovery_buff[i], 0);
	}
	virtio_multi_disk_rw(request, request_len, 0);
	for (uint j = 0; j < BSIZE; j++) {
		buff[j] = 0;
		for (uint i = 0; i < raid.disk_num; i++) {
			if (i == failed_disk)
				continue;
			buff[j] ^= recovery_buff[i][j];
		}
	}
}
