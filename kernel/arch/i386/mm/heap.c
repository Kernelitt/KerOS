#include <stdint.h>
#include <string.h>
#include <kernel/pmm.h>
#include <kernel/vmm.h>
#include <kernel/heap.h>

#define HEAP_BASE  0xC2000000u
#define HEAP_MAX   (32u * 1024u * 1024u)
#define GROW_CHUNK (64u * 1024u)
#define ALIGN      8u

typedef struct blk {
    uint32_t size;
    uint32_t used;
    struct blk *next;
    uint32_t pad;
} blk_t;

static blk_t   *head;
static uint32_t heap_mapped;

static uint32_t align_up(uint32_t v, uint32_t a)
{
    return (v + a - 1u) & ~(a - 1u);
}

static int heap_grow(uint32_t need)
{
    uint32_t chunk = align_up(need + sizeof(blk_t), GROW_CHUNK);

    if (heap_mapped + chunk > HEAP_MAX)
        return -1;

    uint32_t base = HEAP_BASE + heap_mapped;

    for (uint32_t off = 0; off < chunk; off += 4096u) {
        uint32_t p = pmm_alloc_page();

        if (!p)
            return -1;

        if (vmm_map(base + off, p, 4096u, VMM_RW)) {
            pmm_free_page(p);
            return -1;
        }
    }

    blk_t *b = (blk_t *)base;
    b->size = chunk - sizeof(blk_t);
    b->used = 0;
    b->next = 0;
    b->pad  = 0;

    heap_mapped += chunk;

    if (!head) {
        head = b;
        return 0;
    }

    blk_t *t = head;
    while (t->next)
        t = t->next;

    if (!t->used &&
        (uint32_t)t + sizeof(blk_t) + t->size == (uint32_t)b) {
        t->size += sizeof(blk_t) + b->size;
    } else {
        t->next = b;
    }

    return 0;
}

void heap_init(void)
{
    head = 0;
    heap_mapped = 0;
    heap_grow(GROW_CHUNK);
}

void *kmalloc(size_t n)
{
    if (!n)
        return 0;

    uint32_t need = align_up((uint32_t)n, ALIGN);

    for (blk_t *b = head; b; b = b->next) {
        if (b->used || b->size < need)
            continue;

        if (b->size >= need + sizeof(blk_t) + ALIGN) {
            blk_t *nb = (blk_t *)((uint8_t *)b + sizeof(blk_t) + need);
            nb->size = b->size - need - sizeof(blk_t);
            nb->used = 0;
            nb->next = b->next;
            nb->pad  = 0;
            b->size  = need;
            b->next  = nb;
        }

        b->used = 1;
        return (void *)((uint8_t *)b + sizeof(blk_t));
    }

    if (heap_grow(need))
        return 0;

    return kmalloc(n);
}

void kfree(void *p)
{
    if (!p)
        return;

    blk_t *b = (blk_t *)((uint8_t *)p - sizeof(blk_t));
    b->used = 0;

    while (b->next && !b->next->used &&
           (uint32_t)b + sizeof(blk_t) + b->size == (uint32_t)b->next) {
        blk_t *n = b->next;
        b->size += sizeof(blk_t) + n->size;
        b->next  = n->next;
    }

    blk_t *t = head;
    while (t && t->next != b)
        t = t->next;

    if (t && !t->used &&
        (uint32_t)t + sizeof(blk_t) + t->size == (uint32_t)b) {
        t->size += sizeof(blk_t) + b->size;
        t->next  = b->next;
    }
}

void *krealloc(void *p, size_t n)
{
    if (!p)
        return kmalloc(n);

    if (!n) {
        kfree(p);
        return 0;
    }

    blk_t *b = (blk_t *)((uint8_t *)p - sizeof(blk_t));

    if (b->size >= n)
        return p;

    void *q = kmalloc(n);

    if (!q)
        return 0;

    memcpy(q, p, b->size);
    kfree(p);
    return q;
}

void heap_stats(uint32_t *used, uint32_t *freeb, uint32_t *mapped)
{
    uint32_t u = 0, f = 0;

    for (blk_t *b = head; b; b = b->next) {
        if (b->used)
            u += b->size;
        else
            f += b->size;
    }

    if (used)   *used = u;
    if (freeb)  *freeb = f;
    if (mapped) *mapped = heap_mapped;
}