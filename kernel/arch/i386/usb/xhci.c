/* KerOS xHCI host controller driver (boot-critical, in-kernel) */
#include <stdint.h>
#include <kernel/console.h>
#include <kernel/drv_mem.h>
#include <kernel/acpi.h>
#include <kernel/pmm.h>
#include <kernel/usb_pci.h>
#include <kernel/xhci.h>

#define XHCI_MAP_SIZE 0x10000u
#define XHCI_MAX      4
#define XSLOTS        8

/* Capability Registers */
#define CAP_CAPLENGTH  0x00
#define CAP_HCSPARAMS1 0x04
#define CAP_HCSPARAMS2 0x08
#define CAP_HCCPARAMS1 0x10
#define CAP_DBOFF      0x14
#define CAP_RTSOFF     0x18

/* Operational Registers */
#define OP_USBCMD   0x00
#define OP_USBSTS   0x04
#define OP_PAGESIZE 0x08
#define OP_CRCR     0x18
#define OP_DCBAAP   0x30
#define OP_CONFIG   0x38
#define OP_PORTSC   0x400

#define CMD_RS    (1u << 0)
#define CMD_HCRST (1u << 1)
#define CMD_INTE  (1u << 2)

#define STS_HCH (1u << 0)
#define STS_CNR (1u << 11)
#define STS_HCE (1u << 12)

/* PORTSC: биты, сохраняемые при записи (RO + RWS) */
#define PORT_KEEP ((1u << 0) | (1u << 3) | (0xFu << 5) | (1u << 9) | \
                   (0xFu << 10) | (3u << 14) | (1u << 24) | \
                   (1u << 25) | (1u << 26) | (1u << 27) | (1u << 30))

/* TRB */
#define TRB_TYPE(t)   ((uint32_t)(t) << 10)
#define T_SETUP       2
#define T_DATA        3
#define T_STATUS      4
#define T_ENABLE_SLOT 9
#define T_ADDR_DEV    11
#define T_EVAL_CTX    13
#define T_XFER        32
#define T_CMD_DONE    33

#define BARRIER() __asm__ volatile ("" ::: "memory")

typedef struct {
    int      used;
    uint8_t  port, speed, mps0;
    uint32_t slot_id;
    volatile uint8_t *out_ctx; uint32_t out_phys;
    volatile uint8_t *in_ctx;  uint32_t in_phys;
    volatile uint8_t *ep0;     uint32_t ep0_phys;
    uint32_t ep0_enq; uint8_t ep0_cycle;
    uint16_t vid, pid;
    uint8_t  cls, sub, proto;
} xslot_t;

typedef struct {
    volatile uint8_t *base, *op, *rt, *db;
    uint8_t  max_slots, max_ports, slots_en;
    uint16_t max_intrs;
    uint8_t  ctx64, ac64;
    uint32_t page_shift, scratchpad;
    uint32_t db_off, rt_off;
    usb_hc_t pci;

    volatile uint64_t *dcbaa;  uint32_t dcbaa_phys;
    volatile uint64_t *sp_arr; uint32_t sp_arr_phys;
    volatile uint8_t  *cmd;    uint32_t cmd_phys;
    volatile uint8_t  *ev;     uint32_t ev_phys;
    volatile uint8_t  *erst;   uint32_t erst_phys;
    volatile uint8_t  *desc;   uint32_t desc_phys;

    uint32_t cmd_enq; uint8_t cmd_cycle;
    uint32_t ev_deq;  uint8_t ev_cycle;

    xslot_t sl[XSLOTS];
    int sl_count;
    int running;

    uint8_t  dstage[32];   /* 0 нет,1 OK,2 enable,3 addr,4 desc,5 to,6 bsr,7 eval */
    uint8_t  dcc[32];
    uint32_t last_cc;
} xhci_t;

static xhci_t ctl[XHCI_MAX];
static int ctl_count;

/* ---------------- доступ к регистрам ---------------- */

static uint32_t rd(volatile uint8_t *p)
{
    return *(volatile uint32_t *)p;
}

static void wr(volatile uint8_t *p, uint32_t v)
{
    *(volatile uint32_t *)p = v;
}

static void wr64(volatile uint8_t *p, uint64_t v)
{
    *(volatile uint32_t *)p       = (uint32_t)v;
    *(volatile uint32_t *)(p + 4) = (uint32_t)(v >> 32);
}

static uint32_t ctxsz(xhci_t *x)
{
    return x->ctx64 ? 64u : 32u;
}

static char speed_ch(uint32_t s)
{
    switch (s) {
    case 1: return 'F';
    case 2: return 'L';
    case 3: return 'H';
    case 4: return 'S';
    case 5: return 'P';
    default: return '?';
    }
}

static void mark(xhci_t *x, uint32_t port, uint8_t stage, uint8_t cc)
{
    if (port >= 1 && port <= 32) {
        x->dstage[port - 1] = stage;
        x->dcc[port - 1] = cc;
    }
}

/* ---------------- передача владения от BIOS ---------------- */

static void bios_handoff(xhci_t *x)
{
    uint32_t ecp = (rd(x->base + CAP_HCCPARAMS1) >> 16) << 2;
    if (!ecp)
        return;

    for (int g = 0; g < 32 && ecp; g++) {
        uint32_t d = rd(x->base + ecp);
        uint8_t id   = (uint8_t)(d & 0xFFu);
        uint8_t next = (uint8_t)((d >> 8) & 0xFFu);

        if (id == 1) {
            if (!(d & (1u << 16)))
                return;                     /* BIOS не владеет */

            wr(x->base + ecp, d | (1u << 24));   /* OS Owned */

            for (int i = 0; i < 1000; i++) {
                if (!(rd(x->base + ecp) & (1u << 16)))
                    break;
                acpi_udelay(1000);
            }

            uint32_t s = rd(x->base + ecp + 4);
            s &= ~0x00001F1Fu;              /* выключить источники SMI */
            s |=  0xE0000000u;              /* сбросить статус SMI */
            wr(x->base + ecp + 4, s);

            if (rd(x->base + ecp) & (1u << 16))
                kprintf("xhci%d: BIOS handoff TIMEOUT\n", (int)(x - ctl));
            return;
        }

        if (!next)
            break;
        ecp += (uint32_t)next << 2;
    }
}

/* ---------------- halt + reset ---------------- */

static int halt_reset(xhci_t *x)
{
    int id = (int)(x - ctl);

    wr(x->op + OP_USBCMD, rd(x->op + OP_USBCMD) & ~CMD_RS);

    int halted = 0;
    for (int i = 0; i < 200; i++) {
        if (rd(x->op + OP_USBSTS) & STS_HCH) { halted = 1; break; }
        acpi_udelay(1000);
    }
    if (!halted) {
        kprintf("xhci%d: halt timeout sts=%08x\n", id, rd(x->op + OP_USBSTS));
        return -1;
    }

    wr(x->op + OP_USBCMD, CMD_HCRST);

    int done = 0;
    for (int i = 0; i < 2000; i++) {
        if (!(rd(x->op + OP_USBCMD) & CMD_HCRST) &&
            !(rd(x->op + OP_USBSTS) & STS_CNR)) { done = 1; break; }
        acpi_udelay(1000);
    }
    if (!done) {
        kprintf("xhci%d: reset timeout cmd=%08x sts=%08x\n",
                id, rd(x->op + OP_USBCMD), rd(x->op + OP_USBSTS));
        return -1;
    }

    if (rd(x->op + OP_USBSTS) & STS_HCE) {
        kprintf("xhci%d: host controller error\n", id);
        return -1;
    }

    wr(x->op + OP_USBSTS, rd(x->op + OP_USBSTS));
    return 0;
}

/* ---------------- память и rings ---------------- */

static int alloc_rings(xhci_t *x)
{
    int id = (int)(x - ctl);

    x->slots_en = x->max_slots > 16 ? 16 : x->max_slots;
    if (!x->slots_en)
        x->slots_en = 1;

    x->dcbaa = drv_dma_alloc(4096, &x->dcbaa_phys);
    if (!x->dcbaa)
        return -1;

    if (x->scratchpad) {
        uint32_t n = x->scratchpad;

        x->sp_arr = drv_dma_alloc(n * 8u, &x->sp_arr_phys);
        if (!x->sp_arr)
            return -1;

        uint32_t psz = 1u << x->page_shift;
        uint32_t npg = psz >> 12;
        if (!npg)
            npg = 1;

        /* буферы нужны только контроллеру — физические страницы без маппинга */
        for (uint32_t i = 0; i < n; i++) {
            uint32_t p = (npg == 1) ? pmm_alloc_page()
                                    : pmm_alloc_pages(npg);
            if (!p) {
                kprintf("xhci%d: scratchpad page %u fail\n", id, i);
                return -1;
            }
            x->sp_arr[i] = (uint64_t)p;
        }

        x->dcbaa[0] = (uint64_t)x->sp_arr_phys;
    }

    x->cmd = drv_dma_alloc(4096, &x->cmd_phys);
    if (!x->cmd)
        return -1;

    x->ev = drv_dma_alloc(4096, &x->ev_phys);
    if (!x->ev)
        return -1;

    x->erst = drv_dma_alloc(4096, &x->erst_phys);
    if (!x->erst)
        return -1;

    *(volatile uint64_t *)(x->erst)      = (uint64_t)x->ev_phys;
    *(volatile uint32_t *)(x->erst + 8)  = 256;
    *(volatile uint32_t *)(x->erst + 12) = 0;

    x->desc = drv_dma_alloc(64, &x->desc_phys);
    if (!x->desc)
        return -1;

    x->cmd_enq = 0; x->cmd_cycle = 1;
    x->ev_deq  = 0; x->ev_cycle  = 1;
    x->sl_count = 0;

    BARRIER();
    return 0;
}

static int start_controller(xhci_t *x)
{
    volatile uint8_t *ir0 = x->rt + 0x20;

    wr(ir0 + 0x00, 0);                                  /* IMAN: IE=0 */
    wr(ir0 + 0x08, 1);                                  /* ERSTSZ = 1 */
    wr64(ir0 + 0x10, (uint64_t)x->erst_phys);           /* ERSTBA */
    wr64(ir0 + 0x18, (uint64_t)x->ev_phys | 8u);        /* ERDP, EHB */

    wr64(x->op + OP_DCBAAP, (uint64_t)x->dcbaa_phys);
    wr64(x->op + OP_CRCR, (uint64_t)x->cmd_phys | 1u);  /* RCS = 1 */
    wr(x->op + OP_CONFIG, x->slots_en);

    BARRIER();

    uint32_t c = rd(x->op + OP_USBCMD);
    c &= ~CMD_INTE;
    wr(x->op + OP_USBCMD, c | CMD_RS);

    for (int i = 0; i < 1000; i++) {
        uint32_t s = rd(x->op + OP_USBSTS);
        if (s & STS_HCE)
            return -1;
        if (!(s & STS_CNR) && !(s & STS_HCH))
            return 0;
        acpi_udelay(1000);
    }
    return -1;
}

static int reset_port(xhci_t *x, uint32_t port)
{
    volatile uint8_t *p = x->op + OP_PORTSC + (port - 1) * 0x10;
    uint32_t sc = rd(p);

    if (!(sc & 1u))
        return -1;

    wr(p, (sc & PORT_KEEP) | (1u << 4));                /* PR = 1 */

    for (int i = 0; i < 500; i++) {
        acpi_udelay(1000);
        if (!(rd(p) & (1u << 4)))
            break;
    }

    sc = rd(p);
    if (sc & (1u << 21))                                /* PRC */
        wr(p, (sc & PORT_KEEP) | (1u << 21));

    acpi_udelay(10000);                                 /* восстановление */

    return ((rd(p) >> 1) & 1u) ? 0 : -1;                /* PED */
}

/* ---------------- Command Ring / Event Ring ---------------- */

static void cmd_submit(xhci_t *x, uint64_t param, uint32_t status, uint32_t ctrl)
{
    if (x->cmd_enq >= 250) {
        kprintf("xhci: command ring full\n");
        return;
    }

    volatile uint32_t *t = (volatile uint32_t *)(x->cmd + x->cmd_enq * 16);
    t[0] = (uint32_t)param;
    t[1] = (uint32_t)(param >> 32);
    t[2] = status;
    t[3] = (ctrl & ~1u) | x->cmd_cycle;
    x->cmd_enq++;

    BARRIER();
    wr(x->db, 0);                                       /* doorbell 0 */
}

static int ev_next(xhci_t *x, uint32_t *type, uint32_t *slot,
                   uint32_t *cc, uint64_t *param, uint32_t ms)
{
    volatile uint8_t *ir0 = x->rt + 0x20;
    uint32_t iters = ms * 100u;

    for (uint32_t i = 0; i < iters; i++) {
        volatile uint32_t *e = (volatile uint32_t *)(x->ev + x->ev_deq * 16);
        uint32_t ctrl = e[3];

        if ((ctrl & 1u) == x->ev_cycle) {
            *type  = (ctrl >> 10) & 0x3Fu;
            *slot  = (ctrl >> 24) & 0xFFu;
            *cc    = (e[2] >> 24) & 0xFFu;
            *param = (uint64_t)e[0] | ((uint64_t)e[1] << 32);

            x->ev_deq++;
            if (x->ev_deq >= 256) {
                x->ev_deq = 0;
                x->ev_cycle ^= 1;
            }

            BARRIER();
            wr64(ir0 + 0x18,
                 (uint64_t)x->ev_phys + x->ev_deq * 16 + 8u);
            return 0;
        }
        acpi_udelay(10);
    }
    return -1;
}

static int ev_wait(xhci_t *x, uint32_t want_type, uint32_t want_slot,
                   uint32_t *slot, uint32_t *cc, uint32_t ms)
{
    for (int g = 0; g < 256; g++) {
        uint32_t t, s, c;
        uint64_t p;

        if (ev_next(x, &t, &s, &c, &p, ms))
            return -1;
        if (t != want_type)
            continue;
        if (want_slot && s != want_slot)
            continue;

        if (slot) *slot = s;
        if (cc)   *cc   = c;
        return 0;
    }
    return -1;
}

/* ---------------- EP0 и control-передачи ---------------- */

static void ep0_push(xslot_t *s, uint64_t param, uint32_t status, uint32_t ctrl)
{
    if (s->ep0_enq >= 250)
        return;

    volatile uint32_t *t = (volatile uint32_t *)(s->ep0 + s->ep0_enq * 16);
    t[0] = (uint32_t)param;
    t[1] = (uint32_t)(param >> 32);
    t[2] = status;
    t[3] = (ctrl & ~1u) | s->ep0_cycle;
    s->ep0_enq++;
}

static int ctrl_in(xhci_t *x, xslot_t *s, const uint8_t *setup,
                   uint32_t buf_phys, uint32_t len)
{
    uint64_t sp = 0;
    for (int i = 0; i < 8; i++)
        sp |= (uint64_t)setup[i] << (8 * i);

    /* Setup Stage: IDT=1, TRT=3 (IN data stage) */
    ep0_push(s, sp, 8, TRB_TYPE(T_SETUP) | (1u << 6) | (3u << 16));
    /* Data Stage: DIR=1 (IN) */
    ep0_push(s, buf_phys, len, TRB_TYPE(T_DATA) | (1u << 16));
    /* Status Stage: DIR=0, IOC=1 */
    ep0_push(s, 0, 0, TRB_TYPE(T_STATUS) | (1u << 5));

    BARRIER();
    wr(x->db + s->slot_id * 4u, 1);                     /* DCI 1 = EP0 */

    uint32_t slot, cc;
    if (ev_wait(x, T_XFER, s->slot_id, &slot, &cc, 1000)) {
        x->last_cc = 0xFF;
        return -1;
    }

    x->last_cc = cc;
    if (cc != 1 && cc != 13)                            /* 13 = short packet */
        return -1;

    return 0;
}

/* ---------------- Input Context ---------------- */

static void build_input_ctx(xhci_t *x, xslot_t *s,
                            uint32_t port, uint32_t speed, uint32_t mps)
{
    uint32_t cs = ctxsz(x);

    volatile uint32_t *ic = (volatile uint32_t *)s->in_ctx;
    uint32_t total = (cs / 4u) * 3u;
    for (uint32_t i = 0; i < total; i++)
        ic[i] = 0;

    ic[0] = 0;                      /* Drop Flags */
    ic[1] = 3;                      /* Add A0 (Slot) | A1 (EP0) */

    volatile uint32_t *sc = (volatile uint32_t *)(s->in_ctx + cs);
    sc[0] = (speed << 20) | (1u << 26);   /* Speed, Context Entries = 1 */
    sc[1] = (port << 16);                 /* Root Hub Port Number */
    sc[2] = 0;                            /* Interrupter Target = 0 */
    sc[3] = 0;

    volatile uint32_t *ec = (volatile uint32_t *)(s->in_ctx + cs * 2u);
    ec[0] = 0;
    ec[1] = (3u << 1) | (4u << 3) | (mps << 16);  /* CErr=3, Control, MPS */
    ec[2] = (uint32_t)(s->ep0_phys + s->ep0_enq * 16u) | s->ep0_cycle;
    ec[3] = 0;
    ec[4] = 8;                                    /* Average TRB Length */

    BARRIER();
}

static int addr_dev_cmd(xhci_t *x, xslot_t *s, int bsr, uint32_t *cc_out)
{
    uint32_t ctrl = TRB_TYPE(T_ADDR_DEV) | (s->slot_id << 24);
    if (bsr)
        ctrl |= (1u << 9);              /* BSR */

    cmd_submit(x, (uint64_t)s->in_phys, 0, ctrl);

    uint32_t slot, cc;
    if (ev_wait(x, T_CMD_DONE, s->slot_id, &slot, &cc, 2000)) {
        *cc_out = 0xFF;
        return -1;
    }
    *cc_out = cc;
    return (cc == 1) ? 0 : -1;
}

static int eval_mps(xhci_t *x, xslot_t *s, uint32_t mps)
{
    uint32_t cs = ctxsz(x);

    volatile uint32_t *ic = (volatile uint32_t *)s->in_ctx;
    uint32_t total = (cs / 4u) * 3u;
    for (uint32_t i = 0; i < total; i++)
        ic[i] = 0;

    ic[0] = 0;
    ic[1] = 2;                          /* Add только A1 (EP0) */

    volatile uint32_t *ec = (volatile uint32_t *)(s->in_ctx + cs * 2u);
    ec[1] = (3u << 1) | (4u << 3) | (mps << 16);

    BARRIER();

    cmd_submit(x, (uint64_t)s->in_phys, 0,
               TRB_TYPE(T_EVAL_CTX) | (s->slot_id << 24));

    uint32_t slot, cc;
    if (ev_wait(x, T_CMD_DONE, s->slot_id, &slot, &cc, 1000))
        return -1;

    x->last_cc = cc;
    return (cc == 1) ? 0 : -1;
}

/* ---------------- дескрипторы ---------------- */

static int get_desc_bytes(xhci_t *x, xslot_t *s, uint32_t len)
{
    uint8_t setup[8] = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00,
                         (uint8_t)(len & 0xFF), (uint8_t)(len >> 8) };

    for (int i = 0; i < 64; i++)
        ((volatile uint8_t *)x->desc)[i] = 0;
    BARRIER();

    return ctrl_in(x, s, setup, x->desc_phys, len);
}

static void parse_dev_desc(xhci_t *x, xslot_t *s)
{
    volatile uint8_t *d = x->desc;

    s->vid   = (uint16_t)(d[8]  | ((uint16_t)d[9]  << 8));
    s->pid   = (uint16_t)(d[10] | ((uint16_t)d[11] << 8));
    s->cls   = d[4];
    s->sub   = d[5];
    s->proto = d[6];
    if (d[7])
        s->mps0 = d[7];
}

/* ---------------- адресация устройства ---------------- */

static int enum_device(xhci_t *x, uint32_t port, uint32_t speed, xslot_t *s)
{
    uint32_t cs = ctxsz(x);
    int lsfs = (speed == 1 || speed == 2);
    uint32_t mps;

    switch (speed) {
    case 3:  mps = 64;  break;      /* high  */
    case 4:
    case 5:  mps = 512; break;      /* super */
    default: mps = 8;   break;      /* low / full: уточним через BSR */
    }

    s->out_ctx = drv_dma_alloc(cs * 32u, &s->out_phys);
    s->in_ctx  = drv_dma_alloc(4096, &s->in_phys);
    s->ep0     = drv_dma_alloc(4096, &s->ep0_phys);
    if (!s->out_ctx || !s->in_ctx || !s->ep0)
        return -1;

    s->ep0_enq   = 0;
    s->ep0_cycle = 1;

    /* Enable Slot */
    cmd_submit(x, 0, 0, TRB_TYPE(T_ENABLE_SLOT));

    uint32_t slot = 0, cc = 0;
    if (ev_wait(x, T_CMD_DONE, 0, &slot, &cc, 1000)) {
        mark(x, port, 5, 0);
        return -1;
    }
    if (cc != 1 || !slot || slot > x->slots_en) {
        mark(x, port, 2, (uint8_t)cc);
        return -1;
    }
    s->slot_id = slot;

    x->dcbaa[slot] = (uint64_t)s->out_phys;
    BARRIER();

    build_input_ctx(x, s, port, speed, mps);

    if (lsfs) {
        /* шаг 1: занять слот, НЕ присваивая USB-адрес */
        if (addr_dev_cmd(x, s, 1, &cc)) {
            mark(x, port, 6, (uint8_t)cc);
            return -1;
        }

        /* узнаём реальный bMaxPacketSize0 */
        if (get_desc_bytes(x, s, 8) == 0) {
            uint8_t m0 = ((volatile uint8_t *)x->desc)[7];
            if (m0 == 8 || m0 == 16 || m0 == 32 || m0 == 64) {
                if (m0 != mps) {
                    mps = m0;
                    if (eval_mps(x, s, mps))
                        mark(x, port, 7, (uint8_t)x->last_cc);
                }
            }
        }

        /* шаг 2: настоящая адресация с правильным MPS */
        build_input_ctx(x, s, port, speed, mps);
        if (addr_dev_cmd(x, s, 0, &cc)) {
            mark(x, port, 3, (uint8_t)cc);
            return -1;
        }
    } else {
        if (addr_dev_cmd(x, s, 0, &cc)) {
            mark(x, port, 3, (uint8_t)cc);
            return -1;
        }
    }

    mark(x, port, 1, 0);
    s->port  = (uint8_t)port;
    s->speed = (uint8_t)speed;
    s->mps0  = (uint8_t)mps;
    return 0;
}

static void probe_devices(xhci_t *x)
{
    for (uint32_t p = 1; p <= x->max_ports; p++) {
        uint32_t sc = rd(x->op + OP_PORTSC + (p - 1) * 0x10);

        if (!(sc & 1u))                 /* CCS */
            continue;
        if (!((sc >> 1) & 1u))          /* PED */
            continue;
        if (x->sl_count >= XSLOTS)
            break;

        xslot_t *s = &x->sl[x->sl_count];
        uint32_t speed = (sc >> 10) & 0xFu;

        if (enum_device(x, p, speed, s))
            continue;

        if (get_desc_bytes(x, s, 18)) {
            mark(x, p, 4, (uint8_t)x->last_cc);
        } else {
            parse_dev_desc(x, s);
        }

        s->used = 1;
        x->sl_count++;
    }
}

/* ---------------- инициализация контроллера ---------------- */

static void probe_one(const usb_hc_t *hc)
{
    if (ctl_count >= XHCI_MAX)
        return;

    if (hc->mmio_phys > 0xFFFFFFFFu) {
        kprintf("xhci: BAR above 4G, skip\n");
        return;
    }

    xhci_t *x = &ctl[ctl_count];
    x->pci = *hc;

    x->base = drv_mmio_map((uint32_t)hc->mmio_phys, XHCI_MAP_SIZE);
    if (!x->base) {
        kprintf("xhci: mmio map fail\n");
        return;
    }

    uint32_t caplen = x->base[CAP_CAPLENGTH];
    if (caplen < 0x10 || caplen > 0xFF) {
        kprintf("xhci: bad caplen %u\n", caplen);
        return;
    }
    x->op = x->base + caplen;

    uint32_t hcs1 = rd(x->base + CAP_HCSPARAMS1);
    uint32_t hcs2 = rd(x->base + CAP_HCSPARAMS2);
    uint32_t hcc1 = rd(x->base + CAP_HCCPARAMS1);

    x->max_slots = (uint8_t)(hcs1 & 0xFFu);
    x->max_intrs = (uint16_t)((hcs1 >> 8) & 0xFFu);
    x->max_ports = (uint8_t)((hcs1 >> 24) & 0xFFu);
    x->ac64      = (uint8_t)(hcc1 & 1u);
    x->ctx64     = (uint8_t)((hcc1 >> 2) & 1u);

    /* HCSPARAMS2: 25:21 = Lo, 26 = SPR, 31:27 = Hi */
    uint32_t sp_lo = (hcs2 >> 21) & 0x1Fu;
    uint32_t sp_hi = (hcs2 >> 27) & 0x1Fu;
    x->scratchpad = (sp_hi << 5) | sp_lo;

    uint32_t ps = rd(x->op + OP_PAGESIZE) & 0xFFFFu;
    x->page_shift = 12;
    for (uint32_t b = 0; b < 16; b++) {
        if (ps & (1u << b)) {
            x->page_shift = 12 + b;
            break;
        }
    }

    x->db_off = rd(x->base + CAP_DBOFF) & ~3u;
    x->rt_off = rd(x->base + CAP_RTSOFF) & ~0x1Fu;

    uint32_t need = x->db_off + (uint32_t)(x->max_slots + 1) * 4u;
    uint32_t nr = x->rt_off + 0x20u + (uint32_t)x->max_intrs * 0x20u;
    uint32_t no = 0x400u + (uint32_t)x->max_ports * 0x10u;
    if (nr > need) need = nr;
    if (no > need) need = no;

    if (need > XHCI_MAP_SIZE) {
        kprintf("xhci: need %u bytes, map too small\n", need);
        return;
    }

    x->rt = x->base + x->rt_off;
    x->db = x->base + x->db_off;

    bios_handoff(x);

    if (halt_reset(x))
        return;

    if (alloc_rings(x)) {
        kprintf("xhci%d: dma fail\n", ctl_count);
        return;
    }

    if (start_controller(x)) {
        kprintf("xhci%d: run fail sts=%08x\n",
                ctl_count, rd(x->op + OP_USBSTS));
        ctl_count++;
        return;
    }

    x->running = 1;

    for (uint32_t p = 1; p <= x->max_ports; p++) {
        uint32_t sc = rd(x->op + OP_PORTSC + (p - 1) * 0x10);
        if (!(sc & 1u))
            continue;
        (void)reset_port(x, p);
    }

    probe_devices(x);

    ctl_count++;
}

void xhci_probe_all(void)
{
    usb_hc_t hcs[USB_HC_MAX];
    int n = usb_pci_scan(hcs, USB_HC_MAX);

    ctl_count = 0;

    for (int i = 0; i < n; i++) {
        if (hcs[i].progif != 0x30)
            continue;
        usb_pci_enable(&hcs[i]);
        probe_one(&hcs[i]);
    }
}

/* ---------------- компактная сводка ---------------- */

void xhci_summary(void)
{
    kprintf("xhci: %d ctl (F/L/H/S/P)\n", ctl_count);

    for (int i = 0; i < ctl_count; i++) {
        xhci_t *x = &ctl[i];

        kprintf("c%d %02x:%02x.%x p%u ctx%u sp%u %s\n",
                i, x->pci.bus, x->pci.dev, x->pci.fn,
                x->max_ports, x->ctx64 ? 64u : 32u,
                x->scratchpad, x->running ? "run" : "OFF");

        kprintf("  ");
        int any = 0;
        for (uint32_t p = 1; p <= x->max_ports; p++) {
            uint32_t sc = rd(x->op + OP_PORTSC + (p - 1) * 0x10);
            if (!(sc & 1u))
                continue;
            any = 1;
            kprintf("%u%c%s ", p, speed_ch((sc >> 10) & 0xFu),
                    ((sc >> 1) & 1u) ? "+" : "-");
        }
        if (!any)
            kprintf("none");
        kprintf("\n");

        for (int j = 0; j < x->sl_count; j++) {
            xslot_t *s = &x->sl[j];
            if (s->vid || s->pid)
                kprintf("  p%u %04x:%04x c%02x m%u\n",
                        s->port, s->vid, s->pid, s->cls, s->mps0);
        }

        for (uint32_t p = 1; p <= x->max_ports && p <= 32; p++) {
            uint8_t st = x->dstage[p - 1];
            if (st == 0 || st == 1)
                continue;
            kprintf("  p%u FAIL s%u cc%u\n", p, st, x->dcc[p - 1]);
        }
    }
}