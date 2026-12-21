/*
 * darwin_nvram, the 32 MiB partition after darwin_var (included by annibale_ufs.c). It keeps what
 * an iPhone keeps in its NOR flash beside the file systems:
 *
 *   +0        the NVRAM banks, nvram-bank-count of nvram-bank-size bytes (/chosen); the loader
 *             reads them at boot (xnuloader/loader_04_fault_payload_nvram.inc), AnnibaleNVRAM
 *             (iokit/Kernel/AnnibaleNVRAM.cpp) writes them back through annibale_nvram_io()
 *   +16 MiB   the panic log, at most 16 MiB (struct var_klog_head, then the text; written by
 *             osfmk/arm64/loader_return.c, read back through kern.annibale.panic_log)
 *
 * Without darwin_nvram, NVRAM lasts one run and panic logs are not persisted across reboots.
 * Block 0 of darwin_var is probed once at startup to confirm it holds an APFS container
 * ("NXSB" at byte 32).
 */

#define NVRAM_BANKS_MAX      (16ULL << 20)  /* the banks stay below the panic log */
#define NVRAM_KLOG_AT        (16ULL << 20)
#define NVRAM_KLOG_MAX       (16ULL << 20)
#define VAR_KLOG_MAGIC       0x474f4c4bU    /* 'KLOG' */
#define VAR_KLOG_ARCHIVED    0x474f4c44U    /* 'DLOG' */
#define VAR_KLOG_VERSION     1U

/* as in loader_return.c */
struct var_klog_head {
	uint32_t magic;
	uint32_t version;
	uint64_t payload_bytes;
	uint64_t timestamp;
	uint32_t boot_counter;
	uint32_t payload_crc;
	uint32_t head_crc;
	uint32_t flags;
	uint8_t  reserved[24];
};
_Static_assert(sizeof(struct var_klog_head) == 64, "struct klog_head");

static bool var_probed;             /* block 0 of darwin_var has been read */
static bool var_apfs;               /* and it is an APFS container's */

static void
var_probe(void)
{
	uint8_t *blk;

	if (var_probed || !ufs_ready || ufs_darwin_var_part < 0 || (blk = kalloc_data(4096, Z_WAITOK)) == NULL) {
		return;
	}
	if (ufs_read((uint32_t)ufs_darwin_var_part, 0, blk, 4096) == 0) {
		var_apfs = memcmp(blk + 32, "NXSB", 4) == 0;
		var_probed = true;
		printf("ufs: darwin_var is %s; %s\n",
		    var_apfs ? "an APFS container" : "not an APFS container (run tools/apfs/annfs-to-apfs.py)",
		    ufs_darwin_nvram_part >= 0 ? "darwin_nvram keeps NVRAM and the panic log" :
		    "no darwin_nvram: NVRAM and panic logs are not kept");
	}
	kfree_data(blk, 4096);
}

/* Where the panic log is: its partition and its offset there; false without darwin_nvram. */
static bool
klog_place(uint32_t *part, uint64_t *at)
{
	if (!ufs_ready || ufs_darwin_nvram_part < 0) {
		return false;
	}
	*part = (uint32_t)ufs_darwin_nvram_part;
	*at = NVRAM_KLOG_AT;
	return true;
}

/* loader_return.c: a panic log (struct var_klog_head and the text, whole blocks); polled with interrupts off. */
int annibale_klog_write(const void *buf, uint64_t len);

int
annibale_klog_write(const void *buf, uint64_t len)
{
	uint32_t part;
	uint64_t at;

	if (!klog_place(&part, &at)) {
		return ENXIO;
	}
	if (len > NVRAM_KLOG_MAX) {
		return EFBIG;
	}
	return ufs_part_io(part, true, at, (void *)(uintptr_t)buf, len);
}

/* ---- the NVRAM banks, for AnnibaleNVRAM ---- */

/* The bytes darwin_nvram has for banks; 0 without the partition. */
uint64_t annibale_nvram_bytes(void);
/* Bytes [offset, offset + len) of the banks; writes in whole blocks. */
int annibale_nvram_io(bool write, uint64_t offset, void *buf, uint64_t len);
/* What was written is on the flash (SYNCHRONIZE CACHE); the loader's writes are already. */
int annibale_nvram_flush(void);

uint64_t
annibale_nvram_bytes(void)
{
	if (!ufs_ready || ufs_darwin_nvram_part < 0) {
		return 0;
	}
	return MIN(ufs_part_bytes((uint32_t)ufs_darwin_nvram_part), NVRAM_BANKS_MAX);
}

int
annibale_nvram_io(bool write, uint64_t offset, void *buf, uint64_t len)
{
	uint64_t room = annibale_nvram_bytes();

	if (room == 0) {
		return ENXIO;
	}
	if (len == 0 || offset > room || len > room - offset) {
		return EINVAL;
	}
	return ufs_part_io((uint32_t)ufs_darwin_nvram_part, write, offset, buf, len);
}

int
annibale_nvram_flush(void)
{
	uint8_t lun;

	if (annibale_nvram_bytes() == 0) {
		return ENXIO;
	}
	lun = ufs_lun[ufs_darwin_nvram_part];
	return ufs_native_on && lun != 0xff ? ufshc_sync_cache(lun) : 0;
}

/* ---- the panic log of the run before, for init to keep in /private/var/db/panic.log ---- */

/*
 * kern.annibale.panic_log: reading gives the text of a panic log not yet kept in darwin_nvram;
 * writing anything marks it kept.
 */
static int
sysctl_var_panic_log SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	struct var_klog_head kh;
	uint32_t part;
	uint64_t at, span;
	uint8_t *buf;
	int error;

	if (!klog_place(&part, &at)) {
		return SYSCTL_OUT(req, NULL, 0);
	}
	buf = kalloc_data(4096, Z_WAITOK);
	if (buf == NULL) {
		return ENOMEM;
	}
	error = ufs_read(part, at, buf, 4096);
	memcpy(&kh, buf, sizeof(kh));
	if (error != 0 || kh.magic != VAR_KLOG_MAGIC || kh.version != VAR_KLOG_VERSION ||
	    kh.head_crc != crc32(0, &kh, offsetof(struct var_klog_head, head_crc)) ||
	    kh.payload_bytes == 0 || kh.payload_bytes > NVRAM_KLOG_MAX - sizeof(kh)) {
		kfree_data(buf, 4096);
		return error != 0 ? error : SYSCTL_OUT(req, NULL, 0);
	}
	if (req->newptr != USER_ADDR_NULL) {
		kh.magic = VAR_KLOG_ARCHIVED;
		kh.head_crc = crc32(0, &kh, offsetof(struct var_klog_head, head_crc));
		memcpy(buf, &kh, sizeof(kh));
		error = ufs_write(part, at, buf, 4096);
		kfree_data(buf, 4096);
		return error;
	}
	kfree_data(buf, 4096);
	if (req->oldptr == USER_ADDR_NULL) {
		return SYSCTL_OUT(req, NULL, (size_t)kh.payload_bytes);
	}
	span = (sizeof(kh) + kh.payload_bytes + 4095) & ~4095ULL;
	buf = kalloc_data((vm_size_t)span, Z_WAITOK);
	if (buf == NULL) {
		return ENOMEM;
	}
	error = ufs_read(part, at, buf, span);
	if (error == 0 && crc32(0, buf + sizeof(kh), (size_t)kh.payload_bytes) != kh.payload_crc) {
		error = EIO;
	}
	if (error == 0) {
		error = SYSCTL_OUT(req, buf + sizeof(kh), (size_t)kh.payload_bytes);
	}
	kfree_data(buf, (vm_size_t)span);
	return error;
}

SYSCTL_DECL(_kern_annibale);
SYSCTL_PROC(_kern_annibale, OID_AUTO, panic_log, CTLTYPE_OPAQUE | CTLFLAG_RW | CTLFLAG_LOCKED,
    0, 0, sysctl_var_panic_log, "", "the panic log of the run before (darwin_nvram); write: kept");

/* ---- persistent diagnostic snapshots for Android-side export ---- */
/*
 * darwin_nvram (32 MiB) layout after this change:
 *   0..16 MiB      NVRAM banks (unchanged)
 *   16..~16.25 MiB panic log (LOADER_PANIC_BUF_SIZE is 256 KiB; NVRAM_KLOG_MAX stays above it)
 *   23 MiB         diagnostic index (one 4 KiB block)
 *   24..28 MiB     diagnostic slot 0 (4 KiB header + payload, padded to blocks)
 *   28..32 MiB     diagnostic slot 1
 *
 * annibale-logd writes a text bundle through kern.annibale.diag_log; the kernel alternates
 * between the two slots and updates the index only after the payload and slot header are on
 * flash, so a failed write leaves the other slot readable. Android's export script reads the
 * index and pulls the newest/previous bundles plus the panic log without needing iOS running.
 */
#define NVRAM_DIAG_INDEX_AT      (23ULL << 20)
#define NVRAM_DIAG_SLOT0_AT      (24ULL << 20)
#define NVRAM_DIAG_SLOT_SIZE     (4ULL << 20)
#define NVRAM_DIAG_SLOTS         2
#define NVRAM_DIAG_BLOCK_SIZE    4096ULL
#define NVRAM_DIAG_MAX_PAYLOAD   (NVRAM_DIAG_SLOT_SIZE - NVRAM_DIAG_BLOCK_SIZE)
#define NVRAM_DIAG_MAGIC         0x31474944U /* "DIG1" */
#define NVRAM_DIAG_INDEX_MAGIC   0x58444944U /* "DIDX" */
#define NVRAM_DIAG_VERSION       2U

struct nvram_diag_head {
	uint32_t magic;
	uint32_t version;
	uint32_t payload_bytes;
	uint32_t payload_crc;
	uint64_t seq;
	uint64_t saved_sec;
	uint64_t uptime_ns;
	uint32_t flags;
	uint32_t boot_id;       /* bundle boot_count: same boot overwrites its slot in place */
	uint32_t head_crc;
	uint8_t  reserved[12];
};
_Static_assert(sizeof(struct nvram_diag_head) == 64, "struct nvram_diag_head");

struct nvram_diag_index {
	uint32_t magic;
	uint32_t version;
	uint32_t latest_slot;
	uint32_t reserved0;
	uint64_t seq;
	uint64_t payload_bytes;
	uint32_t payload_crc;
	uint32_t head_crc;
	uint8_t  reserved[24];
};
_Static_assert(sizeof(struct nvram_diag_index) == 64, "struct nvram_diag_index");

static uint64_t
nvram_diag_slot_at(unsigned slot)
{
	return NVRAM_DIAG_SLOT0_AT + (uint64_t)slot * NVRAM_DIAG_SLOT_SIZE;
}

static int
nvram_diag_head_valid(const struct nvram_diag_head *h)
{
	return h->magic == NVRAM_DIAG_MAGIC && h->version == NVRAM_DIAG_VERSION &&
	    h->payload_bytes > 0 && h->payload_bytes <= NVRAM_DIAG_MAX_PAYLOAD &&
	    h->head_crc == crc32(0, h, offsetof(struct nvram_diag_head, head_crc));
}

static int
nvram_diag_read_head(uint32_t part, unsigned slot, struct nvram_diag_head *h)
{
	uint8_t *blk = kalloc_data((vm_size_t)NVRAM_DIAG_BLOCK_SIZE, Z_WAITOK);
	int error;

	if (blk == NULL) {
		return ENOMEM;
	}
	error = ufs_read(part, nvram_diag_slot_at(slot), blk, NVRAM_DIAG_BLOCK_SIZE);
	if (error == 0) {
		memcpy(h, blk, sizeof(*h));
	}
	kfree_data(blk, (vm_size_t)NVRAM_DIAG_BLOCK_SIZE);
	if (error != 0) {
		return error;
	}
	return nvram_diag_head_valid(h) ? 0 : ENOENT;
}

static int
nvram_diag_read_index(uint32_t part, struct nvram_diag_index *idx)
{
	uint8_t *blk = kalloc_data((vm_size_t)NVRAM_DIAG_BLOCK_SIZE, Z_WAITOK);
	int error;

	if (blk == NULL) {
		return ENOMEM;
	}
	error = ufs_read(part, NVRAM_DIAG_INDEX_AT, blk, NVRAM_DIAG_BLOCK_SIZE);
	if (error == 0) {
		memcpy(idx, blk, sizeof(*idx));
	}
	kfree_data(blk, (vm_size_t)NVRAM_DIAG_BLOCK_SIZE);
	if (error != 0) {
		return error;
	}
	if (idx->magic != NVRAM_DIAG_INDEX_MAGIC || idx->version != NVRAM_DIAG_VERSION ||
	    idx->latest_slot >= NVRAM_DIAG_SLOTS ||
	    idx->head_crc != crc32(0, idx, offsetof(struct nvram_diag_index, head_crc))) {
		return ENOENT;
	}
	return 0;
}

/*
 * The bundle's boot_count (first line group of annibale_logd's text snapshot). Keeping the
 * current boot's snapshots in one slot preserves the previous boot's final snapshot in the
 * other slot for Android export instead of rotating it away after 120 seconds.
 */
static uint32_t
nvram_diag_boot_id(const uint8_t *buf, size_t len)
{
	static const char key[] = "boot_count: ";
	size_t scan = len < 512 ? len : 512;

	if (scan < sizeof(key) - 1) {
		return 0;
	}
	for (size_t i = 0; i + sizeof(key) - 1 <= scan; i++) {
		if (memcmp(buf + i, key, sizeof(key) - 1) == 0) {
			uint32_t v = 0;
			size_t j = i + sizeof(key) - 1;
			while (j < scan && buf[j] >= '0' && buf[j] <= '9') {
				v = v * 10u + (uint32_t)(buf[j] - '0');
				j++;
			}
			return v;
		}
	}
	return 0;
}

/*
 * kern.annibale.diag_log: read returns the latest persisted bundle; write replaces the older
 * of the two slots with the supplied text bundle. A write is committed only after both the
 * payload and the slot header are written; the index page is updated last.
 */
static int
sysctl_var_diag_log SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	struct nvram_diag_head h;
	struct nvram_diag_index idx;
	uint32_t part;
	unsigned slot, target;
	uint64_t seq;
	bool have_latest = false;
	uint8_t *blk = NULL, *buf = NULL;
	vm_size_t span;
	size_t len;
	int error;

	if (!klog_place(&part, &seq)) {
		return ENXIO;
	}
	if (ufs_part_bytes(part) < NVRAM_DIAG_SLOT0_AT +
	    (uint64_t)NVRAM_DIAG_SLOTS * NVRAM_DIAG_SLOT_SIZE) {
		return ENOSPC;
	}

	if (req->newptr == USER_ADDR_NULL) {
		uint32_t bytes;
		uint64_t maxseq = 0;

		if (nvram_diag_read_index(part, &idx) == 0) {
			slot = idx.latest_slot;
			if (nvram_diag_read_head(part, slot, &h) == 0) {
				have_latest = true;
			}
		}
		if (!have_latest) {
			for (slot = 0; slot < NVRAM_DIAG_SLOTS; slot++) {
				if (nvram_diag_read_head(part, slot, &h) == 0 &&
				    (!have_latest || h.seq > maxseq)) {
					have_latest = true;
					maxseq = h.seq;
				}
			}
			if (have_latest) {
				/* the loop left `slot` at NVRAM_DIAG_SLOTS; find the winner again */
				for (slot = 0; slot < NVRAM_DIAG_SLOTS; slot++) {
					struct nvram_diag_head t;
					if (nvram_diag_read_head(part, slot, &t) == 0 && t.seq == maxseq) {
						memcpy(&h, &t, sizeof(h));
						break;
					}
				}
			}
		}
		if (!have_latest) {
			return SYSCTL_OUT(req, NULL, 0);
		}
		bytes = h.payload_bytes;
		if (req->oldptr == USER_ADDR_NULL) {
			return SYSCTL_OUT(req, NULL, bytes);
		}
		span = (bytes + NVRAM_DIAG_BLOCK_SIZE - 1) & ~(NVRAM_DIAG_BLOCK_SIZE - 1);
		buf = kalloc_data(span, Z_WAITOK);
		if (buf == NULL) {
			return ENOMEM;
		}
		error = ufs_read(part, nvram_diag_slot_at(slot) + NVRAM_DIAG_BLOCK_SIZE, buf, span);
		if (error == 0 && crc32(0, buf, bytes) != h.payload_crc) {
			error = EIO;
		}
		if (error == 0) {
			error = SYSCTL_OUT(req, buf, bytes);
		}
		kfree_data(buf, span);
		return error;
	}

	if (req->newlen == 0 || req->newlen > NVRAM_DIAG_MAX_PAYLOAD) {
		return EINVAL;
	}
	len = req->newlen;
	span = (len + NVRAM_DIAG_BLOCK_SIZE - 1) & ~(NVRAM_DIAG_BLOCK_SIZE - 1);
	buf = kalloc_data(span, Z_WAITOK);
	if (buf == NULL) {
		return ENOMEM;
	}
	error = SYSCTL_IN(req, buf, len);
	if (error != 0) {
		kfree_data(buf, span);
		return error;
	}
	bzero(buf + len, span - len);

	memset(&h, 0, sizeof(h));
	memset(&idx, 0, sizeof(idx));
	seq = 0;
	uint32_t new_boot = nvram_diag_boot_id(buf, len);
	bool same_boot = false;
	struct nvram_diag_head prev_h;
	memset(&prev_h, 0, sizeof(prev_h));
	if (nvram_diag_read_index(part, &idx) == 0) {
		seq = idx.seq;
		target = idx.latest_slot;
		if (nvram_diag_read_head(part, target, &prev_h) == 0 &&
		    new_boot != 0 && prev_h.boot_id == new_boot) {
			same_boot = true;
		} else {
			target ^= 1U;
		}
	} else {
		/* No valid index: prefer the matching boot slot, else rotate past the newest. */
		bool any = false;
		unsigned newest_slot = 0;
		uint64_t newest_seq = 0;
		for (slot = 0; slot < NVRAM_DIAG_SLOTS; slot++) {
			struct nvram_diag_head t;
			if (nvram_diag_read_head(part, slot, &t) == 0) {
				if (!any || t.seq >= newest_seq) {
					any = true;
					newest_seq = t.seq;
					newest_slot = slot;
				}
			}
		}
		if (any) {
			seq = newest_seq;
			if (new_boot != 0 && nvram_diag_read_head(part, newest_slot, &prev_h) == 0 &&
			    prev_h.boot_id == new_boot) {
				target = newest_slot;
				same_boot = true;
			} else {
				target = (newest_slot + 1U) % NVRAM_DIAG_SLOTS;
			}
		} else {
			target = 0;
		}
	}
	(void)same_boot;
	h.magic = NVRAM_DIAG_MAGIC;
	h.version = NVRAM_DIAG_VERSION;
	h.boot_id = new_boot;
	h.payload_bytes = (uint32_t)len;
	h.payload_crc = crc32(0, buf, (uint32_t)len);
	h.seq = seq + 1;
	{
		clock_sec_t secs = 0;
		clock_usec_t usecs = 0;
		uint64_t uptime = 0, ns = 0;

		clock_get_calendar_microtime(&secs, &usecs);
		clock_get_uptime(&uptime);
		absolutetime_to_nanoseconds(uptime, &ns);
		h.saved_sec = (uint64_t)secs;
		h.uptime_ns = ns;
	}
	h.flags = 1U;   /* normal runtime snapshot */
	h.head_crc = crc32(0, &h, offsetof(struct nvram_diag_head, head_crc));

	{
		uint64_t slot_at = nvram_diag_slot_at(target);
		uint64_t off;

		for (off = 0; off < span && error == 0; off += 256ULL * 1024) {
			uint64_t chunk = span - off;
			if (chunk > 256ULL * 1024) {
				chunk = 256ULL * 1024;
			}
			error = ufs_write(part, slot_at + NVRAM_DIAG_BLOCK_SIZE + off, buf + off, chunk);
		}
	}
	if (error == 0) {
		blk = kalloc_data((vm_size_t)NVRAM_DIAG_BLOCK_SIZE, Z_WAITOK);
		if (blk == NULL) {
			error = ENOMEM;
		} else {
			bzero(blk, (size_t)NVRAM_DIAG_BLOCK_SIZE);
			memcpy(blk, &h, sizeof(h));
			error = ufs_write(part, nvram_diag_slot_at(target), blk, NVRAM_DIAG_BLOCK_SIZE);
		}
	}
	if (error == 0) {
		idx.magic = NVRAM_DIAG_INDEX_MAGIC;
		idx.version = NVRAM_DIAG_VERSION;
		idx.latest_slot = target;
		idx.seq = h.seq;
		idx.payload_bytes = h.payload_bytes;
		idx.payload_crc = h.payload_crc;
		idx.head_crc = crc32(0, &idx, offsetof(struct nvram_diag_index, head_crc));
		bzero(blk, (size_t)NVRAM_DIAG_BLOCK_SIZE);
		memcpy(blk, &idx, sizeof(idx));
		error = ufs_write(part, NVRAM_DIAG_INDEX_AT, blk, NVRAM_DIAG_BLOCK_SIZE);
	}
	if (blk != NULL) {
		kfree_data(blk, (vm_size_t)NVRAM_DIAG_BLOCK_SIZE);
	}
	kfree_data(buf, span);
	return error;
}

SYSCTL_PROC(_kern_annibale, OID_AUTO, diag_log, CTLTYPE_OPAQUE | CTLFLAG_RW | CTLFLAG_LOCKED,
    0, 0, sysctl_var_diag_log, "", "persistent diagnostic snapshot in darwin_nvram (2 rotated slots)");
