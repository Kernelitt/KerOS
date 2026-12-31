/* KerOS xHCI host controller driver (boot-critical, in-kernel) */
#include <stdint.h>
#include <string.h>
#include <kernel/block.h>
#include <kernel/console.h>
#include <kernel/drv_mem.h>
#include <kernel/acpi.h>
#include <kernel/pmm.h>
#include <kernel/usb_pci.h>
#include <kernel/xhci.h>
#include <kernel/kbd.h>
#include <kernel/mouse.h>
#include <kernel/irq.h>

#define T_NORMAL      1
#define T_LINK        6
#define T_CONFIG_EP   12
#define HID_RING_TRBS 7
#define T_RESET_EP   14
#define T_SET_DEQ    16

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

#define MSC_RING_TRBS 8
#define MSC_MAX       4
#define MSC_CHUNK     128      /* секторов за одну команду (64 KiB) */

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

#define XEP_MAX 4
#define XIF_MAX 4
#define XPROTO_MAX 4

typedef struct { uint8_t major, base, count; } xproto_t;

typedef struct {
    uint8_t  addr;
    uint8_t  attr;
    uint16_t mps;
    uint8_t  interval;
    uint8_t  maxburst;      /* из SS companion, 0 для HS/FS/LS */
} xep_t;

typedef struct {
    uint8_t num, cls, sub, proto;
    uint8_t neps;
    xep_t   ep[XEP_MAX];
} xif_t;

typedef struct {
    int      used;
    uint8_t  port, speed;
    uint16_t mps0;
    uint32_t slot_id;
    volatile uint8_t *out_ctx; uint32_t out_phys;
    volatile uint8_t *in_ctx;  uint32_t in_phys;
    volatile uint8_t *ep0;     uint32_t ep0_phys;
    uint32_t ep0_enq; uint8_t ep0_cycle;
    uint16_t vid, pid;
    uint8_t  cls, sub, proto;
    uint8_t  cfg_val;
    uint8_t  nifs;

    /* HID */
    int      hid;                 /* 0 нет, 1 клавиатура, 2 мышь */
    int      hid_ok;              /* configure endpoint прошёл */
    uint8_t  hid_cc;              /* код отказа configure */
    uint32_t hid_dci;
    uint16_t hid_mps;
    volatile uint8_t *hid_ring; uint32_t hid_ring_phys;
    volatile uint8_t *hid_buf;  uint32_t hid_buf_phys;
    uint32_t hid_enq; uint8_t hid_cycle;
    uint8_t  kbd_prev_mod;
    uint8_t  hid_epstate;
    uint8_t  kbd_prev[6];

    /* MSC */
    int      msc;
    uint32_t msc_dci_in, msc_dci_out;
    volatile uint8_t *msc_ring_in;  uint32_t msc_ring_in_phys;
    volatile uint8_t *msc_ring_out; uint32_t msc_ring_out_phys;
    uint32_t msc_enq_in,  msc_enq_out;
    uint8_t  msc_cyc_in,  msc_cyc_out;
    volatile uint8_t *msc_cbw;  uint32_t msc_cbw_phys;
    volatile uint8_t *msc_csw;  uint32_t msc_csw_phys;
    volatile uint8_t *msc_data; uint32_t msc_data_phys;
    uint32_t msc_tag;
    uint16_t msc_mps_in, msc_mps_out;
    uint8_t msc_ifnum;
    uint8_t msc_epin_addr, msc_epout_addr;

    xif_t    ifs[XIF_MAX];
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
    volatile uint8_t  *cfg;    uint32_t cfg_phys;

    uint32_t cmd_enq; uint8_t cmd_cycle;
    uint32_t ev_deq;  uint8_t ev_cycle;

    xslot_t sl[XSLOTS];
    int sl_count;
    int running;

    uint8_t  dstage[32];  /* 0 нет,1 OK,2 enable,3 addr,4 desc,5 to,6 bsr,7 eval */
    uint8_t  dcc[32];
    uint32_t last_cc;

    uint8_t  dbg_port;
    uint32_t dbg_ic[2];
    uint32_t dbg_sc[4];
    uint32_t dbg_ec[5];
    uint32_t dbg_portsc;
    xproto_t proto[XPROTO_MAX];
    int      proto_count;
} xhci_t;


static xhci_t ctl[XHCI_MAX];
static int ctl_count;
static uint32_t xhci_irq_hits;
static int xhci_irq_active;

static int      xhci_lines[16];
/* форвард-объявления: HID-блок определён ниже по файлу */
static void hid_post(xhci_t *x, xslot_t *s);
static int  hid_setup(xhci_t *x, xslot_t *s, xif_t *it, xep_t *ep);
static int  hid_event(xhci_t *x, uint32_t slot, uint32_t epid,
                      uint64_t param, uint32_t resid);
static int  msc_setup(xhci_t *x, xslot_t *s, xif_t *it);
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

static void capture_ctx(xhci_t *x, uint32_t port, xslot_t *s)
{
    uint32_t cs = ctxsz(x);
    volatile uint32_t *ic = (volatile uint32_t *)s->in_ctx;
    volatile uint32_t *sc = (volatile uint32_t *)(s->in_ctx + cs);
    volatile uint32_t *ec = (volatile uint32_t *)(s->in_ctx + cs * 2u);

    x->dbg_port = (uint8_t)port;
    x->dbg_ic[0] = ic[0];
    x->dbg_ic[1] = ic[1];
    for (int i = 0; i < 4; i++) x->dbg_sc[i] = sc[i];
    for (int i = 0; i < 5; i++) x->dbg_ec[i] = ec[i];
    x->dbg_portsc = rd(x->op + OP_PORTSC + (port - 1) * 0x10);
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
                return;

            wr(x->base + ecp, d | (1u << 24));

            for (int i = 0; i < 1000; i++) {
                if (!(rd(x->base + ecp) & (1u << 16)))
                    break;
                acpi_udelay(1000);
            }

            uint32_t s = rd(x->base + ecp + 4);
            s &= ~0x00001F1Fu;
            s |=  0xE0000000u;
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

    /* ВАЖНО: буфер дескриптора конфигурации */
    x->cfg = drv_dma_alloc(512, &x->cfg_phys);
    if (!x->cfg)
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

    wr(ir0 + 0x00, 0);
    wr(ir0 + 0x08, 1);
    wr64(ir0 + 0x10, (uint64_t)x->erst_phys);
    wr64(ir0 + 0x18, (uint64_t)x->ev_phys | 8u);

    wr64(x->op + OP_DCBAAP, (uint64_t)x->dcbaa_phys);
    wr64(x->op + OP_CRCR, (uint64_t)x->cmd_phys | 1u);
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

    wr(p, (sc & PORT_KEEP) | (1u << 4));

    for (int i = 0; i < 500; i++) {
        acpi_udelay(1000);
        if (!(rd(p) & (1u << 4)))
            break;
    }

    sc = rd(p);
    if (sc & (1u << 21))
        wr(p, (sc & PORT_KEEP) | (1u << 21));

    acpi_udelay(10000);

    return ((rd(p) >> 1) & 1u) ? 0 : -1;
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
    wr(x->db, 0);
}

static int ev_next(xhci_t *x, uint32_t *type, uint32_t *slot, uint32_t *epid,
                   uint32_t *cc, uint64_t *param, uint32_t *resid, uint32_t ms)
{
    volatile uint8_t *ir0 = x->rt + 0x20;
    uint32_t iters = ms * 100u;

    for (uint32_t i = 0; i < iters; i++) {
        volatile uint32_t *e = (volatile uint32_t *)(x->ev + x->ev_deq * 16);
        uint32_t ctrl = e[3];

        if ((ctrl & 1u) == x->ev_cycle) {
            *type  = (ctrl >> 10) & 0x3Fu;
            *slot  = (ctrl >> 24) & 0xFFu;
            *epid  = (ctrl >> 16) & 0xFFu;
            *cc    = (e[2] >> 24) & 0xFFu;
            *resid = e[2] & 0x00FFFFFFu;
            *param = (uint64_t)e[0] | ((uint64_t)e[1] << 32);

            x->ev_deq++;
            if (x->ev_deq >= 256) { x->ev_deq = 0; x->ev_cycle ^= 1; }

            BARRIER();
            wr64(ir0 + 0x18,
                 (uint64_t)x->ev_phys + x->ev_deq * 16 + 8u);

            /* HID обрабатываем сразу и продолжаем ждать своё событие */
            if (*type == T_XFER &&
                hid_event(x, *slot, *epid, *param, *resid))
                continue;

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
        uint32_t t, s, ep, c, rs;
        uint64_t p;

        if (ev_next(x, &t, &s, &ep, &c, &p, &rs, ms))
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

    ep0_push(s, sp, 8, TRB_TYPE(T_SETUP) | (1u << 6) | (3u << 16));
    ep0_push(s, buf_phys, len, TRB_TYPE(T_DATA) | (1u << 16));
    ep0_push(s, 0, 0, TRB_TYPE(T_STATUS) | (1u << 5));

    BARRIER();
    wr(x->db + s->slot_id * 4u, 1);

    uint32_t slot, cc;
    if (ev_wait(x, T_XFER, s->slot_id, &slot, &cc, 1000)) {
        x->last_cc = 0xFF;
        return -1;
    }
    x->last_cc = cc;
    if (cc != 1 && cc != 13)
        return -1;
    return 0;
}

static int ctrl_no_data(xhci_t *x, xslot_t *s, const uint8_t *setup)
{
    uint64_t sp = 0;
    for (int i = 0; i < 8; i++)
        sp |= (uint64_t)setup[i] << (8 * i);

    ep0_push(s, sp, 8, TRB_TYPE(T_SETUP) | (1u << 6));          /* TRT=0 */
    ep0_push(s, 0, 0, TRB_TYPE(T_STATUS) | (1u << 5) | (1u << 16));

    BARRIER();
    wr(x->db + s->slot_id * 4u, 1);

    uint32_t slot, cc;
    if (ev_wait(x, T_XFER, s->slot_id, &slot, &cc, 1000)) {
        x->last_cc = 0xFF;
        return -1;
    }
    x->last_cc = cc;
    return (cc == 1 || cc == 13) ? 0 : -1;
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

    ic[0] = 0;
    ic[1] = 3;                      /* Add A0 (Slot) | A1 (EP0) */

    volatile uint32_t *sc = (volatile uint32_t *)(s->in_ctx + cs);
    sc[0] = (speed << 20) | (1u << 26);
    sc[1] = (port << 16);
    sc[2] = 0;
    sc[3] = 0;

    volatile uint32_t *ec = (volatile uint32_t *)(s->in_ctx + cs * 2u);
    ec[0] = 0;
    ec[1] = (3u << 1) | (4u << 3) | (mps << 16);
    ec[2] = (uint32_t)(s->ep0_phys + s->ep0_enq * 16u) | s->ep0_cycle;
    ec[3] = 0;
    ec[4] = 8;

    BARRIER();
}

static int addr_dev_cmd(xhci_t *x, xslot_t *s, int bsr, uint32_t *cc_out)
{
    uint32_t ctrl = TRB_TYPE(T_ADDR_DEV) | (s->slot_id << 24);
    if (bsr)
        ctrl |= (1u << 9);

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
    ic[1] = 2;                      /* Add только A1 (EP0) */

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

    if (!x->desc)
        return -1;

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

    if (d[7]) {
        if (s->speed >= 4)
            s->mps0 = (uint16_t)(1u << d[7]);   /* 9 -> 512 */
        else
            s->mps0 = d[7];
    }
}

static int get_config_desc(xhci_t *x, xslot_t *s, uint32_t len)
{
    uint8_t setup[8] = { 0x80, 0x06, 0x00, 0x02, 0x00, 0x00,
                         (uint8_t)(len & 0xFF), (uint8_t)(len >> 8) };

    if (!x->cfg)
        return -1;

    for (uint32_t i = 0; i < 512; i++)
        ((volatile uint8_t *)x->cfg)[i] = 0;
    BARRIER();

    return ctrl_in(x, s, setup, x->cfg_phys, len);
}

static void parse_config(xhci_t *x, xslot_t *s, uint32_t len)
{
    volatile uint8_t *d = x->cfg;

    s->nifs    = 0;
    s->cfg_val = d[5];

    uint32_t off = d[0];
    if (off < 9)
        off = 9;

    xif_t *cur = 0;

    while (off + 2 <= len) {
        uint8_t bl = d[off];
        uint8_t bt = d[off + 1];

        if (bl < 2 || off + bl > len)
            break;

        if (bt == 4 && s->nifs < XIF_MAX) {
            cur        = &s->ifs[s->nifs++];
            cur->num   = d[off + 2];
            cur->cls   = d[off + 5];
            cur->sub   = d[off + 6];
            cur->proto = d[off + 7];
            cur->neps  = 0;
        } else if (bt == 5 && cur && cur->neps < XEP_MAX) {
            xep_t *e    = &cur->ep[cur->neps++];
            e->addr     = d[off + 2];
            e->attr     = d[off + 3] & 3u;
            e->mps      = (uint16_t)(d[off + 4] | ((uint16_t)d[off + 5] << 8)) & 0x7FFu;
            e->interval = d[off + 6];
            e->maxburst = 0;
        } else if (bt == 0x30 && cur && cur->neps) {
            /* SuperSpeed Endpoint Companion: byte 2 = bMaxBurst */
            cur->ep[cur->neps - 1].maxburst = d[off + 2];
        }

        off += bl;
    }
}

static int set_config(xhci_t *x, xslot_t *s, uint8_t val)
{
    uint8_t setup[8] = { 0x00, 0x09, val, 0x00, 0x00, 0x00, 0x00, 0x00 };
    return ctrl_no_data(x, s, setup);
}

/* ---------------- адресация устройства ---------------- */

static int enum_device(xhci_t *x, uint32_t port, uint32_t speed, xslot_t *s)
{
    uint32_t cs = ctxsz(x);
    int lsfs = (speed == 1 || speed == 2);
    uint32_t mps;

    switch (speed) {
    case 3:  mps = 64;  break;
    case 4:
    case 5:  mps = 512; break;
    default: mps = 8;   break;
    }

    s->out_ctx = drv_dma_alloc(cs * 32u, &s->out_phys);
    s->in_ctx  = drv_dma_alloc(4096, &s->in_phys);
    s->ep0     = drv_dma_alloc(4096, &s->ep0_phys);
    if (!s->out_ctx || !s->in_ctx || !s->ep0)
        return -1;

    s->ep0_enq   = 0;
    s->ep0_cycle = 1;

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
        /* шаг 1: слот без присвоения адреса */
        if (addr_dev_cmd(x, s, 1, &cc)) {
            mark(x, port, 6, (uint8_t)cc);
            capture_ctx(x, port, s);
            return -1;
        }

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

        build_input_ctx(x, s, port, speed, mps);
        if (addr_dev_cmd(x, s, 0, &cc)) {
            mark(x, port, 3, (uint8_t)cc);
            capture_ctx(x, port, s);
            return -1;
        }
    } else {
        /* high/super: MPS известен, один шаг с BSR=0 */
        if (addr_dev_cmd(x, s, 0, &cc)) {
            mark(x, port, 3, (uint8_t)cc);
            capture_ctx(x, port, s);
            return -1;
        }
    }

    mark(x, port, 1, 0);
    s->port  = (uint8_t)port;
    s->speed = (uint8_t)speed;
    s->mps0  = (uint16_t)mps;
    return 0;
}

/* ---------------- USB Mass Storage (BOT + SCSI) ---------------- */

typedef struct {
    xhci_t   *x;
    xslot_t  *s;
    uint32_t  blocks;
} msc_dev_t;

static msc_dev_t msc_dev[MSC_MAX];
static int      msc_stage;        /* 1 CBW, 2 data, 3 CSW, 4 sig, 5 tag, 6 status */
static uint32_t msc_fail_cc;
static uint32_t msc_fail_resid;
static uint8_t  msc_last_csw[13];
static int msc_count;

static void msc_lock(xhci_t *x)
{
    if (x->pci.irq < 16) irq_mask(x->pci.irq, 0);
}

static void msc_unlock(xhci_t *x)
{
    if (x->pci.irq < 16) irq_mask(x->pci.irq, 1);
}

static void msc_post(xhci_t *x, xslot_t *s, int in,
                     uint32_t buf_phys, uint32_t len)
{
    volatile uint8_t *ring = in ? s->msc_ring_in  : s->msc_ring_out;
    uint32_t enq           = in ? s->msc_enq_in   : s->msc_enq_out;
    uint8_t  cyc           = in ? s->msc_cyc_in   : s->msc_cyc_out;
    uint32_t dci           = in ? s->msc_dci_in   : s->msc_dci_out;

    volatile uint32_t *t = (volatile uint32_t *)(ring + enq * 16);
    t[0] = buf_phys;
    t[1] = 0;
    t[2] = len;
    t[3] = TRB_TYPE(T_NORMAL) | (1u << 5) | cyc;

    enq++;
    if (enq >= MSC_RING_TRBS) {
        volatile uint32_t *lk =
            (volatile uint32_t *)(ring + MSC_RING_TRBS * 16);
        lk[3] = TRB_TYPE(T_LINK) | (1u << 1) | cyc;
        enq = 0;
        cyc ^= 1;
    }

    if (in) { s->msc_enq_in = enq;  s->msc_cyc_in = cyc; }
    else    { s->msc_enq_out = enq; s->msc_cyc_out = cyc; }

    BARRIER();
    wr(x->db + s->slot_id * 4u, dci);
}


static int msc_wait(xhci_t *x, xslot_t *s, uint32_t dci, uint32_t *resid)
{
    for (int g = 0; g < 64; g++) {
        uint32_t t, sl, ep, cc, rs;
        uint64_t p;

        if (ev_next(x, &t, &sl, &ep, &cc, &p, &rs, 3000)) {
            x->last_cc = 0xFF;              /* таймаут */
            return -1;
        }
        if (t != T_XFER || sl != s->slot_id || ep != dci)
            continue;

        x->last_cc = cc;
        if (cc != 1 && cc != 13)
            return -1;
        if (resid) *resid = rs;
        return 0;
    }
    x->last_cc = 0xFE;                      /* слишком много чужих событий */
    return -1;
}

static uint8_t msc_ccs[4];      /* cc по стадиям: 1 CBW, 2 data, 3 CSW */
static uint32_t msc_got;

static int bot_xfer(xhci_t *x, xslot_t *s, const uint8_t *cdb, uint8_t cdblen,
                    int in, uint32_t len, void *buf)
{
    volatile uint8_t *c = s->msc_cbw;
    for (int i = 0; i < 31; i++) c[i] = 0;

    uint32_t tag = ++s->msc_tag;
    c[0] = 0x55; c[1] = 0x53; c[2] = 0x42; c[3] = 0x43;   /* USBC */
    c[4] = (uint8_t)tag;         c[5] = (uint8_t)(tag >> 8);
    c[6] = (uint8_t)(tag >> 16); c[7] = (uint8_t)(tag >> 24);
    c[8]  = (uint8_t)len;         c[9]  = (uint8_t)(len >> 8);
    c[10] = (uint8_t)(len >> 16); c[11] = (uint8_t)(len >> 24);
    c[12] = in ? 0x80 : 0x00;
    c[13] = 0;
    c[14] = cdblen;
    for (int i = 0; i < cdblen && i < 16; i++) c[15 + i] = cdb[i];

    for (int i = 0; i < 13; i++) s->msc_csw[i] = 0;
    BARRIER();

    uint32_t resid = 0;
    msc_fail_cc = 0;
    msc_fail_resid = 0;
    msc_got = 0;
    msc_ccs[1] = msc_ccs[2] = msc_ccs[3] = 0;

    /* ===== 1. CBW: OUT, ровно 31, ждём завершения ===== */
    msc_stage = 1;
    msc_post(x, s, 0, s->msc_cbw_phys, 31);
    if (msc_wait(x, s, s->msc_dci_out, &resid)) {
        msc_ccs[1] = (uint8_t)x->last_cc;
        msc_fail_cc = x->last_cc;
        msc_fail_resid = resid;
        return -1;
    }
    msc_ccs[1] = (uint8_t)x->last_cc;

    /* ===== 2. data: ТОЧНАЯ длина, ждём завершения ===== */
    if (len) {
        msc_stage = 2;
        if (in) {
            msc_post(x, s, 1, s->msc_data_phys, len);
            if (msc_wait(x, s, s->msc_dci_in, &resid)) {
                msc_ccs[2] = (uint8_t)x->last_cc;
                msc_fail_cc = x->last_cc;
                msc_fail_resid = resid;
                return -1;
            }
            msc_ccs[2] = (uint8_t)x->last_cc;

            uint32_t got = len - resid;
            if (got > len)
                got = len;
            msc_got = got;

            if (buf)
                for (uint32_t i = 0; i < got; i++)
                    ((uint8_t *)buf)[i] = s->msc_data[i];
        } else {
            for (uint32_t i = 0; i < len; i++)
                s->msc_data[i] = ((const uint8_t *)buf)[i];
            BARRIER();

            msc_post(x, s, 0, s->msc_data_phys, len);
            if (msc_wait(x, s, s->msc_dci_out, &resid)) {
                msc_ccs[2] = (uint8_t)x->last_cc;
                msc_fail_cc = x->last_cc;
                msc_fail_resid = resid;
                return -1;
            }
            msc_ccs[2] = (uint8_t)x->last_cc;
        }
    }

    /* ===== 3. CSW: IN, ровно 13, только после data ===== */
    msc_stage = 3;
    msc_post(x, s, 1, s->msc_csw_phys, 13);
    if (msc_wait(x, s, s->msc_dci_in, &resid)) {
        /* один повтор: перезаказать CSW */
        msc_post(x, s, 1, s->msc_csw_phys, 13);
        if (msc_wait(x, s, s->msc_dci_in, &resid)) {
            msc_ccs[3] = (uint8_t)x->last_cc;
            msc_fail_cc = x->last_cc;
            msc_fail_resid = resid;
            return -1;
        }
    }
    msc_ccs[3] = (uint8_t)x->last_cc;

    volatile uint8_t *r = s->msc_csw;
    for (int i = 0; i < 13; i++) msc_last_csw[i] = r[i];

    msc_stage = 4;
    if (r[0] != 0x55 || r[1] != 0x53 || r[2] != 0x42 || r[3] != 0x53)
        return -1;

    msc_stage = 5;
    uint32_t rtag = (uint32_t)r[4] | ((uint32_t)r[5] << 8) |
                    ((uint32_t)r[6] << 16) | ((uint32_t)r[7] << 24);
    if (rtag != tag)
        return -1;

    msc_stage = 6;
    msc_fail_resid = (uint32_t)r[8] | ((uint32_t)r[9] << 8) |
                     ((uint32_t)r[10] << 16) | ((uint32_t)r[11] << 24);
    return (r[12] == 0) ? 0 : -1;
}

static int msc_reset_ep(xhci_t *x, xslot_t *s, uint32_t dci)
{
    uint32_t slot, cc;

    cmd_submit(x, 0, 0, TRB_TYPE(T_RESET_EP) |
               (s->slot_id << 24) | (dci << 16));
    if (ev_wait(x, T_CMD_DONE, s->slot_id, &slot, &cc, 1000))
        return -1;

    uint32_t enq, phys; uint8_t cyc;
    if (dci == s->msc_dci_in) {
        enq = s->msc_enq_in;  cyc = s->msc_cyc_in;  phys = s->msc_ring_in_phys;
    } else {
        enq = s->msc_enq_out; cyc = s->msc_cyc_out; phys = s->msc_ring_out_phys;
    }

    uint64_t deq = (uint64_t)(phys + enq * 16u) | (uint64_t)cyc;
    cmd_submit(x, deq, 0, TRB_TYPE(T_SET_DEQ) |
               (s->slot_id << 24) | (dci << 16));
    if (ev_wait(x, T_CMD_DONE, s->slot_id, &slot, &cc, 1000))
        return -1;

    return (cc == 1) ? 0 : -1;
}

static void msc_bot_reset(msc_dev_t *d)
{
    xhci_t *x = d->x;
    xslot_t *s = d->s;

    uint8_t rst[8] = { 0x21, 0xFF, 0, 0, s->msc_ifnum, 0, 0, 0 };
    (void)ctrl_no_data(x, s, rst);

    uint8_t ci[8] = { 0x02, 0x01, 0, 0, s->msc_epin_addr,  0, 0, 0 };
    uint8_t co[8] = { 0x02, 0x01, 0, 0, s->msc_epout_addr, 0, 0, 0 };
    (void)ctrl_no_data(x, s, ci);
    (void)ctrl_no_data(x, s, co);

    (void)msc_reset_ep(x, s, s->msc_dci_in);
    (void)msc_reset_ep(x, s, s->msc_dci_out);
}

static int msc_cmd(msc_dev_t *d, const uint8_t *cdb, uint8_t cdblen,
                   int in, uint32_t len, void *buf)
{
    if (bot_xfer(d->x, d->s, cdb, cdblen, in, len, buf) == 0)
        return 0;

    msc_bot_reset(d);

    return bot_xfer(d->x, d->s, cdb, cdblen, in, len, buf);
}


static int msc_rd(void *ctx, uint32_t lba, uint32_t n, void *buf)
{
    msc_dev_t *d = (msc_dev_t *)ctx;
    uint8_t *p = (uint8_t *)buf;

    msc_lock(d->x);
    while (n) {
        uint32_t k = n > MSC_CHUNK ? MSC_CHUNK : n;
        uint8_t cdb[10] = {
            0x28, 0,
            (uint8_t)(lba >> 24), (uint8_t)(lba >> 16),
            (uint8_t)(lba >> 8),  (uint8_t)lba,
            0, (uint8_t)(k >> 8), (uint8_t)k, 0
        };
        if (msc_cmd(d, cdb, 10, 1, k*512u, p)) {
            msc_unlock(d->x);
            return -1;
        }
        p += k * 512u; lba += k; n -= k;
    }
    msc_unlock(d->x);
    return 0;
}

static int msc_wr(void *ctx, uint32_t lba, uint32_t n, const void *buf)
{
    msc_dev_t *d = (msc_dev_t *)ctx;
    const uint8_t *p = (const uint8_t *)buf;

    msc_lock(d->x);
    while (n) {
        uint32_t k = n > MSC_CHUNK ? MSC_CHUNK : n;
        uint8_t cdb[10] = {
            0x2A, 0,
            (uint8_t)(lba >> 24), (uint8_t)(lba >> 16),
            (uint8_t)(lba >> 8),  (uint8_t)lba,
            0, (uint8_t)(k >> 8), (uint8_t)k, 0
        };
        if (msc_cmd(d, cdb, 10, 0, k*512u, (void*)p)) {
            msc_unlock(d->x);
            return -1;
        }
        p += k * 512u; lba += k; n -= k;
    }
    msc_unlock(d->x);
    return 0;
}

static int msc_setup(xhci_t *x, xslot_t *s, xif_t *it)
{
    xep_t *ein = 0, *eout = 0;
    for (int i = 0; i < it->neps; i++) {
        if (it->ep[i].attr != 2) continue;
        if (it->ep[i].addr & 0x80) ein  = &it->ep[i];
        else                       eout = &it->ep[i];
    }
    if (!ein || !eout) return -1;
    if (msc_count >= MSC_MAX) return -1;

    uint32_t cs   = ctxsz(x);
    uint32_t din  = 2u * (ein->addr  & 0x0Fu) + 1u;
    uint32_t dout = 2u * (eout->addr & 0x0Fu);
    uint32_t maxd = din > dout ? din : dout;

    s->msc_ring_in  = drv_dma_alloc(4096, &s->msc_ring_in_phys);
    s->msc_ring_out = drv_dma_alloc(4096, &s->msc_ring_out_phys);
    s->msc_cbw  = drv_dma_alloc(4096, &s->msc_cbw_phys);
    s->msc_csw  = drv_dma_alloc(4096, &s->msc_csw_phys);
    s->msc_data = drv_dma_alloc(MSC_CHUNK * 512u, &s->msc_data_phys);
    if (!s->msc_ring_in || !s->msc_ring_out ||
        !s->msc_cbw || !s->msc_csw || !s->msc_data)
        return -1;

    s->msc_dci_in  = din;
    s->msc_dci_out = dout;
    s->msc_mps_in  = ein->mps;
    s->msc_mps_out = eout->mps;
    s->msc_enq_in = s->msc_enq_out = 0;
    s->msc_cyc_in = s->msc_cyc_out = 1;
    s->msc_ifnum      = it->num;
    s->msc_epin_addr  = ein->addr;
    s->msc_epout_addr = eout->addr;
    s->msc_tag = 0;

    volatile uint32_t *li =
        (volatile uint32_t *)(s->msc_ring_in + MSC_RING_TRBS * 16);
    li[0] = s->msc_ring_in_phys; li[1] = 0; li[2] = 0;
    li[3] = TRB_TYPE(T_LINK) | (1u << 1) | 1u;

    volatile uint32_t *lo =
        (volatile uint32_t *)(s->msc_ring_out + MSC_RING_TRBS * 16);
    lo[0] = s->msc_ring_out_phys; lo[1] = 0; lo[2] = 0;
    lo[3] = TRB_TYPE(T_LINK) | (1u << 1) | 1u;

    /* Input Context: Slot + оба bulk-эндпоинта */
    volatile uint32_t *ic = (volatile uint32_t *)s->in_ctx;
    uint32_t total = (cs / 4u) * (maxd + 2u);
    for (uint32_t i = 0; i < total; i++) ic[i] = 0;
    ic[0] = 0;
    ic[1] = (1u << 0) | (1u << din) | (1u << dout);

    volatile uint32_t *sc = (volatile uint32_t *)(s->in_ctx + cs);
    sc[0] = ((uint32_t)s->speed << 20) | (maxd << 26);
    sc[1] = ((uint32_t)s->port << 16);

    volatile uint32_t *ei =
        (volatile uint32_t *)(s->in_ctx + cs * (din + 1u));
    ei[0] = 0;
    ei[1] = (3u << 1) | (5u << 3) | ((uint32_t)ein->mps << 16);   /* Bulk IN,  MaxBurst=0 */
    ei[2] = s->msc_ring_in_phys | 1u;
    ei[3] = 0;
    ei[4] = ein->mps;

    volatile uint32_t *eo =
        (volatile uint32_t *)(s->in_ctx + cs * (dout + 1u));
    eo[0] = 0;
    eo[1] = (3u << 1) | (1u << 3) | ((uint32_t)eout->mps << 16);  /* Bulk OUT, MaxBurst=0 */
    eo[2] = s->msc_ring_out_phys | 1u;
    eo[3] = 0;
    eo[4] = eout->mps;
    BARRIER();

    cmd_submit(x, (uint64_t)s->in_phys, 0,
               TRB_TYPE(T_CONFIG_EP) | (s->slot_id << 24));

    uint32_t slot, cc;
    if (ev_wait(x, T_CMD_DONE, s->slot_id, &slot, &cc, 2000)) {
        kprintf("msc: config ep timeout\n");
        return -1;
    }
    if (cc != 1) {
        kprintf("msc: config ep cc=%u\n", cc);
        return -1;
    }

    s->msc = 1;

    volatile uint32_t *oi = (volatile uint32_t *)(s->out_ctx + cs * din);
    volatile uint32_t *oo = (volatile uint32_t *)(s->out_ctx + cs * dout);
    kprintf("msc: dci %u/%u mps %u/%u burst %u/%u ep %u/%u\n",
            din, dout, ein->mps, eout->mps,
            ein->maxburst, eout->maxburst,
            (uint32_t)(oi[0] & 7u), (uint32_t)(oo[0] & 7u));

    /* Bulk-Only Mass Storage Reset */
    uint8_t rst[8] = { 0x21, 0xFF, 0x00, 0x00, it->num, 0x00, 0x00, 0x00 };
    (void)ctrl_no_data(x, s, rst);

    /* CLEAR_FEATURE(ENDPOINT_HALT) на обоих концах */
    uint8_t ci[8] = { 0x02, 0x01, 0x00, 0x00, ein->addr,  0x00, 0x00, 0x00 };
    uint8_t co[8] = { 0x02, 0x01, 0x00, 0x00, eout->addr, 0x00, 0x00, 0x00 };
    (void)ctrl_no_data(x, s, ci);
    (void)ctrl_no_data(x, s, co);

    /* INQUIRY с восстановлением: до 3 попыток */
    uint8_t inq[36];
    uint8_t cdb_inq[6] = { 0x12, 0, 0, 0, 36, 0 };
    int inq_ok = 0;

    for (int attempt = 0; attempt < 3 && !inq_ok; attempt++) {
        if (bot_xfer(x, s, cdb_inq, 6, 1, 36, inq) == 0) {
            inq_ok = 1;
            kprintf("msc: portsc=%08x epin=%u epout=%u\n",
                rd(x->op + OP_PORTSC + (s->port - 1) * 0x10),
                (uint32_t)(oi[0] & 7u), (uint32_t)(oo[0] & 7u));
            break;
        }
        /* грязное состояние BOT: полный сброс протокола */
        (void)ctrl_no_data(x, s, rst);
        (void)ctrl_no_data(x, s, ci);
        (void)ctrl_no_data(x, s, co);
        acpi_udelay(50000);
    }

    if (!inq_ok) {
        kprintf("msc: INQUIRY fail st%d cc%u resid%u\n",
                msc_stage, msc_fail_cc, msc_fail_resid);
        kprintf("msc: trace %u/%u/%u got=%u\n",
                msc_ccs[1], msc_ccs[2], msc_ccs[3], msc_got);
        return -1;
    }

    /* TEST UNIT READY — до 10 попыток */
    uint8_t cdb_tur[6] = { 0, 0, 0, 0, 0, 0 };
    int ready = 0;
    for (int i = 0; i < 10; i++) {
        if (bot_xfer(x, s, cdb_tur, 6, 0, 0, 0) == 0) { ready = 1; break; }
        acpi_udelay(100000);
    }
    if (!ready) {
        kprintf("msc: unit not ready\n");
        return -1;
    }

    /* READ CAPACITY(10) */
    uint8_t cap[8];
    uint8_t cdb_cap[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    if (bot_xfer(x, s, cdb_cap, 10, 1, 8, cap)) {
        kprintf("msc: READ CAPACITY failed\n");
        return -1;
    }

    uint32_t last = ((uint32_t)cap[0] << 24) | ((uint32_t)cap[1] << 16) |
                    ((uint32_t)cap[2] << 8)  |  (uint32_t)cap[3];
    uint32_t bsz  = ((uint32_t)cap[4] << 24) | ((uint32_t)cap[5] << 16) |
                    ((uint32_t)cap[6] << 8)  |  (uint32_t)cap[7];

    if (bsz != 512) {
        kprintf("msc: block size %u unsupported\n", bsz);
        return -1;
    }

    msc_dev_t *d = &msc_dev[msc_count];
    d->x = x; d->s = s; d->blocks = last + 1u;

    block_dev_t bd;
    memset(&bd, 0, sizeof(bd));
    bd.name[0] = 'u'; bd.name[1] = 's'; bd.name[2] = 'b';
    bd.name[3] = (char)('0' + msc_count);
    bd.name[4] = 0;
    bd.block_size = 512;
    bd.blocks     = d->blocks;
    bd.read       = msc_rd;
    bd.write      = msc_wr;
    bd.ctx        = d;
    bd.removable  = 1;

    if (block_register(&bd) < 0)
        return -1;

    msc_count++;
    return 0;
}

void usb_msc_selftest(void)
{
    if (!msc_count) {
        kprintf("msc: no devices\n");
        return;
    }

    static uint8_t buf[512];

    for (int i = 0; i < msc_count; i++) {
        int idx = block_count() - msc_count + i;

        if (block_read(idx, 2048, 1, buf)) {
            kprintf("msc: dev%d read LBA2048 FAIL\n", idx);
            continue;
        }

        int magic = (buf[0] == 'K' && buf[1] == 'e' &&
                     buf[2] == 'r' && buf[3] == 'F' &&
                     buf[4] == 'S' && buf[5] == '0');

        kprintf("msc: dev%d LBA2048 %s\n", idx,
                magic ? "KerFS magic OK" : "no KerFS");
    }
}

static void probe_devices(xhci_t *x)
{
    for (uint32_t p = 1; p <= x->max_ports; p++) {
        uint32_t sc = rd(x->op + OP_PORTSC + (p - 1) * 0x10);

        if (!(sc & 1u))
            continue;
        if (!((sc >> 1) & 1u))
            continue;
        if (x->sl_count >= XSLOTS)
            break;

        xslot_t *s = &x->sl[x->sl_count];
        uint32_t speed = (sc >> 10) & 0xFu;

        int have2 = 0, usb2 = 0;
        for (int i = 0; i < x->proto_count; i++) {
            if (x->proto[i].major != 2) continue;
            have2 = 1;
            if (p >= x->proto[i].base &&
                p < (uint32_t)x->proto[i].base + x->proto[i].count)
                usb2 = 1;
        }
        if (have2 && speed <= 2 && !usb2)
            kprintf("xhci%d: p%u LS/FS on USB3-only port\n",
                    (int)(x - ctl), p);
        if (have2 && speed >= 3 && usb2)
            kprintf("xhci%d: p%u HS/SS on USB2 port\n",
                    (int)(x - ctl), p);

        if (enum_device(x, p, speed, s))
            continue;

        if (get_desc_bytes(x, s, 18)) {
            mark(x, p, 4, (uint8_t)x->last_cc);
        } else {
            parse_dev_desc(x, s);

            if (get_config_desc(x, s, 9) == 0) {
                volatile uint8_t *c = x->cfg;
                uint32_t tlen = (uint32_t)c[2] | ((uint32_t)c[3] << 8);

                if (tlen > 512)
                    tlen = 512;

                if (tlen >= 9 && get_config_desc(x, s, tlen) == 0) {
                    parse_config(x, s, tlen);
                    if (s->cfg_val) {
                        (void)set_config(x, s, s->cfg_val);
                        if (s->nifs) {
                            xif_t *it = &s->ifs[0];
                            if (it->cls == 3) {
                                for (int e = 0; e < it->neps; e++) {
                                    if (it->ep[e].attr == 3 &&
                                        (it->ep[e].addr & 0x80)) {
                                        if (hid_setup(x, s, it, &it->ep[e])) {
                                            s->hid = 0;
                                            kprintf("xhci: p%u hid ep FAIL\n", p);
                                        }
                                        break;
                                    }
                                }
                            } else if (it->cls == 8 && it->sub == 6 &&
                                    it->proto == 0x50) {
                                if (msc_setup(x, s, it))
                                    kprintf("xhci: p%u msc FAIL\n", p);
                            }
                        }
                    }
                }
            }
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



/* ---------------- HID ---------------- */
static int usb_kbd_reports;
static const uint16_t hid2set1[96] = {
    /* 0x04 a..z */
    0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,
    0x25,0x26,0x32,0x31,0x18,0x19,0x10,0x13,0x1F,0x14,
    0x16,0x2F,0x11,0x2D,0x15,0x2C,
    /* 0x1E 1..0 */
    0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,
    /* 0x28 */
    0x1C,0x01,0x0E,0x0F,0x39,0x0C,0x0D,0x1A,0x1B,0x2B,
    0x00,      /* 0x32 non-US */
    0x27,0x28,0x29,0x33,0x34,0x35,
    0x3A,      /* 0x39 caps */
    0x3B,0x3C,0x3D,0x3E,0x3F,0x40,0x41,0x42,0x43,0x44,
    0x57,0x58, /* F11 F12 */
    0x00,0x46,0x00,                 /* PrtSc ScrLk Pause */
    0xE052,0xE047,0xE049,0xE053,0xE04F,0xE051,   /* Ins Home PgUp Del End PgDn */
    0xE04D,0xE04B,0xE050,0xE048,                  /* Right Left Down Up */
    0x45,      /* NumLock */
    0xE035,0x37,0x4A,0x4E,0xE01C,                  /* Kp/ Kp* Kp- Kp+ KpEnter */
    0x4F,0x50,0x51,0x4B,0x4C,0x4D,0x47,0x48,0x49,0x52,0x53  /* Kp1..Kp0 Kp. */
};

static uint16_t hid_usage_to_set1(uint8_t u)
{
    if (u < 0x04 || u > 0x63)
        return 0;
    return hid2set1[u - 0x04];
}

static void feed_key(uint16_t v, int release)
{
    if (!v)
        return;
    uint8_t code = (uint8_t)(v & 0xFF);
    if (v & 0xE000u)
        kbd_feed(0xE0);
    kbd_feed(release ? (uint8_t)(code | 0x80u) : code);
}


static uint8_t  rep_usage;
static uint8_t  rep_on;
static uint32_t rep_start;
static uint32_t rep_wait;

#define PM_MASK 0x00FFFFFFu

static uint32_t pm_now(void)
{
    return acpi_pmtmr() & PM_MASK;
}

static uint32_t ms_ticks(uint32_t ms)
{
    return (ms * 3580u) & PM_MASK;   /* PM Timer = 3.579545 MHz */
}

static void hid_repeat(void)
{
    if (!rep_on || !rep_usage)
        return;

    uint32_t now = pm_now();
    if (((now - rep_start) & PM_MASK) < rep_wait)
        return;

    feed_key(hid_usage_to_set1(rep_usage), 0);
    rep_start = now;
    rep_wait  = ms_ticks(35);        /* ~28 символов в секунду */
}

static void hid_kbd_report(xslot_t *s, const uint8_t *r)
{
    usb_kbd_reports++;

    static const uint16_t modmap[8] = {
        0x1D, 0x2A, 0x38, 0, 0xE01D, 0x36, 0xE038, 0
    };

    uint8_t mod = r[0];
    for (int b = 0; b < 8; b++) {
        uint8_t bit = (uint8_t)(1 << b);
        int now = (mod & bit) != 0;
        int was = (s->kbd_prev_mod & bit) != 0;
        if (now != was && modmap[b])
            feed_key(modmap[b], !now);
    }
    s->kbd_prev_mod = mod;

    /* отжатия */
    for (int i = 0; i < 6; i++) {
        uint8_t k = s->kbd_prev[i];
        if (k < 4) continue;
        int innew = 0;
        for (int j = 0; j < 6; j++) if (r[2 + j] == k) innew = 1;
        if (!innew) feed_key(hid_usage_to_set1(k), 1);
    }

    /* нажатия */
    for (int i = 0; i < 6; i++) {
        uint8_t k = r[2 + i];
        if (k < 4) continue;
        int inold = 0;
        for (int j = 0; j < 6; j++) if (s->kbd_prev[j] == k) inold = 1;
        if (!inold) {
            feed_key(hid_usage_to_set1(k), 0);
            rep_usage = k;
            rep_on    = 1;
            rep_start = pm_now();
            rep_wait  = ms_ticks(400);   /* пауза перед первым повтором */
        }
    }

    for (int i = 0; i < 6; i++)
        s->kbd_prev[i] = r[2 + i];

    /* удерживаемая клавиша отпущена — повтор выключаем */
    if (rep_on) {
        int still = 0;
        for (int j = 0; j < 6; j++)
            if (r[2 + j] == rep_usage) still = 1;
        if (!still) { rep_on = 0; rep_usage = 0; }
    }
}

static void hid_mouse_report(xslot_t *s, const uint8_t *r)
{
    (void)s;
    int32_t dx = (int32_t)(int8_t)r[1];
    int32_t dy = (int32_t)(int8_t)r[2];
    mouse_feed(dx, dy, (uint32_t)(r[0] & 7u));
}

static void hid_post(xhci_t *x, xslot_t *s)
{
    uint32_t idx = s->hid_enq;

    volatile uint32_t *t = (volatile uint32_t *)(s->hid_ring + idx * 16);
    t[0] = s->hid_buf_phys + idx * 16;
    t[1] = 0;
    t[2] = 16;
    t[3] = TRB_TYPE(T_NORMAL) | (1u << 5) | s->hid_cycle;   /* Normal + IOC */

    s->hid_enq = idx + 1;
    if (s->hid_enq >= HID_RING_TRBS) {
        volatile uint32_t *lk =
            (volatile uint32_t *)(s->hid_ring + HID_RING_TRBS * 16);
        lk[3] = TRB_TYPE(T_LINK) | (1u << 1) | s->hid_cycle;
        s->hid_enq = 0;
        s->hid_cycle ^= 1;
    }

    BARRIER();
    wr(x->db + s->slot_id * 4u, s->hid_dci);
}

static int hid_setup(xhci_t *x, xslot_t *s, xif_t *it, xep_t *ep)
{
    s->hid         = 0;
    s->hid_ok      = 0;
    s->hid_cc      = 0;
    s->hid_epstate = 0xFF;

    /* SET_PROTOCOL = boot */
    uint8_t sp[8] = { 0x21, 0x0B, 0x00, 0x00, it->num, 0x00, 0x00, 0x00 };
    (void)ctrl_no_data(x, s, sp);

    uint32_t cs  = ctxsz(x);
    uint32_t dci = 2u * (ep->addr & 0x0Fu) + ((ep->addr & 0x80u) ? 1u : 0u);

    s->hid_ring = drv_dma_alloc(4096, &s->hid_ring_phys);
    s->hid_buf  = drv_dma_alloc(4096, &s->hid_buf_phys);
    if (!s->hid_ring || !s->hid_buf) {
        s->hid_cc = 0xFE;
        return -1;
    }

    s->hid_dci   = dci;
    s->hid_mps   = ep->mps;
    s->hid_enq   = 0;
    s->hid_cycle = 1;

    volatile uint32_t *lk =
        (volatile uint32_t *)(s->hid_ring + HID_RING_TRBS * 16);
    lk[0] = s->hid_ring_phys;
    lk[1] = 0;
    lk[2] = 0;
    lk[3] = TRB_TYPE(T_LINK) | (1u << 1) | 1u;

    /* Input Context: entry 0 = control, 1 = slot, (dci+1) = endpoint */
    volatile uint32_t *ic = (volatile uint32_t *)s->in_ctx;
    uint32_t total = (cs / 4u) * (dci + 2u);
    for (uint32_t i = 0; i < total; i++)
        ic[i] = 0;
    ic[0] = 0;
    ic[1] = (1u << 0) | (1u << dci);

    volatile uint32_t *sc = (volatile uint32_t *)(s->in_ctx + cs);
    sc[0] = ((uint32_t)s->speed << 20) | (dci << 26);
    sc[1] = ((uint32_t)s->port << 16);

    volatile uint32_t *ec =
        (volatile uint32_t *)(s->in_ctx + cs * (dci + 1u));
    ec[0] = 3u << 16;                                    /* Interval */
    ec[1] = (3u << 1) | (7u << 3) | ((uint32_t)ep->mps << 16);
    ec[2] = s->hid_ring_phys | 1u;                       /* dequeue, DCS=1 */
    ec[3] = 0;
    ec[4] = ep->mps;                                     /* Avg TRB Length */
    BARRIER();

    cmd_submit(x, (uint64_t)s->in_phys, 0,
               TRB_TYPE(T_CONFIG_EP) | (s->slot_id << 24));

    uint32_t slot, cc;
    if (ev_wait(x, T_CMD_DONE, s->slot_id, &slot, &cc, 2000)) {
        s->hid_cc = 0xFF;                                /* таймаут */
        return -1;
    }

    s->hid_cc = (uint8_t)cc;                             /* пишем ВСЕГДА */
    if (cc != 1)
        return -1;

    /* контрольная проверка: endpoint обязан быть Running */
    volatile uint32_t *oep = (volatile uint32_t *)(s->out_ctx + cs * dci);
    s->hid_epstate = (uint8_t)(oep[0] & 7u);

    hid_post(x, s);
    hid_post(x, s);
    hid_post(x, s);

    s->hid    = (it->proto == 2) ? 2 : 1;
    s->hid_ok = 1;
    return 0;
}

static int hid_event(xhci_t *x, uint32_t slot, uint32_t epid,
                     uint64_t param, uint32_t resid)
{
    xslot_t *s = 0;
    for (int j = 0; j < x->sl_count; j++)
        if (x->sl[j].slot_id == slot) { s = &x->sl[j]; break; }

    if (!s || !s->hid || epid != s->hid_dci)
        return 0;

    uint32_t idx = (uint32_t)((param - s->hid_ring_phys) / 16u);
    if (idx >= HID_RING_TRBS)
        return 0;

    const volatile uint8_t *r = s->hid_buf + idx * 16;
    uint32_t got = 16u - resid;

    if (s->hid == 1 && got >= 8) {
        uint8_t tmp[8];
        for (int b = 0; b < 8; b++) tmp[b] = r[b];
        hid_kbd_report(s, tmp);
    } else if (s->hid == 2 && got >= 3) {
        uint8_t tmp[4];
        for (int b = 0; b < 4; b++) tmp[b] = r[b];
        hid_mouse_report(s, tmp);
    }

    hid_post(x, s);
    return 1;
}

static void xhci_drain(xhci_t *x)
{
    for (;;) {
        volatile uint32_t *e = (volatile uint32_t *)(x->ev + x->ev_deq * 16);
        uint32_t ctrl = e[3];

        if ((ctrl & 1u) != x->ev_cycle)
            break;

        uint32_t type  = (ctrl >> 10) & 0x3Fu;
        uint32_t slot  = (ctrl >> 24) & 0xFFu;
        uint32_t epid  = (ctrl >> 16) & 0xFFu;
        uint64_t param = (uint64_t)e[0] | ((uint64_t)e[1] << 32);
        uint32_t resid = e[2] & 0x00FFFFFFu;

        x->ev_deq++;
        if (x->ev_deq >= 256) { x->ev_deq = 0; x->ev_cycle ^= 1; }
        BARRIER();
        wr64(x->rt + 0x20 + 0x18,
             (uint64_t)x->ev_phys + x->ev_deq * 16 + 8u);

        if (type == T_XFER)
            hid_event(x, slot, epid, param, resid);
    }
}

void xhci_hid_poll(void)
{
    uint32_t f;
    __asm__ volatile ("pushfl; popl %0; cli" : "=r"(f));

    hid_repeat();

    if (!xhci_irq_active) {
        for (int i = 0; i < ctl_count; i++)
            if (ctl[i].running)
                xhci_drain(&ctl[i]);
    }

    __asm__ volatile ("pushl %0; popfl" : : "r"(f) : "memory");
}

int xhci_irq_enabled(void)
{
    return xhci_irq_active;
}

static void xhci_irq_handler(void)
{
    xhci_irq_hits++;

    for (int i = 0; i < ctl_count; i++) {
        xhci_t *x = &ctl[i];
        if (!x->running)
            continue;

        uint32_t sts = rd(x->op + OP_USBSTS);
        if (sts & (1u << 3))                 /* EINT */
            wr(x->op + OP_USBSTS, (1u << 3));

        xhci_drain(x);

        volatile uint8_t *ir0 = x->rt + 0x20;
        wr(ir0 + 0x00, rd(ir0 + 0x00) | 1u); /* IMAN.IP = 1 (сброс), IE сохраняем */
    }
}

static void xhci_irq_enable(void)
{
    for (int i = 0; i < ctl_count; i++) {
        xhci_t *x = &ctl[i];
        if (!x->running)
            continue;

        volatile uint8_t *ir0 = x->rt + 0x20;
        wr(ir0 + 0x04, 0);                   /* IMOD = 0 */
        wr(ir0 + 0x00, 2u);                  /* IMAN: IE=1 */

        uint32_t c = rd(x->op + OP_USBCMD);
        wr(x->op + OP_USBCMD, c | CMD_INTE);

        uint8_t line = x->pci.irq;
        if (line < 16 && !xhci_lines[line]) {
            if (irq_install(line, xhci_irq_handler) == 0) {
                xhci_lines[line] = 1;
                xhci_irq_active  = 1;
            }
        }
    }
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
    xhci_irq_enable();
}
uint32_t xhci_irq_count(void)
{
    return xhci_irq_hits;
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
            if (!s->vid && !s->pid)
                continue;

            kprintf("  p%u %04x:%04x c%02x m%u",
                    s->port, s->vid, s->pid, s->cls, s->mps0);

            if (s->nifs) {
                xif_t *it = &s->ifs[0];
                kprintf(" i%02x.%02x.%02x", it->cls, it->sub, it->proto);
                if (it->neps)
                    kprintf(" e%02x%c%u",
                            it->ep[0].addr,
                            "csbi"[it->ep[0].attr & 3u],
                            it->ep[0].mps);
            }
            if (s->nifs && s->ifs[0].cls == 3){
                kprintf(" hid=%s cc%u ep%u",
                        s->hid_ok ? "ok" : "FAIL",
                        s->hid_cc, s->hid_epstate);
                for (int i = 0; i < x->proto_count; i++)
                    kprintf("  proto USB%u ports %u-%u\n",
                    x->proto[i].major, x->proto[i].base,
                    x->proto[i].base + x->proto[i].count - 1);
                }
            kprintf("\n");
        }

        for (uint32_t p = 1; p <= x->max_ports && p <= 32; p++) {
            uint8_t st = x->dstage[p - 1];
            if (st == 0 || st == 1)
                continue;
            kprintf("  p%u FAIL s%u cc%u\n", p, st, x->dcc[p - 1]);
        }

        if (x->dbg_port) {
            kprintf("  ctx p%u ic=%08x %08x\n",
                    x->dbg_port, x->dbg_ic[0], x->dbg_ic[1]);
            kprintf("      sc=%08x %08x %08x %08x\n",
                    x->dbg_sc[0], x->dbg_sc[1],
                    x->dbg_sc[2], x->dbg_sc[3]);
            kprintf("      ec=%08x %08x %08x %08x %08x\n",
                    x->dbg_ec[0], x->dbg_ec[1], x->dbg_ec[2],
                    x->dbg_ec[3], x->dbg_ec[4]);
            kprintf("      portsc=%08x\n", x->dbg_portsc);
        }
    }
}

static int      usb_kbd_reports;
static uint32_t usb_ev_total;
static uint32_t usb_ev_hid;
void xhci_hid_selftest(void)
{
    uint32_t m0 = mouse_get_irq_count();
    uint32_t e0 = usb_ev_total;
    uint32_t h0 = usb_ev_hid;
    int      k0 = usb_kbd_reports;

    kprintf("usb-hid: CLICK WINDOW, press keys / move mouse (5s)...\n");

    for (int i = 0; i < 500; i++) {
        xhci_hid_poll();
        acpi_udelay(10000);
    }

    kprintf("usb-hid: ev=%u hid=%u kbd=%d mouse=%u\n",
            usb_ev_total - e0, usb_ev_hid - h0,
            usb_kbd_reports - k0, mouse_get_irq_count() - m0);
}