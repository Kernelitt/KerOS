#include <stdint.h>
#include <kernel/io.h>
#include <kernel/rtc.h>

static uint8_t cmos_read(uint8_t reg)
{
    outb(0x70, (uint8_t)(0x80u | reg));   /* bit7 = NMI off */
    return inb(0x71);
}

static int updating(void)
{
    return (cmos_read(0x0A) & 0x80) != 0;
}

static uint8_t bcd2bin(uint8_t v)
{
    return (uint8_t)((v & 0x0F) + (v >> 4) * 10);
}

static void read_raw(rtc_time_t *t, uint8_t *raw_hour)
{
    t->second  = cmos_read(0x00);
    t->minute  = cmos_read(0x02);
    *raw_hour  = cmos_read(0x04);
    t->weekday = cmos_read(0x06);
    t->day     = cmos_read(0x07);
    t->month   = cmos_read(0x08);
    t->year    = cmos_read(0x09);
}

static int same(const rtc_time_t *a, const rtc_time_t *b)
{
    return a->second == b->second && a->minute == b->minute &&
           a->day == b->day && a->month == b->month && a->year == b->year;
}

int rtc_get(rtc_time_t *out)
{
    if (!out)
        return -1;

    rtc_time_t a, b;
    uint8_t ha = 0, hb = 0;
    int ok = 0;

    for (int tries = 0; tries < 20; tries++) {
        while (updating()) { }
        read_raw(&a, &ha);

        while (updating()) { }
        read_raw(&b, &hb);

        if (same(&a, &b) && ha == hb) {
            ok = 1;
            break;
        }
    }

    uint8_t statusb = cmos_read(0x0B);
    uint8_t century = cmos_read(0x32);

    outb(0x70, 0x00);                    /* NMI обратно */

    if (!ok)
        return -1;

    int pm = 0;
    uint8_t hour = b.year ? ha : ha;     /* ha — сырой час */

    if (!(statusb & 0x02)) {             /* 12-часовой режим */
        pm = (hour & 0x80) != 0;
        hour = (uint8_t)(hour & 0x7F);
    }

    if (!(statusb & 0x04)) {             /* BCD */
        b.second = bcd2bin(b.second);
        b.minute = bcd2bin(b.minute);
        hour     = bcd2bin(hour);
        b.day    = bcd2bin(b.day);
        b.month  = bcd2bin(b.month);
        b.year   = bcd2bin((uint8_t)b.year);
        century  = bcd2bin(century);
    }

    if (!(statusb & 0x02)) {
        if (hour == 12)
            hour = 0;
        if (pm)
            hour = (uint8_t)(hour + 12);
    }

    b.hour = hour;

    if (century >= 19 && century <= 21)
        b.year = (uint16_t)(century * 100u + b.year);
    else
        b.year = (uint16_t)((b.year < 80 ? 2000 : 1900) + b.year);

    *out = b;
    return 0;
}