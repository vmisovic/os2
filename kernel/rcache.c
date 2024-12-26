#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "spinlock.h"
#include "proc.h"
#include "sleeplock.h"
#include "fs.h"
#include "buf.h"

// raid rcache
#define RCACHE_SIZE 4

static struct buf rcache[RCACHE_SIZE];
static struct buf *head = 0, *tail = 0;

void rinit(void) {
	for (int i = 0; i < RCACHE_SIZE; i++) {
		rcache[i].dev = 0;
		rcache[i].blockno = 0;
		rcache[i].refcnt = 0;
		rcache[i].prev = 0;
		rcache[i].next = 0;
		rcache[i].valid = 0;
	}
	head = tail = 0;
}

void rclear(void) {
	for (int i = 0; i < RCACHE_SIZE; i++) {
		rcache[i].refcnt = 0;
		rcache[i].valid = 0;
	}
	head = tail = 0;
}

static void move_to_head(struct buf *entry) {
	if (entry == head) return;

	// Remove entry from its current position
	if (entry->prev) entry->prev->next = entry->next;
	if (entry->next) entry->next->prev = entry->prev;
	if (entry == tail) tail = entry->prev;

	// Insert at the head
	entry->next = head;
	entry->prev = 0;
	if (head) head->prev = entry;
	head = entry;
	if (!tail) tail = entry;
}

static struct buf *evict_lru(void) {
	if (!tail) return 0;  // No entries to evict

	struct buf *evicted = tail;
	if (tail->prev) tail->prev->next = 0;
	tail = tail->prev;

	evicted->refcnt = 0;
	evicted->valid = 0;
	return evicted;
}

int rget(uint dev, uint blockno, uchar **pdata) {
	// Search for the block in the rcache
	for (int i = 0; i < RCACHE_SIZE; i++) {
		if (rcache[i].dev == dev && rcache[i].blockno == blockno && rcache[i].valid) {
			rcache[i].refcnt++;
			move_to_head(&rcache[i]);
			*pdata = rcache[i].data;
			return 1;
		}
	}

	// Not found, allocate a new buffer
	struct buf *entry = 0;
	for (int i = 0; i < RCACHE_SIZE; i++) {
		if (rcache[i].refcnt == 0 && !rcache[i].valid) {
			entry = &rcache[i];
			break;
		}
	}
	if (!entry) entry = evict_lru();

	if (!entry) {
		panic("rrcache no space");
		return -1;
	}

	entry->dev = dev;
	entry->blockno = blockno;
	entry->refcnt = 1;
	entry->valid = 1;

	move_to_head(entry);
	*pdata = entry->data;
	return 0;
}

void rrelease(void) {
	for (int i = 0; i < RCACHE_SIZE; i++) {
		if (rcache[i].refcnt > 0) {
			rcache[i].refcnt--;
			if (rcache[i].refcnt == 0) {
				// If refcnt reaches 0, it can still remain in rcache for reuse
				move_to_head(&rcache[i]);
			}
		}
	}
}

