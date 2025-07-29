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
#define BLOCK_DESC(disk, disk_blockno, data_ptr, ir) \
	(block_desc){ \
		.dev = raid.map[(disk)], \
		.blockno = 1 + (disk_blockno), \
		.data = (data_ptr), \
		.ignore_read = (ir) \
	}

enum RAID_STATE { NONE, HEALTY, RECOVERABLE, FAILED };
#define MAX_RAID_DISKS (RAID_DEV_END + 1 - RAID_DEV_START)

// virtio_multi_disk_rw int write arg
#define RD 0
#define WR 1

// data and parity dev used in raid cache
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

static uchar temp[BSIZE];
static uchar transfer_buff[MAX_RAID_DISKS][BSIZE];

// called from kernel main()
void raidinit() {
	initsleeplock(&raid.lock, "raid");
	raid.state = NONE;
	raid.disk_num = 0;
	raid.block_num = 0;
	// all disks on startup are HEALTY
	for (uint i = 0; i < MAX_RAID_DISKS; i++) {
		raid.disk_healty[i] = 1;
		raid.map[i] = RAID_DEV_START + i;
	}
	// find if raid already exists
}

block_desc raid0_data_desc(uint blockno);
block_desc raid1_data_desc(uint blockno);
block_desc raid01_data_desc(uint blockno);
block_desc raid4_data_desc(uint blockno);
block_desc raid5_data_desc(uint blockno);
block_desc raid4_parity_desc(uint blockno);
block_desc raid5_parity_desc(uint blockno);

uint raid1_disk_selector();
block_desc raid01_mirror_desc(uint blockno, uchar *data);

void recalculate_parity(uchar *parity, uchar *old_data, uchar *new_data);
void recover_block(uint failed_disk, uint blockno, uchar *buff);

int raid_init(enum RAID_TYPE type) {
	int ret = 0;
	acquiresleep(&raid.lock);
	if (raid.state == HEALTY || raid.state == RECOVERABLE)
		RETURN(-1);

	// example:
	// disk healty: 1 0 1 1 0 0 1
	// disk map: 	1 2 3 4 5 6 7
	// result:
	// disk healty: 1 1 1 1 0 0 0
	// disk map: 	1 3 4 7 ? ? ?
	// disk_num:	4
	raid.disk_num = 0;
	for (uint i = 0; i < MAX_RAID_DISKS - 1; i++) {
		// if healty increment and continue
		if (raid.disk_healty[i] == 1) {
			raid.disk_num++;
			continue;
		}
		// find next healty disk
		for (uint j = i + 1; j < MAX_RAID_DISKS; j++) {
			if (raid.disk_healty[j] == 1) {
				raid.disk_healty[i] = 1;
				raid.disk_healty[j] = 0;
				uint temp = raid.map[i];
				raid.map[i] = raid.map[j];
				raid.map[j] = temp;
				// next found and swaped
				// increment
				raid.disk_num++;
				break;
			}
		}
		// no more healty disks - break
		if (raid.disk_healty[i] == 0)
			break;
	}
	// if there are more than 2 healty disks sort them
	// only for easier checking if all raids work / debugging
	if (raid.disk_num > 2) {
		for (uint i = 0; i < raid.disk_num - 1; i++) {
			for (uint j = i + 1; j < raid.disk_num; j++) {
				if (raid.map[i] > raid.map[j]) {
					int temp = raid.map[i];
					raid.map[i] = raid.map[j];
					raid.map[j] = temp;
				}
			}
		}
	}

	raid.block_num = (BLOCKS_PER_DISK - 1);
	switch (type) {
	case RAID0:
		if (raid.disk_num < 1) goto not_enough;
		raid.data_desc = raid0_data_desc;
		raid.parity_desc = 0;
		raid.block_num *= raid.disk_num;
		break;
	case RAID1:
		if (raid.disk_num < 2) goto not_enough;
		raid.data_desc = raid1_data_desc;
		raid.parity_desc = 0;
		raid.block_num *= 1;
		break;
	case RAID0_1:
		if (raid.disk_num < 4) goto not_enough;
		raid.data_desc = raid01_data_desc;
		raid.parity_desc = 0;
		raid.block_num *= raid.disk_num / 2;
		break;
	case RAID4:
		if (raid.disk_num < 3) goto not_enough;
		raid.data_desc = raid4_data_desc;
		raid.parity_desc = raid4_parity_desc;
		raid.block_num *= (raid.disk_num - 1);
		break;
	case RAID5:
		if (raid.disk_num < 3) goto not_enough;
		raid.data_desc = raid5_data_desc;
		raid.parity_desc = raid5_parity_desc;
		raid.block_num *= (raid.disk_num - 1);
		break;
	default:
		panic("raid_init switch(raid.type)");
	}

	// clear disks (only not necessary for RAID0)
	memset(temp, 0, BSIZE);
	block_desc request[MAX_RAID_DISKS];
	uint request_len = raid.disk_num;
	for (uint i = 0; i < raid.disk_num; i++)
		request[i] = BLOCK_DESC(i, 0, temp, 1);
	// including metadata blocks
	for (uint blockno = 0; blockno < BLOCKS_PER_DISK; blockno++) {
		for (uint i = 0; i < raid.disk_num; i++)
			request[i].blockno = blockno;
		virtio_multi_disk_rw(request, request_len, WR);
	}

	raid.state = HEALTY;
	raid.type = type;
	for (uint i = 0; i < raid.disk_num; i++) {
		// write metadata
	}
	RETURN(0);

not_enough:
	raid.state = NONE;
	raid.block_num = 0;
	RETURN(-2);

defer:
	releasesleep(&raid.lock);
	return ret;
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

	virtio_multi_disk_rw(request, request_len, RD);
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
		virtio_multi_disk_rw(request, request_len, RD);

		recalculate_parity(request[1].data, request[0].data, buff);
		break;
	default:
		panic("raid_write switch(raid.type)");
	}
	memmove(request[0].data, buff, BSIZE);
	virtio_multi_disk_rw(request, request_len, WR);
	rrelease();
defer:
	releasesleep(&raid.lock);
	return ret;
}

// return values:
// -1 disk not part of raid
// -2 disk already faulty
//  0 raid recoverable
//  1 raid failed or none
int raid_disk_fail(uint dev) {
	int ret = 0;
	acquiresleep(&raid.lock);

	uint diskn = dev_to_disk(dev);
	if (diskn == MAX_RAID_DISKS)
		RETURN(-1);
	if (raid.disk_healty[diskn] == 0)
		RETURN(-2);

	// label disk as not healty
	raid.disk_healty[diskn] = 0;

	if (raid.state == NONE || raid.state == FAILED)
		RETURN(1);

	switch (raid.type) {
	case RAID0:
		goto failed;
	case RAID1:
		for (uint i = 0; i < raid.disk_num; i++)
			if (raid.disk_healty[i] == 1)
				goto recoverable;
		goto failed;
	case RAID0_1: {
		uint strife = raid.disk_num / 2;
		uint mirror = (diskn < strife)? diskn + strife: diskn - strife;
		if (raid.disk_healty[mirror] == 0)
			goto failed;
		goto recoverable;
		}
	case RAID4:
	case RAID5:
		for (uint i = 0; i < raid.disk_num; i++)
			if (i != diskn && raid.disk_healty[i] == 0)
				goto failed;
		goto recoverable;
	default:
		panic("raid_disk_fail switch(raid.type)");
	}
	panic("raid_disk_fail unreachable");

failed:
	raid.state = FAILED;
	rclear(); // clear raid cache
	RETURN(1);
recoverable:
	raid.state = RECOVERABLE;
	RETURN(0);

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
	if (raid.disk_num >= diskn)
		// if disk is not part of raid it is healed
		goto healed;

	if (raid.state == RECOVERABLE) {
		switch (raid.type) {
		case RAID0:
			panic("RAID0 cant be RECOVERABLE if any failed");
			break;
		case RAID1:
			// recover disk
			for (uint blk = 0; blk < BLOCKS_PER_DISK - 1; blk++) {
				uint d = raid1_disk_selector();
				block_desc request = BLOCK_DESC(d, blk, temp, 0);
				virtio_multi_disk_rw(&request, 1, RD);

				request = BLOCK_DESC(diskn, blk, temp, 0);
				virtio_multi_disk_rw(&request, 1, WR);
				rrelease();
			}
			// check if state changes to HEALTY or stays RECOVERABLE
			for (uint i = 0; i < raid.disk_num; i++)
				if (i != diskn && raid.disk_healty[i] == 0)
					break;
			raid.state = HEALTY;
			break;
		case RAID0_1: {
			// find mirror disk
			uint strife = raid.disk_num / 2;
			uint d = (diskn < strife)? diskn + strife: diskn - strife;
			block_desc request;
			// copy from mirror
			for (uint blk = 0; blk < BLOCKS_PER_DISK - 1; blk++) {
				request = BLOCK_DESC(d, blk, temp, 0);
				virtio_multi_disk_rw(&request, 1, RD);

				request = BLOCK_DESC(diskn, blk, temp, 0);
				virtio_multi_disk_rw(&request, 1, WR);
				rrelease();
			}
			// check if state changes to HEALTY or stays RECOVERABLE
			for (uint i = 0; i < raid.disk_num; i++)
				if (i != diskn && raid.disk_healty[i] == 0)
					break;
			raid.state = HEALTY;
			break; }
		case RAID4:
		case RAID5:
			for (uint blk = 0; blk < BLOCKS_PER_DISK - 1; blk++)
				recover_block(diskn, blk, temp);
			raid.state = HEALTY;
			break;
		default:
			panic("raid_disk_repaired switch(raid.type)");
		}
		// write metadata
	}
healed:
	// mora na kraju zbog raid1_disk_selector-a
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
	raid.state = NONE;
	rclear(); // clear raid cache
	releasesleep(&raid.lock);
}

block_desc raid0_data_desc(uint blockno) {
	uint disk = blockno % raid.disk_num;
	uint disk_blockno = blockno / raid.disk_num;

	uchar *data;
	uint found = rget(DATA_DEV, blockno, &data);
	return BLOCK_DESC(disk, disk_blockno, data, found);
}

uint raid1_disk_selector() {
	static uint disk = 0;
	do {
		disk = (disk + 1) % raid.disk_num;
	} while (raid.disk_healty[disk] == 0);
	return disk;
}

block_desc raid1_data_desc(uint blockno) {
	uint disk = raid1_disk_selector();
	uchar *data;
	uint found = rget(DATA_DEV, blockno, &data);
	return BLOCK_DESC(disk, blockno, data, found);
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
		request[request_len++] = BLOCK_DESC(i, blockno, transfer_buff[i], 0);
	}
	virtio_multi_disk_rw(request, request_len, RD);
	for (uint j = 0; j < BSIZE; j++) {
		buff[j] = 0;
		for (uint i = 0; i < raid.disk_num; i++) {
			if (i == failed_disk)
				continue;
			buff[j] ^= transfer_buff[i][j];
		}
	}
}
