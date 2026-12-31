#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <kernel/ata.h>
#include <kernel/console.h>
#include <kernel/kerfs.h>
#include <kernel/block.h>

#define KERFS_TYPE_FREE 0
#define KERFS_TYPE_FILE 1
#define KERFS_TYPE_DIR  2

#define KERFS_FAT_FREE 0u
#define KERFS_FAT_EOF  0xFFFFFFFFu
#define KERFS_FAT_META 0xFFFFFFFEu

#define KERFS_NAME_MAX 57

typedef struct {
    uint16_t type;
    uint16_t flags;
    uint32_t size;
    uint32_t first_block;
    uint32_t block_count;
    uint32_t parent;
    uint32_t reserved[3];
} __attribute__((packed)) kerfs_inode_t;

typedef struct {
    uint32_t inode;
    uint16_t name_len;
    char name[58];
} __attribute__((packed)) kerfs_dirent_t;

typedef struct {
    char magic[8];
    uint32_t block_size;
    uint32_t total_blocks;
    uint32_t inode_table_start;
    uint32_t inode_count;
    uint32_t fat_start;
    uint32_t fat_blocks;
    uint32_t data_start;
    uint32_t root_inode;
    uint32_t free_blocks;
} __attribute__((packed)) kerfs_super_t;

_Static_assert(sizeof(kerfs_inode_t) == 32, "kerfs inode size");
_Static_assert(sizeof(kerfs_dirent_t) == 64, "kerfs dirent size");

static uint32_t fs_start_lba;
static kerfs_super_t sb;

static uint8_t blkbuf[ATA_SECTOR_SIZE];
static uint8_t inodebuf[ATA_SECTOR_SIZE];
static uint8_t fatbuf[ATA_SECTOR_SIZE];

static uint32_t fat_cache_blk = 0xFFFFFFFFu;
static uint32_t alloc_hint;
static int fs_dev;
/* ---------------- базовые блоковые операции ---------------- */



static int read_block(uint32_t vol_block, void *buf)
{
    return block_read(fs_dev, fs_start_lba + vol_block, 1, buf);
}

static int write_block(uint32_t vol_block, const void *buf)
{
    return block_write(fs_dev, fs_start_lba + vol_block, 1, buf);
}

static int magic_ok(void)
{
    static const char m[8] = { 'K', 'e', 'r', 'F', 'S', '0', 0, 0 };
    return memcmp(sb.magic, m, 8) == 0;
}

/* ---------------- иноды ---------------- */

static int read_inode(uint32_t ino, kerfs_inode_t *out)
{
    if (!ino || ino >= sb.inode_count)
        return -1;

    uint32_t off = ino * sizeof(kerfs_inode_t);
    uint32_t blk = sb.inode_table_start + off / ATA_SECTOR_SIZE;
    uint32_t pos = off % ATA_SECTOR_SIZE;

    if (read_block(blk, inodebuf))
        return -1;

    memcpy(out, inodebuf + pos, sizeof(*out));
    return 0;
}

static int write_inode(uint32_t ino, const kerfs_inode_t *in)
{
    if (!ino || ino >= sb.inode_count)
        return -1;

    uint32_t off = ino * sizeof(kerfs_inode_t);
    uint32_t blk = sb.inode_table_start + off / ATA_SECTOR_SIZE;
    uint32_t pos = off % ATA_SECTOR_SIZE;

    if (read_block(blk, inodebuf))
        return -1;

    memcpy(inodebuf + pos, in, sizeof(*in));

    return write_block(blk, inodebuf);
}

static int alloc_inode(uint32_t type, uint32_t parent, uint32_t *out)
{
    for (uint32_t i = 1; i < sb.inode_count; i++) {
        uint32_t off = i * sizeof(kerfs_inode_t);
        uint32_t blk = sb.inode_table_start + off / ATA_SECTOR_SIZE;
        uint32_t pos = off % ATA_SECTOR_SIZE;

        if (read_block(blk, inodebuf))
            return -1;

        kerfs_inode_t *in = (kerfs_inode_t *)(inodebuf + pos);

        if (in->type == KERFS_TYPE_FREE) {
            memset(in, 0, sizeof(*in));
            in->type = type;
            in->parent = parent;

            if (write_block(blk, inodebuf))
                return -1;

            *out = i;
            return 0;
        }
    }

    return -1;
}

static int free_inode(uint32_t ino)
{
    if (!ino || ino >= sb.inode_count || ino == sb.root_inode)
        return -1;

    uint32_t off = ino * sizeof(kerfs_inode_t);
    uint32_t blk = sb.inode_table_start + off / ATA_SECTOR_SIZE;
    uint32_t pos = off % ATA_SECTOR_SIZE;

    if (read_block(blk, inodebuf))
        return -1;

    memset(inodebuf + pos, 0, sizeof(kerfs_inode_t));

    return write_block(blk, inodebuf);
}

/* ---------------- FAT ---------------- */

static int fat_get(uint32_t block, uint32_t *val)
{
    if (block >= sb.total_blocks)
        return -1;

    uint32_t off = block * 4;
    uint32_t fb = sb.fat_start + off / ATA_SECTOR_SIZE;
    uint32_t pos = off % ATA_SECTOR_SIZE;

    if (fat_cache_blk != fb) {
        if (read_block(fb, fatbuf))
            return -1;

        fat_cache_blk = fb;
    }

    memcpy(val, fatbuf + pos, 4);
    return 0;
}

static int fat_set(uint32_t block, uint32_t val)
{
    if (block >= sb.total_blocks)
        return -1;

    uint32_t off = block * 4;
    uint32_t fb = sb.fat_start + off / ATA_SECTOR_SIZE;
    uint32_t pos = off % ATA_SECTOR_SIZE;

    if (fat_cache_blk != fb) {
        if (read_block(fb, fatbuf))
            return -1;

        fat_cache_blk = fb;
    }

    memcpy(fatbuf + pos, &val, 4);

    return write_block(fb, fatbuf);
}

static int fat_next(uint32_t block, uint32_t *next)
{
    if (block < sb.data_start || block >= sb.total_blocks)
        return -1;

    return fat_get(block, next);
}

static int alloc_block(uint32_t *out)
{
    uint32_t start = alloc_hint;

    if (start < sb.data_start || start >= sb.total_blocks)
        start = sb.data_start;

    for (uint32_t i = start; i < sb.total_blocks; i++) {
        uint32_t v;

        if (fat_get(i, &v))
            return -1;

        if (v == KERFS_FAT_FREE) {
            if (fat_set(i, KERFS_FAT_EOF))
                return -1;

            alloc_hint = i + 1;

            if (sb.free_blocks > 0)
                sb.free_blocks--;

            *out = i;
            return 0;
        }
    }

    for (uint32_t i = sb.data_start; i < start; i++) {
        uint32_t v;

        if (fat_get(i, &v))
            return -1;

        if (v == KERFS_FAT_FREE) {
            if (fat_set(i, KERFS_FAT_EOF))
                return -1;

            alloc_hint = i + 1;

            if (sb.free_blocks > 0)
                sb.free_blocks--;

            *out = i;
            return 0;
        }
    }

    return -1;
}

static int free_chain(uint32_t start)
{
    if (!start || start == KERFS_FAT_EOF)
        return 0;

    uint32_t b = start;
    uint32_t freed = 0;

    while (b && b != KERFS_FAT_EOF) {
        if (b < sb.data_start || b >= sb.total_blocks)
            return -1;

        uint32_t next;

        if (fat_get(b, &next))
            return -1;

        if (fat_set(b, KERFS_FAT_FREE))
            return -1;

        freed++;

        if (freed > sb.total_blocks)
            return -1;

        if (next == KERFS_FAT_FREE)
            break;

        b = next;
    }

    sb.free_blocks += freed;

    if (start >= sb.data_start && start < sb.total_blocks)
        alloc_hint = start;

    return 0;
}

static int write_super(void)
{
    if (read_block(0, blkbuf))
        return -1;

    kerfs_super_t *s = (kerfs_super_t *)blkbuf;

    s->free_blocks = sb.free_blocks;

    return write_block(0, blkbuf);
}

/* ---------------- директории ---------------- */

static int dir_find(uint32_t dir_ino,
                    const char *name,
                    uint32_t nlen,
                    uint32_t *child_out,
                    uint32_t *block_out,
                    uint32_t *off_out)
{
    kerfs_inode_t inode;

    if (read_inode(dir_ino, &inode))
        return -1;

    if (inode.type != KERFS_TYPE_DIR)
        return -1;

    uint32_t block = inode.first_block;
    uint32_t remaining = inode.size;

    while (block && block != KERFS_FAT_EOF &&
           remaining >= sizeof(kerfs_dirent_t)) {
        if (read_block(block, blkbuf))
            return -1;

        uint32_t chunk = remaining > ATA_SECTOR_SIZE
            ? ATA_SECTOR_SIZE
            : remaining;

        uint32_t entries = chunk / sizeof(kerfs_dirent_t);

        for (uint32_t i = 0; i < entries; i++) {
            kerfs_dirent_t *d =
                (kerfs_dirent_t *)(blkbuf + i * sizeof(kerfs_dirent_t));

            if (!d->inode)
                continue;

            if (d->name_len == nlen &&
                memcmp(d->name, name, nlen) == 0) {
                if (child_out)
                    *child_out = d->inode;

                if (block_out)
                    *block_out = block;

                if (off_out)
                    *off_out = i * sizeof(kerfs_dirent_t);

                return 0;
            }
        }

        remaining -= chunk;

        if (remaining == 0)
            break;

        uint32_t next;

        if (fat_next(block, &next))
            return -1;

        block = next;
    }

    return -1;
}

static int dir_add(uint32_t dir_ino,
                   const char *name,
                   uint32_t nlen,
                   uint32_t child)
{
    if (nlen == 0 || nlen > KERFS_NAME_MAX)
        return -1;

    kerfs_inode_t inode;

    if (read_inode(dir_ino, &inode))
        return -1;

    if (inode.type != KERFS_TYPE_DIR)
        return -1;

    uint32_t block = inode.first_block;
    uint32_t remaining = inode.size;
    uint32_t last_block = 0;

    /* Ищем свободный слот (удалённая запись имеет inode == 0) */
    while (block && block != KERFS_FAT_EOF &&
           remaining >= sizeof(kerfs_dirent_t)) {
        last_block = block;

        if (read_block(block, blkbuf))
            return -1;

        uint32_t chunk = remaining > ATA_SECTOR_SIZE
            ? ATA_SECTOR_SIZE
            : remaining;

        uint32_t entries = chunk / sizeof(kerfs_dirent_t);

        for (uint32_t i = 0; i < entries; i++) {
            kerfs_dirent_t *d =
                (kerfs_dirent_t *)(blkbuf + i * sizeof(kerfs_dirent_t));

            if (d->inode == 0) {
                memset(d, 0, sizeof(*d));
                d->inode = child;
                d->name_len = (uint16_t)nlen;
                memcpy(d->name, name, nlen);

                return write_block(block, blkbuf);
            }
        }

        remaining -= chunk;

        if (remaining == 0)
            break;

        uint32_t next;

        if (fat_next(block, &next))
            return -1;

        block = next;
    }

    /* Добавляем в конец директории */
    uint32_t off = inode.size & (ATA_SECTOR_SIZE - 1);
    uint32_t target_block = 0;
    int need_alloc = 0;

    if (inode.size == 0 || last_block == 0) {
        need_alloc = 1;
    } else if (off + sizeof(kerfs_dirent_t) <= ATA_SECTOR_SIZE) {
        target_block = last_block;
    } else {
        need_alloc = 1;
    }

    if (need_alloc) {
        uint32_t nb;

        if (alloc_block(&nb))
            return -1;

        if (last_block) {
            if (fat_set(last_block, nb)) {
                fat_set(nb, KERFS_FAT_FREE);
                return -1;
            }
        }

        if (inode.first_block == 0)
            inode.first_block = nb;

        inode.block_count++;
        target_block = nb;

        memset(blkbuf, 0, ATA_SECTOR_SIZE);
        off = 0;
    } else {
        if (read_block(target_block, blkbuf))
            return -1;
    }

    kerfs_dirent_t *d = (kerfs_dirent_t *)(blkbuf + off);

    memset(d, 0, sizeof(*d));
    d->inode = child;
    d->name_len = (uint16_t)nlen;
    memcpy(d->name, name, nlen);

    if (write_block(target_block, blkbuf))
        return -1;

    inode.size += sizeof(kerfs_dirent_t);

    return write_inode(dir_ino, &inode);
}

static int dir_remove(uint32_t block, uint32_t off)
{
    if (read_block(block, blkbuf))
        return -1;

    kerfs_dirent_t *d = (kerfs_dirent_t *)(blkbuf + off);

    memset(d, 0, sizeof(*d));

    return write_block(block, blkbuf);
}

static int dir_is_empty(uint32_t dir_ino)
{
    kerfs_inode_t inode;

    if (read_inode(dir_ino, &inode))
        return -1;

    if (inode.type != KERFS_TYPE_DIR)
        return -1;

    uint32_t block = inode.first_block;
    uint32_t remaining = inode.size;

    while (block && block != KERFS_FAT_EOF &&
           remaining >= sizeof(kerfs_dirent_t)) {
        if (read_block(block, blkbuf))
            return -1;

        uint32_t chunk = remaining > ATA_SECTOR_SIZE
            ? ATA_SECTOR_SIZE
            : remaining;

        uint32_t entries = chunk / sizeof(kerfs_dirent_t);

        for (uint32_t i = 0; i < entries; i++) {
            kerfs_dirent_t *d =
                (kerfs_dirent_t *)(blkbuf + i * sizeof(kerfs_dirent_t));

            if (!d->inode)
                continue;

            if (d->name_len == 1 && d->name[0] == '.')
                continue;

            if (d->name_len == 2 &&
                d->name[0] == '.' &&
                d->name[1] == '.')
                continue;

            return 0;
        }

        remaining -= chunk;

        if (remaining == 0)
            break;

        uint32_t next;

        if (fat_next(block, &next))
            return -1;

        block = next;
    }

    return 1;
}

static int dir_set_dotdot(uint32_t dir_ino, uint32_t parent)
{
    uint32_t child, block, off;

    if (dir_find(dir_ino, "..", 2, &child, &block, &off))
        return -1;

    if (read_block(block, blkbuf))
        return -1;

    kerfs_dirent_t *d = (kerfs_dirent_t *)(blkbuf + off);

    d->inode = parent;

    return write_block(block, blkbuf);
}

/* ---------------- пути ---------------- */

int kerfs_resolve(const char *path, uint32_t *inode_out)
{
    if (!path)
        return -1;

    uint32_t cur = sb.root_inode;
    const char *p = path;

    while (*p) {
        while (*p == '/')
            p++;

        if (!*p)
            break;

        const char *start = p;

        while (*p && *p != '/')
            p++;

        size_t len = (size_t)(p - start);

        if (len == 0)
            continue;

        if (len > KERFS_NAME_MAX)
            return -1;

        uint32_t next;

        if (dir_find(cur, start, (uint32_t)len, &next, 0, 0))
            return -1;

        cur = next;
    }

    *inode_out = cur;
    return 0;
}

static int path_parent(const char *path,
                       uint32_t *parent_out,
                       char *name,
                       uint32_t *name_len)
{
    char buf[256];

    uint32_t plen = (uint32_t)strlen(path);

    if (plen == 0 || plen >= sizeof(buf))
        return -1;

    memcpy(buf, path, plen + 1);

    while (plen > 1 && buf[plen - 1] == '/')
        plen--;

    buf[plen] = 0;

    if (plen == 1 && buf[0] == '/')
        return -1;

    uint32_t i = plen;

    while (i > 0 && buf[i - 1] != '/')
        i--;

    uint32_t nlen = plen - i;

    if (nlen == 0 || nlen > KERFS_NAME_MAX)
        return -1;

    memcpy(name, buf + i, nlen);
    name[nlen] = 0;
    *name_len = nlen;

    if (i == 0) {
        *parent_out = sb.root_inode;
        return 0;
    }

    if (i == 1 && buf[0] == '/') {
        *parent_out = sb.root_inode;
        return 0;
    }

    buf[i - 1] = 0;

    uint32_t parent;

    if (kerfs_resolve(buf, &parent))
        return -1;

    kerfs_inode_t inode;

    if (read_inode(parent, &inode))
        return -1;

    if (inode.type != KERFS_TYPE_DIR)
        return -1;

    *parent_out = parent;
    return 0;
}

/* ---------------- публичные операции записи ---------------- */

int kerfs_create_file(const char *path)
{
    char name[KERFS_NAME_MAX + 1];
    uint32_t nlen, parent;

    if (path_parent(path, &parent, name, &nlen))
        return -1;

    uint32_t existing;

    if (dir_find(parent, name, nlen, &existing, 0, 0) == 0) {
        kerfs_inode_t inode;

        if (read_inode(existing, &inode))
            return -1;

        return (inode.type == KERFS_TYPE_FILE) ? 0 : -1;
    }

    uint32_t ino;

    if (alloc_inode(KERFS_TYPE_FILE, parent, &ino))
        return -1;

    if (dir_add(parent, name, nlen, ino)) {
        free_inode(ino);
        return -1;
    }

    write_super();
    return 0;
}

int kerfs_mkdir(const char *path)
{
    char name[KERFS_NAME_MAX + 1];
    uint32_t nlen, parent;

    if (path_parent(path, &parent, name, &nlen))
        return -1;

    uint32_t existing;

    if (dir_find(parent, name, nlen, &existing, 0, 0) == 0)
        return -1;

    uint32_t ino;

    if (alloc_inode(KERFS_TYPE_DIR, parent, &ino))
        return -1;

    uint32_t blk;

    if (alloc_block(&blk)) {
        free_inode(ino);
        return -1;
    }

    memset(blkbuf, 0, ATA_SECTOR_SIZE);

    kerfs_dirent_t *d0 = (kerfs_dirent_t *)blkbuf;
    d0->inode = ino;
    d0->name_len = 1;
    d0->name[0] = '.';

    kerfs_dirent_t *d1 = (kerfs_dirent_t *)(blkbuf + sizeof(kerfs_dirent_t));
    d1->inode = parent;
    d1->name_len = 2;
    d1->name[0] = '.';
    d1->name[1] = '.';

    if (write_block(blk, blkbuf)) {
        free_chain(blk);
        free_inode(ino);
        return -1;
    }

    kerfs_inode_t inode;

    memset(&inode, 0, sizeof(inode));
    inode.type = KERFS_TYPE_DIR;
    inode.parent = parent;
    inode.first_block = blk;
    inode.block_count = 1;
    inode.size = 2 * sizeof(kerfs_dirent_t);

    if (write_inode(ino, &inode)) {
        free_chain(blk);
        free_inode(ino);
        return -1;
    }

    if (dir_add(parent, name, nlen, ino)) {
        free_chain(blk);
        free_inode(ino);
        return -1;
    }

    write_super();
    return 0;
}

int kerfs_unlink(const char *path)
{
    char name[KERFS_NAME_MAX + 1];
    uint32_t nlen, parent;

    if (path_parent(path, &parent, name, &nlen))
        return -1;

    uint32_t child, block, off;

    if (dir_find(parent, name, nlen, &child, &block, &off))
        return -1;

    kerfs_inode_t inode;

    if (read_inode(child, &inode))
        return -1;

    if (inode.type != KERFS_TYPE_FILE)
        return -1;

    if (dir_remove(block, off))
        return -1;

    if (inode.first_block)
        free_chain(inode.first_block);

    if (free_inode(child))
        return -1;

    write_super();
    return 0;
}

int kerfs_rmdir(const char *path)
{
    char name[KERFS_NAME_MAX + 1];
    uint32_t nlen, parent;

    if (path_parent(path, &parent, name, &nlen))
        return -1;

    uint32_t child, block, off;

    if (dir_find(parent, name, nlen, &child, &block, &off))
        return -1;

    if (child == sb.root_inode)
        return -1;

    kerfs_inode_t inode;

    if (read_inode(child, &inode))
        return -1;

    if (inode.type != KERFS_TYPE_DIR)
        return -1;

    int empty = dir_is_empty(child);

    if (empty < 0)
        return -1;

    if (!empty)
        return -1;

    if (dir_remove(block, off))
        return -1;

    if (inode.first_block)
        free_chain(inode.first_block);

    if (free_inode(child))
        return -1;

    write_super();
    return 0;
}

int kerfs_write_file(const char *path, const void *buf, uint32_t len)
{
    if (len > 0 && !buf)
        return -1;

    char name[KERFS_NAME_MAX + 1];
    uint32_t nlen, parent;

    if (path_parent(path, &parent, name, &nlen))
        return -1;

    uint32_t ino;

    if (dir_find(parent, name, nlen, &ino, 0, 0) == 0) {
        kerfs_inode_t tmp;

        if (read_inode(ino, &tmp))
            return -1;

        if (tmp.type != KERFS_TYPE_FILE)
            return -1;
    } else {
        if (alloc_inode(KERFS_TYPE_FILE, parent, &ino))
            return -1;

        if (dir_add(parent, name, nlen, ino)) {
            free_inode(ino);
            return -1;
        }
    }

    kerfs_inode_t inode;

    if (read_inode(ino, &inode))
        return -1;

    uint32_t old_first = inode.first_block;

    uint32_t first = 0;
    uint32_t prev = 0;
    uint32_t count = 0;
    uint32_t offset = 0;

    const uint8_t *src = (const uint8_t *)buf;

    while (offset < len) {
        uint32_t nb;

        if (alloc_block(&nb)) {
            if (first)
                free_chain(first);
            return -1;
        }

        if (!first)
            first = nb;

        if (prev) {
            if (fat_set(prev, nb)) {
                fat_set(nb, KERFS_FAT_FREE);
                free_chain(first);
                return -1;
            }
        }

        uint32_t chunk = len - offset;

        if (chunk > ATA_SECTOR_SIZE)
            chunk = ATA_SECTOR_SIZE;

        memset(blkbuf, 0, ATA_SECTOR_SIZE);
        memcpy(blkbuf, src + offset, chunk);

        if (write_block(nb, blkbuf)) {
            free_chain(first);
            return -1;
        }

        prev = nb;
        count++;
        offset += chunk;
    }

    if (old_first)
        free_chain(old_first);

    inode.type = KERFS_TYPE_FILE;
    inode.size = len;
    inode.first_block = first;
    inode.block_count = count;

    if (write_inode(ino, &inode))
        return -1;

    write_super();
    return 0;
}

int kerfs_rename(const char *from, const char *to)
{
    char sname[KERFS_NAME_MAX + 1];
    char tname[KERFS_NAME_MAX + 1];

    uint32_t slen, tlen;
    uint32_t sparent, tparent;

    if (path_parent(from, &sparent, sname, &slen))
        return -1;

    if (path_parent(to, &tparent, tname, &tlen))
        return -1;

    if (sparent == tparent &&
        slen == tlen &&
        memcmp(sname, tname, slen) == 0) {
        return 0;
    }

    uint32_t sino, sblock, soff;

    if (dir_find(sparent, sname, slen, &sino, &sblock, &soff))
        return -1;

    uint32_t tino;

    if (dir_find(tparent, tname, tlen, &tino, 0, 0) == 0)
        return -1;

    kerfs_inode_t sinode;

    if (read_inode(sino, &sinode))
        return -1;

    if (sparent == tparent) {
        if (read_block(sblock, blkbuf))
            return -1;

        kerfs_dirent_t *d = (kerfs_dirent_t *)(blkbuf + soff);

        d->name_len = (uint16_t)tlen;
        memset(d->name, 0, sizeof(d->name));
        memcpy(d->name, tname, tlen);

        return write_block(sblock, blkbuf);
    }

    if (sinode.type == KERFS_TYPE_DIR) {
        if (sino == tparent)
            return -1;

        uint32_t cur = tparent;

        for (uint32_t guard = 0; guard < sb.inode_count + 1; guard++) {
            if (cur == sino)
                return -1;

            if (cur == sb.root_inode)
                break;

            kerfs_inode_t ci;

            if (read_inode(cur, &ci))
                return -1;

            if (ci.parent == cur)
                break;

            cur = ci.parent;
        }
    }

    if (dir_add(tparent, tname, tlen, sino))
        return -1;

    if (dir_remove(sblock, soff))
        return -1;

    if (sinode.parent != tparent) {
        sinode.parent = tparent;

        if (write_inode(sino, &sinode))
            return -1;

        if (sinode.type == KERFS_TYPE_DIR) {
            if (dir_set_dotdot(sino, tparent))
                return -1;
        }
    }

    write_super();
    return 0;
}

int kerfs_sync(void)
{
    return write_super();
}

/* ---------------- чтение ---------------- */

int kerfs_read_file(const char *path, void *buf,
                    uint32_t max_len, uint32_t *out_len)
{
    uint32_t ino;

    if (kerfs_resolve(path, &ino))
        return -1;

    kerfs_inode_t inode;

    if (read_inode(ino, &inode))
        return -1;

    if (inode.type != KERFS_TYPE_FILE)
        return -1;

    if (inode.size > max_len)
        return -1;

    uint8_t *dst = (uint8_t *)buf;
    uint32_t block = inode.first_block;
    uint32_t remaining = inode.size;
    uint32_t written = 0;

    while (block && block != KERFS_FAT_EOF && remaining > 0) {
        if (read_block(block, blkbuf))
            return -1;

        uint32_t chunk = remaining > ATA_SECTOR_SIZE
            ? ATA_SECTOR_SIZE
            : remaining;

        memcpy(dst + written, blkbuf, chunk);

        written += chunk;
        remaining -= chunk;

        if (remaining == 0)
            break;

        uint32_t next;

        if (fat_next(block, &next))
            return -1;

        block = next;
    }

    if (out_len)
        *out_len = written;

    return 0;
}

_Static_assert(sizeof(fs_entry_t) == 80, "fs_entry_t size mismatch");

int kerfs_list(const char *path, fs_entry_t *out, uint32_t max)
{
    if (!out || max == 0)
        return -1;

    uint32_t ino;

    if (kerfs_resolve(path, &ino))
        return -1;

    kerfs_inode_t inode;

    if (read_inode(ino, &inode))
        return -1;

    if (inode.type != KERFS_TYPE_DIR)
        return -1;

    uint32_t count = 0;
    uint32_t block = inode.first_block;
    uint32_t remaining = inode.size;

    while (block && block != KERFS_FAT_EOF &&
           remaining >= sizeof(kerfs_dirent_t)) {
        if (read_block(block, blkbuf))
            return -1;

        uint32_t chunk = remaining > ATA_SECTOR_SIZE
            ? ATA_SECTOR_SIZE
            : remaining;

        uint32_t entries = chunk / sizeof(kerfs_dirent_t);

        for (uint32_t i = 0; i < entries; i++) {
            kerfs_dirent_t *d =
                (kerfs_dirent_t *)(blkbuf + i * sizeof(kerfs_dirent_t));

            if (!d->inode)
                continue;

            if (count >= max)
                return (int)count;

            fs_entry_t *e = &out[count];

            uint32_t n = d->name_len;

            if (n > KERFS_NAME_MAX)
                n = KERFS_NAME_MAX;
            if (n > FS_NAME_MAX - 1)
                n = FS_NAME_MAX - 1;

            memcpy(e->name, d->name, n);
            e->name[n] = 0;

            e->inode = d->inode;
            e->type = 0;
            e->size = 0;
            e->reserved = 0;

            kerfs_inode_t child;

            if (read_inode(d->inode, &child) == 0) {
                e->type = child.type;
                e->size = child.size;
            }

            count++;
        }

        remaining -= chunk;

        if (remaining == 0)
            break;

        uint32_t next;

        if (fat_next(block, &next))
            return -1;

        block = next;
    }

    return (int)count;
}

int kerfs_stat(const char *path, uint32_t *type, uint32_t *size)
{
    uint32_t ino;

    if (kerfs_resolve(path, &ino))
        return -1;

    kerfs_inode_t inode;

    if (read_inode(ino, &inode))
        return -1;

    if (inode.type == KERFS_TYPE_FREE)
        return -1;

    if (type)
        *type = inode.type;
    if (size)
        *size = inode.size;

    return 0;
}

int kerfs_ls(const char *path)
{
    uint32_t ino;

    if (kerfs_resolve(path, &ino))
        return -1;

    kerfs_inode_t inode;

    if (read_inode(ino, &inode))
        return -1;

    if (inode.type != KERFS_TYPE_DIR)
        return -1;

    uint32_t block = inode.first_block;
    uint32_t remaining = inode.size;

    while (block && block != KERFS_FAT_EOF &&
           remaining >= sizeof(kerfs_dirent_t)) {
        if (read_block(block, blkbuf))
            return -1;

        uint32_t chunk = remaining > ATA_SECTOR_SIZE
            ? ATA_SECTOR_SIZE
            : remaining;

        uint32_t entries = chunk / sizeof(kerfs_dirent_t);

        for (uint32_t i = 0; i < entries; i++) {
            kerfs_dirent_t *d =
                (kerfs_dirent_t *)(blkbuf + i * sizeof(kerfs_dirent_t));

            if (!d->inode)
                continue;

            char name[KERFS_NAME_MAX + 1];
            uint32_t n = d->name_len;

            if (n > KERFS_NAME_MAX)
                n = KERFS_NAME_MAX;

            memcpy(name, d->name, n);
            name[n] = 0;

            kerfs_inode_t child;
            char type = '?';
            uint32_t size = 0;

            if (read_inode(d->inode, &child) == 0) {
                if (child.type == KERFS_TYPE_DIR)
                    type = 'd';
                else if (child.type == KERFS_TYPE_FILE)
                    type = 'f';

                size = child.size;
            }

            kprintf("%c %8u %s\n", type, size, name);
        }

        remaining -= chunk;

        if (remaining == 0)
            break;

        uint32_t next;

        if (fat_next(block, &next))
            return -1;

        block = next;
    }

    return 0;
}

int kerfs_cat(const char *path)
{
    uint32_t ino;

    if (kerfs_resolve(path, &ino))
        return -1;

    kerfs_inode_t inode;

    if (read_inode(ino, &inode))
        return -1;

    if (inode.type != KERFS_TYPE_FILE)
        return -1;

    uint32_t block = inode.first_block;
    uint32_t remaining = inode.size;

    while (block && block != KERFS_FAT_EOF && remaining > 0) {
        if (read_block(block, blkbuf))
            return -1;

        uint32_t chunk = remaining > ATA_SECTOR_SIZE
            ? ATA_SECTOR_SIZE
            : remaining;

        for (uint32_t i = 0; i < chunk; i++)
            console_putc((char)blkbuf[i]);

        remaining -= chunk;

        if (remaining == 0)
            break;

        uint32_t next;

        if (fat_next(block, &next))
            return -1;

        block = next;
    }

    return 0;
}

int kerfs_filesize(const char *path, uint32_t *size)
{
    if (!path || !size)
        return -1;

    uint32_t ino;

    if (kerfs_resolve(path, &ino))
        return -1;

    kerfs_inode_t inode;

    if (read_inode(ino, &inode))
        return -1;

    *size = inode.size;
    return 0;
}

/* ---------------- init ---------------- */

int kerfs_mount(uint32_t dev, uint32_t start_lba)
{
    fs_dev       = (int)dev;
    fs_start_lba = start_lba;
    fat_cache_blk = 0xFFFFFFFFu;

    if (read_block(0, blkbuf))
        return -1;

    memcpy(&sb, blkbuf, sizeof(sb));

    if (!magic_ok())
        return -1;

    if (sb.block_size != ATA_SECTOR_SIZE) {
        kprintf("kerfs: unsupported block size %u\n", sb.block_size);
        return -1;
    }

    alloc_hint = sb.data_start;

    kprintf("kerfs: mounted dev%d, %u blocks, root inode %u\n",
            fs_dev, sb.total_blocks, sb.root_inode);
    return 0;
}

int kerfs_init(uint32_t start_lba)
{
    return kerfs_mount(0, start_lba);
}

int kerfs_probe(uint32_t start_lba)
{
    int n = block_count();

    for (int i = 0; i < n; i++) {
        if (kerfs_mount((uint32_t)i, start_lba) == 0)
            return i;
    }
    return -1;
}

int kerfs_device(void)
{
    return fs_dev;
}