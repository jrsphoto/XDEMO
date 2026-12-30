/*
 * xdemo.c - Xosera demo for CP/M on RomWBW
 *
 * For the XOSERA_RCBUS card at I/O $A0. Build it with build.sh (z88dk).
 *
 * SPACE or RETURN = next, 0-9 = jump to a part, ESC = quit.
 * Arrow keys work in the parts that say so.
 *
 * The card gets reset on the way in so all four built-in fonts are back
 * in tile memory, and again on the way out. Then HBIOS VDAINI puts the
 * RomWBW text screen back.
 *
 * VRAM: 0x0000-0xEFFF pictures, 0xF000-0xF95F caption text (80 x 30)
 */
#include <stdint.h>
#include <string.h>
#include <cpm.h>
#include "xosera.h"
#include "tables.h"

#define NPARTS   10
#define CAP_MAP  0xF000

#define BUF0     0x0000        /* two 320 x 240 4-bit buffers to flip */
#define BUF1     0x4B00

#define NAV_NONE 0
#define NAV_NEXT 1
#define NAV_QUIT 2
#define NAV_JUMP 3

#define K_ESC    27
#define K_UP     0x80
#define K_DOWN   0x81
#define K_LEFT   0x82
#define K_RIGHT  0x83

#define ATTR(bg, fg) ((uint8_t)(((bg) << 4) | (fg)))

#define ATTRACT_SECS 12             /* seconds a step holds in attract mode */

static uint8_t  font8[2048];        /* 8x8 ST font, 8 bytes per glyph */
static char     info_text[128];     /* build text from copper memory  */
static uint16_t feature;            /* XM_FEATURE                      */
static uint8_t  kunits[8];          /* HBIOS units polled for keys     */
static uint8_t  nkunits;
static uint8_t  g_key;              /* last key read by nav()          */
static uint8_t  g_jump;             /* part number for NAV_JUMP        */
static uint8_t  g_attract;          /* 1 = step along with no keys     */
static uint16_t g_at_last;          /* timer at the last look          */
static uint16_t g_at_acc;           /* ticks since the last whole second */
static uint8_t  g_at_secs;          /* whole seconds with no key       */
static uint16_t rnd_state = 0xACE1;
static uint16_t rainbow[256];       /* 256 hues, full brightness       */
static uint16_t pal_buf[512];       /* doubled palette for cycling     */
static char     numbuf[8];

/* Colors RomWBW uses for its 16 text colors */
static const uint16_t cga[16] = {
    0x000, 0xA00, 0x0A0, 0xA50, 0x00A, 0xA0A, 0x0AA, 0xAAA,
    0x555, 0xF55, 0x5F5, 0xFF5, 0x55F, 0xF5F, 0x5FF, 0xFFF
};

static const char * const part_name[NPARTS] = {
    "Title",
    "Text modes and fonts",
    "Color: 256 at once from 4096",
    "Bitmaps and pixel addressing",
    "Tiles, smooth scrolling and scaling",
    "Two playfields and blending",
    "The copper",
    "The blitter",
    "The pointer sprite",
    "Four-channel sound"
};

/*
 * Console output through BDOS (used only before and after the demo)
 */
static void con_puts(const char *s)
{
    while (*s)
        bdos(CPM_WCON, *s++);
}

static char *u2s(uint16_t v)
{
    char *p = numbuf + 7;
    *p = 0;
    do {
        *--p = '0' + (v % 10);
        v /= 10;
    } while (v);
    return p;
}

static uint16_t rnd(void)
{
    rnd_state ^= rnd_state << 7;
    rnd_state ^= rnd_state >> 9;
    rnd_state ^= rnd_state << 8;
    return rnd_state;
}

/*
 * Low level card access
 */
#define XR_NEXT(v) XM_SET(XM_XDATA, v)
#define VPUT(v)    XM_SET(XM_DATA, v)

static void xr_addr(uint16_t r)
{
    XM_SET(XM_WR_XADDR, r);
}

static void xr_setw(uint16_t r, uint16_t v)
{
    XM_SET(XM_WR_XADDR, r);
    XM_SET(XM_XDATA, v);
}

static void vaddr(uint16_t a)
{
    XM_SET(XM_WR_ADDR, a);
}

static uint16_t xm_timer(void)
{
    uint8_t h, l;
    h = XM_TIMER_H;                 /* high first: latches the low byte */
    l = XM_TIMER_L;
    return ((uint16_t)h << 8) | l;
}

/* Wait t tenths of a millisecond (t up to 65535). */
static void wait_ticks(uint16_t t)
{
    uint16_t s = xm_timer();
    while ((uint16_t)(xm_timer() - s) < t)
        ;
}

/* Wait for the start of the next vertical blank. */
static void wait_vblank(void)
{
    uint16_t n;
    n = 0;
    while ((XM_SYS_CTRL_H & SYS_VBLANK) && --n)
        ;
    n = 0;
    while (!(XM_SYS_CTRL_H & SYS_VBLANK) && --n)
        ;
}

static void blit_ready(void)
{
    while (XM_SYS_CTRL_H & SYS_BLIT_FULL)
        ;
}

static void blit_done(void)
{
    while (XM_SYS_CTRL_H & SYS_BLIT_BUSY)
        ;
}

/* Queue one blitter operation. Counts are minus one, as the card wants. */
static void blit(uint16_t ctrl, uint16_t andc, uint16_t xorv, uint16_t mod_s,
                 uint16_t src, uint16_t mod_d, uint16_t dst, uint16_t shift,
                 uint16_t lines_m1, uint16_t words_m1)
{
    blit_ready();
    xr_addr(XR_BLIT_CTRL);
    XR_NEXT(ctrl);
    XR_NEXT(andc);
    XR_NEXT(xorv);
    XR_NEXT(mod_s);
    XR_NEXT(src);
    XR_NEXT(mod_d);
    XR_NEXT(dst);
    XR_NEXT(shift);
    XR_NEXT(lines_m1);
    XR_NEXT(words_m1);              /* this write starts it */
}

/* Fill a rectangle of VRAM words with a constant. */
static void vfill(uint16_t dst, uint16_t words_m1, uint16_t lines_m1,
                  uint16_t mod_d, uint16_t val)
{
    blit(0x0001, 0, 0, 0, val, mod_d, dst, 0xFF00, lines_m1, words_m1);
}

/*
 * The rectangles in part 7 set the blitter up in two halves, to keep the work
 * the Z180 does for each one down. vfill_rect_setup() writes the four
 * registers that are the same for every rectangle (CTRL, ANDC, XOR and MOD_S)
 * once. vfill_rect() then writes only the six that change. SHIFT is the same
 * for every rectangle as well, but it sits in the middle of the run of six,
 * and the card steps from one register to the next on its own, so it is
 * written on the way past.
 */

static void vfill_rect_setup(void)
{
    blit_ready();
    xr_addr(XR_BLIT_CTRL);
    XR_NEXT(0x0001); /* ctrl */
    XR_NEXT(0); /* andc */
    XR_NEXT(0); /* xor */
    XR_NEXT(0); /* mod_s */
}

static void vfill_rect(uint16_t dst, uint16_t words_m1, uint16_t lines_m1,
                  uint16_t mod_d, uint16_t val)
{
    /* We start with src */
    xr_addr(XR_BLIT_SRC_S);
    XR_NEXT(val);
    XR_NEXT(mod_d);
    XR_NEXT(dst);
    XR_NEXT(0xFF00); /* shift */
    XR_NEXT(lines_m1);
    XR_NEXT(words_m1);
}

/* Reset the card to its power-on state (FPGA configuration 0).
 * Returns 1 when the card is back and its timer is running. */
static uint8_t xos_detect(void)
{
    uint8_t oh, ol, h, l;
    oh = XM_RD_INCR_H;
    ol = XM_RD_INCR_L;
    XM_RD_INCR_H = oh ^ 0xF5;
    XM_RD_INCR_L = ol ^ 0xFA;
    h = XM_RD_INCR_H;
    l = XM_RD_INCR_L;
    XM_RD_INCR_H = oh;
    XM_RD_INCR_L = ol;
    return (h == (uint8_t)(oh ^ 0xF5)) && (l == (uint8_t)(ol ^ 0xFA));
}

static void spin(uint16_t n)
{
    volatile uint16_t i;
    for (i = 0; i < n; i++)
        ;
}

static uint8_t xos_reset2(void);

/* The reset sets the card's interrupt latch, so interrupts stay off
 * until the latch has been cleared. See int_ack_on in xlow.asm. */
static uint8_t xos_reset(void)
{
    uint8_t ok;
    int_off();
    ok = xos_reset2();
    XM_SET(XM_INT_CTRL, 0x007F);        /* card: no interrupt sources, clear all */
    int_ack_on();
    return ok;
}

static uint8_t xos_reset2(void)
{
    uint16_t i, t0;
    XM_INT_CTRL_H = 0x80;               /* RECONFIG, configuration 0 */
    for (i = 0; i < 2000 && xos_detect(); i++)
        spin(100);                      /* wait for it to drop off the bus */
    for (i = 0; i < 6000; i++) {
        if (xos_detect())
            break;
        spin(100);
    }
    if (i == 6000)
        return 0;
    t0 = xm_timer();
    spin(3000);
    if (xm_timer() == t0)
        return 0;
    wait_ticks(2000);                   /* 200 ms for its start-up clear */
    return 1;
}

/* Read the build text and the 8x8 font out of the freshly reset card. */
static void read_card_info(void)
{
    uint16_t i;
    uint8_t h, l;

    feature = ((uint16_t)XM_FEATURE_H << 8);
    feature |= XM_FEATURE_L;

    XM_SET(XM_RD_XADDR, XV_INFO_ADDR);
    for (i = 0; i < sizeof(info_text) - 2;) {
        while (XM_SYS_CTRL_H & SYS_MEM_WAIT)
            ;
        h = XM_XDATA_H;
        l = XM_XDATA_L;
        if (h < 32 || h > 126)
            break;
        info_text[i++] = h;
        if (l < 32 || l > 126)
            break;
        info_text[i++] = l;
    }
    info_text[i] = 0;

    XM_SET(XM_RD_XADDR, FONT_ST_8X8);
    for (i = 0; i < 2048; i += 2) {
        while (XM_SYS_CTRL_H & SYS_MEM_WAIT)
            ;
        font8[i]     = XM_XDATA_H;      /* even glyph line */
        font8[i + 1] = XM_XDATA_L;      /* odd glyph line  */
    }
}

/*
 * Keyboard: polls serial unit 0 and every RomWBW terminal unit
 * (the PS/2 keyboard), whichever one is the console.
 *
 * If RomWBW is set up for a keyboard card that isn't there, the empty port
 * can look like a key that is always down. So read out whatever is waiting,
 * and leave out a keyboard that never runs dry.
 *
 * XDEMO S on the command line skips all that and uses unit 0 only.
 */
static void keys_init(uint8_t serial_only)
{
    uint8_t n, u, i;
    n = hb_ciocnt();
    nkunits = 0;
    kunits[nkunits++] = 0;
    if (serial_only)
        return;
    for (u = 1; u < n && nkunits < 8; u++) {
        if ((hb_ciodev(u) & 0xC0) != 0xC0)
            continue;
        for (i = 0; i < 100 && hb_cist(u); i++)
            hb_cin(u);
        if (i < 100)
            kunits[nkunits++] = u;
        else
            con_puts("No answer from the keyboard card, using the serial keys.\r\n");
    }
}

static int raw_key(void)
{
    uint8_t i;
    for (i = 0; i < nkunits; i++)
        if (hb_cist(kunits[i]))
            return hb_cin(kunits[i]);
    return -1;
}

static int raw_key_wait(uint16_t ticks)
{
    uint16_t s = xm_timer();
    int c;
    do {
        c = raw_key();
        if (c >= 0)
            return c;
    } while ((uint16_t)(xm_timer() - s) < ticks);
    return -1;
}

static uint8_t get_key(void)
{
    int c, d;
    c = raw_key();
    if (c < 0)
        return 0;
    if (c != K_ESC)
        return (uint8_t)c;
    d = raw_key_wait(300);
    if (d < 0)
        return K_ESC;
    if (d == '[' || d == 'O') {
        d = raw_key_wait(300);
        if (d == 'A') return K_UP;
        if (d == 'B') return K_DOWN;
        if (d == 'C') return K_RIGHT;
        if (d == 'D') return K_LEFT;
        while (d >= '0' && d <= '9')    /* swallow ESC [ 5 ~ and the like */
            d = raw_key_wait(300);
    }
    return 0;
}

/*
 * Attract mode. The card's timer counts tenths of a millisecond, so 16 bits
 * of it run out after 6.5 seconds. Count the seconds as they go by instead.
 */
static void attract_clear(void)
{
    g_at_last = xm_timer();
    g_at_acc = 0;
    g_at_secs = 0;
}

static uint8_t attract_due(void)
{
    uint16_t now = xm_timer();
    g_at_acc += (uint16_t)(now - g_at_last);
    g_at_last = now;
    while (g_at_acc >= 10000) {
        g_at_acc -= 10000;
        g_at_secs++;
    }
    if (g_at_secs < ATTRACT_SECS)
        return 0;
    attract_clear();
    return 1;
}

static uint8_t nav(void)
{
    uint8_t k = get_key();
    g_key = k;
    if (!k) {
        if (g_attract && attract_due())
            return NAV_NEXT;
        return NAV_NONE;
    }
    attract_clear();
    if (k == ' ' || k == 13 || k == 10 || k == 'n' || k == 'N')
        return NAV_NEXT;
    if (k == K_ESC || k == 'q' || k == 'Q' || k == 3)
        return NAV_QUIT;
    if (k >= '0' && k <= '9') {
        g_jump = k - '0';
        return NAV_JUMP;
    }
    return NAV_NONE;
}

static uint8_t wait_nav(void)
{
    uint8_t r;
    while (!(r = nav()))
        ;
    return r;
}

/*
 * Colors
 */
static void make_rainbow(void)
{
    uint16_t i, p;
    uint8_t seg, f, r, g, b;
    for (i = 0; i < 256; i++) {
        p = i * 6;
        seg = p >> 8;
        f = (p & 255) >> 4;
        r = g = b = 0;
        switch (seg) {
        case 0: r = 15; g = f; break;
        case 1: r = 15 - f; g = 15; break;
        case 2: g = 15; b = f; break;
        case 3: g = 15 - f; b = 15; break;
        case 4: r = f; b = 15; break;
        default: r = 15; b = 15 - f; break;
        }
        rainbow[i] = ((uint16_t)r << 8) | (g << 4) | b;
    }
}

/* Scale a 12-bit color by n/16. */
static uint16_t dim(uint16_t c, uint8_t n)
{
    uint8_t r = (c >> 8) & 15, g = (c >> 4) & 15, b = c & 15;
    r = (r * n) >> 4;
    g = (g * n) >> 4;
    b = (b * n) >> 4;
    return ((uint16_t)r << 8) | (g << 4) | b;
}

/* Color n/15 of the way from a to b. */
static uint16_t mix(uint16_t a, uint16_t b, uint8_t n)
{
    int ar = (a >> 8) & 15, ag = (a >> 4) & 15, ab = a & 15;
    int br = (b >> 8) & 15, bg = (b >> 4) & 15, bb = b & 15;
    ar += ((br - ar) * n) / 15;
    ag += ((bg - ag) * n) / 15;
    ab += ((bb - ab) * n) / 15;
    return ((uint16_t)ar << 8) | (ag << 4) | ab;
}

/* Color map A: RomWBW's 16, rest black, alpha 0.
 * Color map B (captions): 0 see-through, 1 dark glass, 2 blue glass,
 * 3-15 solid. */
static void pal_default(void)
{
    uint16_t i;
    xr_addr(XR_COLOR_A_ADDR);
    for (i = 0; i < 16; i++)
        XR_NEXT(cga[i]);
    for (; i < 256; i++)
        XR_NEXT(0);
    xr_addr(XR_COLOR_B_ADDR);
    XR_NEXT(0x0000);
    XR_NEXT(0xA000);
    XR_NEXT(0xB124);
    for (i = 3; i < 16; i++)
        XR_NEXT(0xF000 | cga[i]);
    for (; i < 256; i++)
        XR_NEXT(0);
}

/* Load color map A from pal_buf starting at entry 'off' (for cycling). */
static void pal_cycle(uint8_t off)
{
    xr_addr(XR_COLOR_A_ADDR);
    xr_write_words(&pal_buf[off], 256);
}

static void pal_buf_rainbow(uint16_t alpha)
{
    uint16_t i;
    for (i = 0; i < 256; i++)
        pal_buf[i] = pal_buf[i + 256] = rainbow[i] | alpha;
}

/*
 * Text: playfield B caption map, and software text into 4-bit bitmaps
 */
static void map_puts(uint16_t base, uint8_t row, uint8_t col, uint8_t attr,
                     const char *s)
{
    uint16_t a = (uint16_t)attr << 8;
    blit_done();
    vaddr(base + (uint16_t)row * 80 + col);
    while (*s) {
        VPUT(a | (uint8_t)*s);
        s++;
    }
}

static void cap_puts(uint8_t row, uint8_t col, uint8_t attr, const char *s)
{
    map_puts(CAP_MAP, row, col, attr, s);
}

static void cap_bar(uint8_t row, uint8_t attr, const char *s)
{
    vfill(CAP_MAP + (uint16_t)row * 80, 79, 0, 0, ((uint16_t)attr << 8) | ' ');
    cap_puts(row, 1, attr, s);
}

static void cap_clear(void)
{
    vfill(CAP_MAP, 80 * 30 - 1, 0, 0, 0);
    blit_done();
}

/* Playfield A register block, 0x10 to 0x16. */
static void pa_set(uint16_t gfx, uint16_t tile, uint16_t disp, uint16_t ll)
{
    xr_addr(XR_PA_GFX_CTRL);
    XR_NEXT(gfx);
    XR_NEXT(tile);
    XR_NEXT(disp);
    XR_NEXT(ll);
    XR_NEXT(0);
    XR_NEXT(0);
    XR_NEXT(0);
}

/* Playfield B register block, 0x18 to 0x1E. Same order as playfield A. */
static void pb_set(uint16_t gfx, uint16_t tile, uint16_t disp, uint16_t ll)
{
    xr_addr(XR_PB_GFX_CTRL);
    XR_NEXT(gfx);
    XR_NEXT(tile);
    XR_NEXT(disp);
    XR_NEXT(ll);
    XR_NEXT(0);
    XR_NEXT(0);
    XR_NEXT(0);
}

/* Playfield B as an 80 x 30 text overlay using the 8x16 font. */
static void cap_setup(void)
{
    /* font in tile memory, map in VRAM */
    pb_set(GFX_1BPP, FONT_ST_8X16 | 15, CAP_MAP, 80);
    cap_clear();
}

/* Top line: part number and name. Bottom line: the keys. */
static void cap_part(uint8_t n)
{
    char line[80];
    strcpy(line, "Part ");
    strcat(line, u2s(n));
    strcat(line, " of 9:  ");
    strcat(line, part_name[n]);
    cap_bar(0, ATTR(1, 15), line);
    cap_bar(29, ATTR(1, 11), "SPACE next      0-9 go to a part      ESC quit");
}

static void cap_step(const char *s)
{
    cap_bar(28, ATTR(2, 15), s);
}

/* One 4-pixel word from a 4-bit glyph slice. */
static uint16_t nib4(uint8_t m, uint8_t fg, uint8_t bg)
{
    uint16_t w = 0;
    uint8_t i;
    for (i = 0; i < 4; i++) {
        w = (w << 4) | ((m & 8) ? fg : bg);
        m <<= 1;
    }
    return w;
}

/* Text into a 4-bit bitmap. x must be a multiple of 4. bg 0xFF leaves
 * the background alone, using the VRAM nibble write mask. */
static void bm4_text(uint16_t base, uint16_t ll, uint16_t x, uint16_t y,
                     uint8_t fg, uint8_t bg, const char *s)
{
    uint16_t fgw = (uint16_t)fg * 0x1111, a;
    const uint8_t *g;
    uint8_t r, bits;
    blit_done();
    for (; *s; s++, x += 8) {
        g = &font8[(uint16_t)(uint8_t)*s * 8];
        a = base + y * ll + (x >> 2);
        for (r = 0; r < 8; r++, a += ll) {
            bits = g[r];
            vaddr(a);
            if (bg == 0xFF) {
                XM_SYS_CTRL_L = bits >> 4;
                VPUT(fgw);
                XM_SYS_CTRL_L = bits & 15;
                VPUT(fgw);
            } else {
                VPUT(nib4(bits >> 4, fg, bg));
                VPUT(nib4(bits & 15, fg, bg));
            }
        }
    }
    XM_SYS_CTRL_L = 0x0F;
}

/* Big letters in a text map: one character cell per font pixel. */
static void map_big(uint16_t base, uint8_t row, uint8_t col, uint16_t cell,
                    const char *s)
{
    uint8_t r, c, bits;
    const uint8_t *g;
    blit_done();
    for (; *s; s++, col += 8) {
        g = &font8[(uint16_t)(uint8_t)*s * 8];
        for (r = 0; r < 8; r++) {
            bits = g[r];
            vaddr(base + (uint16_t)(row + r) * 80 + col);
            for (c = 0; c < 8; c++) {
                VPUT((bits & 0x80) ? cell : 0);
                bits <<= 1;
            }
        }
    }
}

/*
 * Common set-up between parts
 */
static void video_reset(void)
{
    uint8_t i;
    blit_done();
    xr_setw(XR_COPP_CTRL, 0);
    xr_setw(XR_AUD_CTRL, 0);
    for (i = 0; i < 4; i++)
        xr_setw(XR_AUD0_VOL + i * 4, 0);
    xr_setw(XR_VID_CTRL, 0);
    xr_addr(XR_VID_LEFT);
    XR_NEXT(0);                     /* VID_LEFT   */
    XR_NEXT(640);                   /* VID_RIGHT  */
    XR_NEXT(0);                     /* POINTER_H: 0 hides it off the left */
    XR_NEXT(0);                     /* POINTER_V  */
    xr_addr(XR_PA_GFX_CTRL);
    XR_NEXT(GFX_BLANK);
    for (i = 0; i < 6; i++)
        XR_NEXT(0);
    XM_SYS_CTRL_L = 0x0F;
    XM_SET(XM_WR_INCR, 1);
    XM_SET(XM_RD_INCR, 1);
    pal_default();
    vfill(0x0000, 0xEFFF, 0, 0, 0);
    cap_setup();
}

/*
 * The copper engine, used by the title and part 6.
 * Every second line it copies one word from table A into color A 0
 * (the background) and one from table B into color B 3. Two copies of
 * each table let the CPU fill one while the copper reads the other.
 */
#define CT_N  240
#define CT_A0 0x040
#define CT_A1 0x130
#define CT_B0 0x220
#define CT_B1 0x310

static const uint16_t cop_prog[] = {
    COP_MOVI(COP_SETM_OP | CT_A0, XR_COPPER_ADDR + 4),  /*  0 reset A pointer */
    COP_MOVI(COP_SETM_OP | CT_B0, XR_COPPER_ADDR + 6),  /*  2 reset B pointer */
    COP_MOVM(CT_A0, XR_COLOR_A_ADDR + 0),               /*  4 A table -> A 0  */
    COP_MOVM(CT_B0, XR_COLOR_B_ADDR + 3),               /*  6 B table -> B 3  */
    COP_HPOS(COP_H_EOL),                                /*  8 end of line     */
    COP_HPOS(COP_H_EOL),                                /*  9 end of next     */
    COP_LDM(6),                                         /* 10 B pointer + 1   */
    COP_ADDI(1),                                        /* 12                 */
    COP_STM(6),                                         /* 14                 */
    COP_LDM(4),                                         /* 16 A pointer + 1   */
    COP_ADDI(1),                                        /* 18                 */
    COP_STM(4),                                         /* 20                 */
    COP_CMPI(COP_SETM_OP | (CT_A0 + CT_N)),             /* 22 end of table?   */
    COP_BRLT(4),                                        /* 24 no: next lines  */
    COP_END()                                           /* 25 wait for frame  */
};

static uint16_t ctab_a[CT_N], ctab_b[CT_N];
static uint8_t  cbuf;

static void copper_push(void)
{
    uint16_t a = cbuf ? CT_A0 : CT_A1;
    uint16_t b = cbuf ? CT_B0 : CT_B1;
    xr_addr(XR_COPPER_ADDR + a);
    xr_write_words(ctab_a, CT_N);
    xr_addr(XR_COPPER_ADDR + b);
    xr_write_words(ctab_b, CT_N);
    wait_vblank();
    xr_setw(XR_COPPER_ADDR + 1, COP_SETM_OP | a);
    xr_setw(XR_COPPER_ADDR + 3, COP_SETM_OP | b);
    xr_setw(XR_COPPER_ADDR + 23, COP_SETM_OP | (a + CT_N));
    cbuf ^= 1;
}

static void copper_start(void)
{
    xr_setw(XR_COPP_CTRL, 0);
    xr_addr(XR_COPPER_ADDR);
    xr_write_words(cop_prog, sizeof(cop_prog) / 2);
    cbuf = 1;                       /* program points at the 0 tables */
    xr_addr(XR_COPPER_ADDR + CT_A0);
    xr_write_words(ctab_a, CT_N);
    xr_addr(XR_COPPER_ADDR + CT_B0);
    xr_write_words(ctab_b, CT_N);
    xr_setw(XR_COPP_CTRL, 0x8000);
}

/* Sky gradient for table A. */
static void ctab_gradient(void)
{
    uint16_t i;
    for (i = 0; i < CT_N; i++) {
        if (i < 120)
            ctab_a[i] = mix(0x018, 0x203, (uint8_t)(i / 8));
        else
            ctab_a[i] = mix(0x203, 0x000, (uint8_t)((i - 120) / 8));
    }
}

static void ctab_rainbow_b(uint8_t t, uint16_t alpha)
{
    uint16_t i;
    for (i = 0; i < CT_N; i++)
        ctab_b[i] = rainbow[(uint8_t)(i * 2 + t)] | alpha;
}

/*
 * Part 0: title
 */
static uint8_t part_title(void)
{
    uint8_t r, t, i;
    char line[80];

    xr_setw(XR_PA_GFX_CTRL, GFX_BLANK);     /* show border color A 0 */
    cap_part(0);
    cap_bar(0, ATTR(1, 15), "XDEMO  -  Xosera video card demo for RCBus and RomWBW");
    map_big(CAP_MAP, 2, 16, 0x3020, "XOSERA");
    cap_puts(11, 2, ATTR(0, 15), info_text);

    strcpy(line, "Features found: ");
    if (feature & 0x40) strcat(line, "playfield B  ");
    if (feature & 0x20) strcat(line, "blitter  ");
    if (feature & 0x10) strcat(line, "copper  ");
    strcat(line, u2s((feature >> 8) & 15));
    strcat(line, " audio channels");
    cap_puts(13, 2, ATTR(0, 14), line);

    for (i = 1; i < NPARTS; i++) {
        strcpy(line, "  ");
        strcat(line, u2s(i));
        strcat(line, "   ");
        strcat(line, part_name[i]);
        cap_puts(14 + i, 20, ATTR(0, 15), line);
    }
    cap_step("The sky and the color in the big letters are set by the copper, line by line.");

    ctab_gradient();
    ctab_rainbow_b(0, 0xC000);
    copper_start();
    t = 0;
    for (;;) {
        ctab_rainbow_b(t, 0xC000);
        copper_push();
        t += 2;
        r = nav();
        if (r)
            return r;
    }
}

/*
 * Part 1: text modes and fonts
 */
static const uint16_t font_base[4] = {
    FONT_ST_8X16, FONT_ST_8X8, FONT_PC_8X8, FONT_HEX_8X8
};
static const uint8_t font_h[4] = { 16, 8, 8, 8 };
static const char * const font_name[4] = {
    "Font: Atari ST 8 x 16. The screen holds 80 x 30 characters.",
    "Font: Atari ST 8 x 8. The screen holds 80 x 60 characters.  ",
    "Font: IBM PC 8 x 8. The screen holds 80 x 60 characters.    ",
    "Font: hex debug 8 x 8. Each glyph shows its own number.     "
};

static void text_page(void)
{
    uint8_t r, c, j;
    char cell[3];

    map_puts(0, 2, 2, ATTR(0, 15),
             "Text mode: each character is one word: glyph, foreground and background.");
    map_puts(0, 5, 2, ATTR(0, 14), "The quick brown fox jumps over the lazy dog.");
    map_puts(0, 6, 2, ATTR(0, 11), "0123456789 !\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~");
    map_puts(0, 8, 2, ATTR(0, 7), "All 256 glyphs:");
    cell[1] = 0;
    for (r = 0; r < 8; r++) {
        vaddr((uint16_t)(9 + r) * 80 + 4);
        for (j = 0; j < 32; j++) {
            VPUT(0x0F00 | (uint8_t)(r * 32 + j));
            VPUT(0x0F20);
        }
    }
    map_puts(0, 18, 2, ATTR(0, 7), "16 foreground colors on 16 background colors:");
    cell[0] = 'A';
    cell[1] = 'b';
    cell[2] = 0;
    for (r = 0; r < 8; r++) {
        for (c = 0; c < 16; c++) {
            map_puts(0, 19 + r, 4 + c * 2, ATTR(r * 2, c), cell);
            map_puts(0, 19 + r, 42 + c * 2, ATTR(r * 2 + 1, c), cell);
        }
    }
    map_puts(0, 30, 2, ATTR(0, 15),
             "This lower half shows only with an 8 line font.");
    for (r = 32; r < 58; r++)
        map_puts(0, r, 2 + (r & 7), ATTR(0, 1 + (r % 15)),
                 "The quick brown fox jumps over the lazy dog. 0123456789");
}

static uint8_t part_text(void)
{
    uint8_t f, r;
    cap_part(1);
    text_page();
    for (f = 0; f < 5; f++) {
        if (f < 4) {
            pa_set(GFX_1BPP, font_base[f] | (font_h[f] - 1), 0x0000, 80);
            map_puts(0, 3, 2, ATTR(0, 10), font_name[f]);
            cap_step("Four fonts are built into the card. SPACE shows the next one.");
        } else {
            pa_set(GFX_1BPP | GFX_H2 | GFX_V2, FONT_ST_8X16 | 15, 0x0000, 80);
            cap_step("The same text with every pixel doubled: 40 x 15 characters.");
        }
        r = wait_nav();
        if (r != NAV_NEXT)
            return r;
    }
    return NAV_NEXT;
}

/*
 * Part 2: color
 */
static void chart_draw(void)
{
    uint16_t i, c, h, l;
    /* palette: 15 hues x 16 brightness, plus a gray row */
    xr_addr(XR_COLOR_A_ADDR);
    for (i = 0; i < 256; i++) {
        h = i >> 4;
        l = i & 15;
        c = (h == 15) ? 0xFFF : rainbow[h * 17];
        if (l < 8)
            c = dim(c, (uint8_t)(l * 2 + 2));
        else
            c = mix(c, 0xFFF, (uint8_t)((l - 7) * 2 - 1));
        XR_NEXT(c);
    }
    /* 256 cells, 20 x 15 pixels, drawn by the blitter */
    for (i = 0; i < 256; i++) {
        h = i >> 4;
        l = i & 15;
        vfill(h * 15 * 160 + l * 10, 8, 13, 160 - 9, (i << 8) | i);
    }
    blit_done();
}

static int8_t px_sx[160], px_sy[120];
static uint16_t px_dx2[160], px_dy2[120];

/* 160 x 120 8-bit pattern, drawn by the CPU into VRAM at base. */
static void plasma_draw(uint16_t base)
{
    uint16_t x, y, v0, v1;
    int s;
    for (x = 0; x < 160; x++) {
        px_sx[x] = sintab[(uint8_t)(x * 3)];
        px_dx2[x] = (x - 80) * (x - 80);
    }
    for (y = 0; y < 120; y++) {
        px_sy[y] = sintab[(uint8_t)(y * 4)];
        px_dy2[y] = (y - 60) * (y - 60);
    }
    blit_done();
    for (y = 0; y < 120; y++) {
        vaddr(base + y * 80);
        for (x = 0; x < 160; x += 2) {
            s = px_sx[x] + px_sy[y] + sintab[(uint8_t)((x + y) * 2)]
                + sintab[(uint8_t)((px_dx2[x] + px_dy2[y]) >> 4)];
            v0 = (uint16_t)(s + 512) >> 2;
            s = px_sx[x + 1] + px_sy[y] + sintab[(uint8_t)((x + 1 + y) * 2)]
                + sintab[(uint8_t)((px_dx2[x + 1] + px_dy2[y]) >> 4)];
            v1 = (uint16_t)(s + 512) >> 2;
            VPUT((v0 << 8) | (v1 & 0xFF));
        }
    }
}

/*
 * Part 2, last step: a full color picture read off the disk.
 *
 * Playfield A is 8 bits a pixel and carries red and green, playfield B is
 * 4 bits and carries blue, and the card adds the two together, so the screen
 * shows 4096 colors at once. The two are interleaved line by line in the
 * file: 160 words of red and green, then 80 words of blue, so both
 * playfields step 240 words a line and the blue one starts 160 words in. That needs 115,200 bytes, far more than fits
 * inside a 60K program, so the file goes to the card a record at a time as
 * it is read and you watch it paint in. PARROT.RAW is Xark's test picture
 * from the Xosera repository, 320 x 240 in his RG8B4 layout.
 *
 */
#define PIC_STRIDE 240              /* 160 words of A then 80 of B, a line */
#define PIC_B_BASE 160              /* where the blue starts on each line   */
#define PIC_RECS   900              /* 900 x 128 bytes = 115,200            */
#define SHU_RECS   600              /* 600 x 128 bytes = 76,800             */

static uint8_t fcb[36];
static uint8_t dma[128];
static uint8_t g_pic_drive;         /* 0 default, else 1 = A:, 2 = B: ...  */
static const char *g_pic_name = "PARROT  RAW";   /* 8 then 3, space filled */

static void pic_setup(void)
{
    uint16_t i;
    /* Alpha 1000 in color A means: all of A, and add B on top of it. */
    xr_addr(XR_COLOR_A_ADDR);
    for (i = 0; i < 256; i++)
        XR_NEXT(0x8000 | ((i & 0xF0) << 4) | ((i & 0x0F) << 4));
    xr_addr(XR_COLOR_B_ADDR);
    for (i = 0; i < 16; i++)
        XR_NEXT(0xF000 | i);
    vfill(0x0000, PIC_STRIDE * 240 - 1, 0, 0, 0);
    blit_done();
    pa_set(GFX_BITMAP | GFX_8BPP | GFX_H2 | GFX_V2, 0, 0x0000, PIC_STRIDE);
    pb_set(GFX_BITMAP | GFX_4BPP | GFX_H2 | GFX_V2, 0, PIC_B_BASE, PIC_STRIDE);
}

static uint8_t pic_open(uint8_t drive)
{
    memset(fcb, 0, sizeof(fcb));
    fcb[0] = drive;
    memcpy(fcb + 1, g_pic_name, 11);
    return ((bdos(CPM_OPN, (int)fcb) & 0xFF) != 0xFF);
}

/*
 * Find the picture. The drive you are logged into first, then any other
 * drive in use, so running C:XDEMO picks up a picture sitting next to it
 * on C:. Only drives that are already in use are tried, because asking a
 * drive that is not there stops CP/M with its own error message. Name a
 * drive on the command line and that is the only one looked at.
 */
static uint8_t pic_find(void)
{
    uint16_t vec;
    uint8_t d;

    if (pic_open(g_pic_drive))
        return 1;
    if (g_pic_drive)
        return 0;
    vec = (uint16_t)bdos(CPM_ILOG, 0);
    for (d = 1; d <= 16; d++)
        if ((vec >> (d - 1)) & 1)
            if (pic_open(d))
                return 1;
    return 0;
}

static uint8_t pic_load(uint16_t recs)
{
    uint16_t rec;
    uint8_t i;

    blit_done();
    XM_SET(XM_WR_INCR, 1);
    vaddr(0);
    bdos(CPM_SDMA, (int)dma);
    for (rec = 0; rec < recs; rec++) {
        if ((bdos(CPM_READ, (int)fcb) & 0xFF) != 0) /* Each read is 128 bytes. */
            return 0;               /* short file: show what arrived */
        xm_write_long_words((const uint16_t *) dma, 32);
    }
    return 1;
}

static uint8_t part_color(void)
{
    uint8_t r, cb, t;
    char line[40];

    cap_part(2);
    pa_set(GFX_BITMAP | GFX_8BPP | GFX_H2 | GFX_V2, 0, 0x0000, 160);
    cap_step("256 colors on screen at once, each chosen from 4096. Drawn by the blitter.");
    chart_draw();
    r = wait_nav();
    if (r != NAV_NEXT)
        return r;

    cap_step("One register (color base) remaps every color index on the playfield.");
    cb = 0;
    for (;;) {
        wait_vblank();
        wait_vblank();
        xr_setw(XR_PA_GFX_CTRL, ((uint16_t)cb << 8) | GFX_BITMAP | GFX_8BPP | GFX_H2 | GFX_V2);
        strcpy(line, "Color base = ");
        strcat(line, u2s(cb));
        strcat(line, "   ");
        cap_puts(26, 2, ATTR(1, 15), line);
        cb++;
        r = nav();
        if (r == NAV_NEXT)
            break;
        if (r)
            return r;
    }

    cap_step("Color cycling: the picture stays still, the palette moves.");
    xr_setw(XR_PA_GFX_CTRL, GFX_BLANK);
    vfill(0, 160 * 240 - 1, 0, 0, 0);
    cap_bar(26, 0, "");
    pal_buf_rainbow(0);
    pal_cycle(0);
    pa_set(GFX_BITMAP | GFX_8BPP | GFX_H4 | GFX_V4, 0, 0x0000, 80);
    plasma_draw(0x0000);
    t = 0;
    for (;;) {
        wait_vblank();
        pal_cycle(t);
        t += 2;
        r = nav();
        if (r == NAV_NEXT)
            break;
        if (r)
            return r;
    }

    cap_bar(26, 0, "");
    cap_step("A full color picture off the disk: 4096 colors, both playfields at once.");
    if (!pic_find()) {
        cap_step("No PARROT.RAW on any drive in use. XDEMO C: reads it from drive C.");
        return wait_nav();
    }
    pic_setup();
    pic_load(PIC_RECS);
    r = wait_nav();
    cap_setup();
    cap_part(2);
    return r;
}

/*
 * Part 3: bitmaps and pixel addressing
 */
static void pix_setup(uint16_t base, uint16_t width_words)
{
    XM_SET(XM_PIXEL_X, base);
    XM_SET(XM_PIXEL_Y, width_words);
    XM_SYS_CTRL_H = 0;              /* latches base and width */
    XM_SYS_CTRL_L = 0x0F;
}

/* c is a color word: the same nibble four times over, one for each pixel. */
static void plot(int x, int y, uint16_t c)
{
    XM_SET(XM_PIXEL_X, x);
    XM_SET(XM_PIXEL_Y, y);
    VPUT(c);
}

static void draw_line(int x0, int y0, int x1, int y1, uint16_t c)
{
    int dx, dy, sx, sy, err, e2;
    dx = x1 > x0 ? x1 - x0 : x0 - x1;
    dy = y1 > y0 ? y0 - y1 : y1 - y0;
    sx = x0 < x1 ? 1 : -1;
    sy = y0 < y1 ? 1 : -1;
    err = dx + dy;
    for (;;) {
        plot(x0, y0, c);
        if (x0 == x1 && y0 == y1)
            break;
        e2 = err * 2;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

static void circle(int cx, int cy, int r, uint16_t c)
{
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        plot(cx + x, cy + y, c); plot(cx - x, cy + y, c);
        plot(cx + x, cy - y, c); plot(cx - x, cy - y, c);
        plot(cx + y, cy + x, c); plot(cx - y, cy + x, c);
        plot(cx + y, cy - x, c); plot(cx - y, cy - x, c);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

/*
 * Wireframe shapes. The points are x,y,z triples and the edges are pairs of
 * point numbers. sintab is a quarter turn short of a cosine, so the same
 * table does both.
 */
/* A plain cube, for something with straight edges next to the orbiter. */
static const int8_t cube_v[24] = {
     -34, -34, -34,   34, -34, -34,   34,  34, -34,  -34,  34, -34,
     -34, -34,  34,   34, -34,  34,   34,  34,  34,  -34,  34,  34,
};
static const uint8_t cube_e[24] = {
    0,1, 1,2, 2,3, 3,0, 4,5, 5,6, 6,7, 7,4, 0,4, 1,5, 2,6, 3,7,
};
static const uint8_t cube_c[12] = {
    14,14,14,14, 12,12,12,12, 15,15,15,15
};

/*
 * The Shuttle orbiter, to turn on screen. It started life as NASA's own
 * public domain model (the NASA-3D-Resources collection). The surface was welded
 * onto a coarse grid, then only the edges where the skin creases were kept
 * and the straight runs joined up, which is what leaves something a Z180 can
 * draw. Nose or top is +z, +y is down.
 */
/* Space Shuttle orbiter: 96 points, 66 edges */
static const int8_t shut_v[288] = {
       1,  -3, -50,    1,   3, -37,    0, -20, -58,    0, -21, -58,
       0, -22, -52,    1,   1, -28,    1,   3, -27,   -1,  -3, -50,
      -1, -20, -58,   -1, -21, -58,   -1, -22, -52,   -1,   1, -28,
      -1,   3, -27,   -2,   3, -37,    2,   3, -29,    8,  10, -29,
       0,   1, -44,    8,  10, -44,   -2,   3, -29,   -9,  10, -29,
      -1,   1, -44,   -9,  10, -44,    9,  20, -32,    9,  21, -32,
      26,  21, -32,   26,  20, -32,   26,  20, -39,   26,  20, -39,
      11,  20, -41,   11,  19, -41,   27,  20, -38,   26,  20, -32,
      26,  21, -32,   36,  21, -32,   36,  20, -32,   36,  21, -37,
      36,  20, -37,   27,  20, -38,  -28,  21, -38,  -28,  21, -32,
     -28,  20, -32,  -37,  20, -32,  -37,  21, -32,  -37,  20, -37,
     -37,  21, -37,  -28,  20, -38,  -10,  21, -32,  -10,  20, -32,
     -26,  20, -32,  -26,  21, -32,  -26,  20, -39,  -26,  21, -39,
     -11,  20, -41,  -11,  21, -41,   -1,  22,  32,   -1,  22, -25,
      -8,  11,  32,   -9,  11, -26,   32,  21, -32,    5,  19,  44,
      -5,  19,  44,   -6,  19,  44,   -8,  19,  42,  -14,  20,   3,
     -38,  20, -28,   37,  21, -32,   38,  20, -28,   15,  20,  -2,
       7,  19,  42,  -35,  20, -32,    7,  11,  32,    8,   8, -43,
      -1,   4, -25,   -2,   2, -41,   -8,   8, -25,  -10,   8, -43,
       8,  11, -26,    3,  22, -46,    8,  20, -45,    9,  19, -44,
     -10,  20, -45,  -10,  19, -44,    8,  18, -55,   -9,  18, -55,
      -8,  19, -55,    7,  19, -55,   -7,  12,  32,   -8,  12, -26,
      -7,  14,  32,   -8,  14, -26,   -4,  16, -26,    4,  16, -26,
       6,  14,  32,    7,  14, -26,    6,  12,  32,    7,  12, -26,
};
static const uint8_t shut_e[132] = {
    0,1, 0,2, 1,2, 1,3, 1,6, 4,5, 7,8, 7,13,
    8,13, 9,13, 10,11, 12,13, 14,16, 15,17, 16,17, 18,20,
    19,21, 20,21, 22,25, 22,29, 23,24, 23,28, 26,28, 27,29,
    30,36, 31,34, 32,33, 35,37, 38,44, 39,42, 40,41, 42,58,
    42,65, 43,45, 46,49, 46,53, 47,48, 47,52, 50,52, 51,53,
    54,55, 56,57, 59,60, 59,61, 62,63, 63,64, 65,69, 66,67,
    67,68, 70,76, 71,79, 72,74, 73,75, 75,81, 77,80, 78,85,
    79,81, 79,82, 81,83, 82,83, 84,85, 86,87, 88,89, 90,91,
    92,93, 94,95,
};
static const uint8_t shut_c[66] = {
    15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,
    15,15,15,15,15,15,15,15,14,14,14,14,14,14,14,14,
    14,14,15,15,15,15,15,15,15,15,15,15,15,15,14,15,
    15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,
    15,15
};



static int px[128], py[128];

static void shape_draw(const int8_t *v, uint8_t nv, const uint8_t *e,
                       const uint8_t *c, uint8_t ne, uint8_t ay, uint8_t ax)
{
    int sa, ca, sb, cb, x, y, z, x1, y1, z1, zz, k;
    uint8_t i;

    sa = sintab[ay];
    ca = sintab[(uint8_t)(ay + 64)];
    sb = sintab[ax];
    cb = sintab[(uint8_t)(ax + 64)];
    for (i = 0; i < nv; i++) {
        x = v[i * 3];
        y = v[i * 3 + 1];
        z = v[i * 3 + 2];
        x1 = (x * ca - z * sa) >> 7;        /* turn about the up axis   */
        z1 = (x * sa + z * ca) >> 7;
        y1 = (y * cb - z1 * sb) >> 7;       /* then about the side axis */
        zz = ((y * sb + z1 * cb) >> 7) + 180;
        /* One divide a point, not two: 19200 is 150 * 128, so the two
         * multiplies below finish the perspective with a shift. */
        k = 19200 / zz;
        px[i] = 160 + ((x1 * k) >> 7);
        py[i] = 124 + ((y1 * k) >> 7);
    }
    for (i = 0; i < ne; i++) {
        draw_line(px[e[i * 2]], py[e[i * 2]], px[e[i * 2 + 1]], py[e[i * 2 + 1]],
                  (uint16_t)c[i] * 0x1111);
    }
}

static uint8_t patterns[8] = {
    0x0F, 0x87, 0xC3, 0xE1, 0xF0, 0x78, 0x3C, 0x1E
};

static uint8_t part_pixels(void)
{
    uint8_t r, n, back, ay, ax, sh;
    uint16_t x, y, w, bits;
    uint16_t pattern_start_index, pattern_row_index, pattern_len;
    uint16_t color_start_value, color_row_value, color_count;
    int cx, cy, rad, flip_bits;

    cap_part(3);
    pa_set(GFX_BITMAP | GFX_4BPP | GFX_H2 | GFX_V2, 0, 0x0000, 80);
    cap_step("320 x 240, 16 colors. The card turns X,Y into an address and a pixel mask.");
    pix_setup(0x0000, 80);
    n = 0;
    for (;;) {
        draw_line(rnd() % 320, 8 + rnd() % 224, rnd() % 320, 8 + rnd() % 224,
                  (uint16_t)(1 + rnd() % 15) * 0x1111);
        if (++n == 200) {
            n = 0;
            XM_SYS_CTRL_L = 0x0F;
            vfill(0, 80 * 240 - 1, 0, 0, 0);
            blit_done();
        }
        r = nav();
        if (r == NAV_NEXT)
            break;
        if (r) {
            XM_SYS_CTRL_L = 0x0F;
            return r;
        }
    }

    cap_step("Circles, plotted one pixel at a time with pixel addressing.");
    XM_SYS_CTRL_L = 0x0F;
    vfill(0, 80 * 240 - 1, 0, 0, 0);
    blit_done();
    n = 0;
    for (;;) {
        cx = 40 + rnd() % 240;
        cy = 48 + rnd() % 144;
        for (rad = 4 + rnd() % 30; rad > 2; rad -= 3) {
            circle(cx, cy, rad, (uint16_t)(1 + rnd() % 15) * 0x1111);
        }
        if (++n == 40) {
            n = 0;
            XM_SYS_CTRL_L = 0x0F;
            vfill(0, 80 * 240 - 1, 0, 0, 0);
            blit_done();
        }
        r = nav();
        if (r == NAV_NEXT)
            break;
        if (r) {
            XM_SYS_CTRL_L = 0x0F;
            return r;
        }
    }
    XM_SYS_CTRL_L = 0x0F;

    cap_step("A Shuttle orbiter from a NASA model and a cube, turned in software.");
    vfill(BUF0, 80 * 240 - 1, 0, 0, 0);
    vfill(BUF1, 80 * 240 - 1, 0, 0, 0);
    blit_done();
    back = 0;
    ay = 0;
    ax = 0;
    sh = 0;
    n = 0;
    for (;;) {
        w = back ? BUF1 : BUF0;         /* draw in the one not on show */
        vfill(w, 80 * 240 - 1, 0, 0, 0);
        blit_done();
        pix_setup(w, 80);
        if (sh)
            shape_draw(cube_v, 8, cube_e, cube_c, 12, ay, ax);
        else
            shape_draw(shut_v, 96, shut_e, shut_c, 66, ay, ax);
        XM_SYS_CTRL_L = 0x0F;
        wait_vblank();
        xr_setw(XR_PA_DISP_ADDR, w);
        back ^= 1;
        ay += 3;
        ax += 2;
        if (++n == 100) {
            n = 0;
            sh = !sh;
        }
        r = nav();
        if (r == NAV_NEXT)
            break;
        if (r) {
            XM_SYS_CTRL_L = 0x0F;
            return r;
        }
    }
    XM_SYS_CTRL_L = 0x0F;

    cap_step("640 x 480 at 1 bit per pixel. Each 8 pixels carry their own 2 colors.");
    xr_setw(XR_PA_GFX_CTRL, GFX_BLANK);
    vfill(0, 80 * 480 - 1, 0, 0, 0);
    blit_done();
    pa_set(GFX_BITMAP | GFX_1BPP, 0, 0x0000, 80);
    /*
     * The shuttle if SHUTTLE.RAW is around, else the pattern below. A thin
     * colored line on black is the best thing you can put in this mode,
     * because each group of 8 pixels only has to hold black and one other
     * color. The pattern makes it look like a tile mode instead.
     */
    g_pic_name = "SHUTTLE RAW";
    if (!pic_find() || !pic_load(SHU_RECS)) {
        pattern_start_index = 0;
        color_start_value = 1;
        color_count = 0;
        pattern_len = sizeof(patterns);
        vaddr(0);
        for (y = 0; y < 480; y++) {
            pattern_row_index = pattern_start_index;
            color_row_value = color_start_value;
            flip_bits = (y >> 4) & 1;
            for (w = 0; w < 80; w++) {
                bits = patterns[pattern_row_index];
                if (flip_bits) bits = ~bits;
                XM_SETBH(XM_DATA, color_row_value);
                XM_SETBL(XM_DATA, bits & 0xFF);
                if (++pattern_row_index == 8) pattern_row_index = 0;
                if (++color_row_value == 16) color_row_value = 1;
            }
            if (++pattern_start_index == pattern_len) pattern_start_index = 0;
            if (++color_count == 32) {
                color_count = 0;
                if (++color_start_value == 16) color_start_value = 1;
            }
        }
    }
    g_pic_name = "PARROT  RAW";
    r = wait_nav();
    return r;
}

/*
 * Part 4 (and 8): tiles
 */
#define TILE_VRAM_BASE 0x8000
#define MAP_W 128
#define MAP_H 64

enum { T_SKY0, T_SKY1, T_SKY2, T_SKY3, T_NOISE, T_GRASS, T_BRICK, T_WAVE,
       T_FLOWER, T_ARROW, T_CLOUD, T_NTILES };

enum { B_SKY, B_GRASS, B_DIRT, B_STONE, B_WATER, B_FLOWER, B_ARROW, B_CLOUD };

static uint8_t tile_pix(uint8_t t, uint8_t x, uint8_t y)
{
    int dx, dy, d;
    switch (t) {
    case T_SKY0: return 2;
    case T_SKY1: return 5;
    case T_SKY2: return 8;
    case T_SKY3: return 11;
    case T_NOISE: return 6 + (rnd() & 3);
    case T_GRASS:
        if (y < 3)
            return ((x + y) & 1) ? 13 : 10;
        return 5 + (rnd() & 3);
    case T_BRICK:
        if (y == 3 || y == 7 || (x == 0 && y < 3) || (x == 4 && y > 3))
            return 3;
        return 9 + (rnd() & 1);
    case T_WAVE:
        return 7 + sintab[(uint8_t)(x * 32 + y * 40)] / 32;
    case T_FLOWER:
        dx = x * 2 - 7;
        dy = y * 2 - 7;
        d = dx * dx + dy * dy;
        if (d < 8)  return 15;
        if (d < 30) return 10 + ((x + y) & 1);
        return 3 + (rnd() & 3);
    case T_ARROW:
        if ((x == y && x > 0 && x < 7) || (x == 6 && y > 2 && y < 7) ||
            (y == 6 && x > 2 && x < 7))
            return 15;
        return 2;
    case T_CLOUD:
        dx = x * 2 - 7;
        dy = y * 2 - 9;
        d = dx * dx + dy * dy;
        if (d < 30) return 15 - d / 6;
        return 0;
    }
    return 0;
}

static void tiles_palette(void)
{
    static const uint16_t lo[8] = { 0x013, 0x020, 0x210, 0x222, 0x014, 0x030, 0x000, 0x58B };
    static const uint16_t hi[8] = { 0x8CF, 0x8F4, 0xA74, 0xAAB, 0x4AF, 0x5C3, 0xFFF, 0xFFF };
    uint8_t b, i;
    xr_addr(XR_COLOR_A_ADDR);
    for (b = 0; b < 8; b++) {
        for (i = 0; i < 16; i++) {
            if (b == B_FLOWER && i >= 8)
                XR_NEXT(mix(0x800, 0xFF4, (uint8_t)((i - 8) * 2)));
            else if (b == B_FLOWER)
                XR_NEXT(mix(lo[b], hi[b], (uint8_t)(i * 2)));
            else
                XR_NEXT(mix(lo[b], hi[b], i));
        }
    }
}

static uint16_t tword(uint8_t bank, uint8_t hmir, uint8_t vmir, uint8_t t)
{
    return ((uint16_t)bank << 12) | ((uint16_t)hmir << 11) | ((uint16_t)vmir << 10) | t;
}

static void tiles_setup(void)
{
    uint8_t t, x, y, c, r, h;
    uint16_t w;

    tiles_palette();
    /* tile images: 16 words each, 2 words per row of 8 pixels */
    blit_done();
    vaddr(TILE_VRAM_BASE);
    for (t = 0; t < T_NTILES; t++) {
        for (y = 0; y < 8; y++) {
            for (x = 0; x < 8; x += 4) {
                w = ((uint16_t)tile_pix(t, x, y) << 12) | ((uint16_t)tile_pix(t, x + 1, y) << 8) |
                    (tile_pix(t, x + 2, y) << 4) | tile_pix(t, x + 3, y);
                VPUT(w);
            }
        }
    }
    /* the map: 128 x 64 tiles of landscape */
    for (c = 0; c < MAP_W; c++) {
        h = 36 + sintab[(uint8_t)(c * 4)] / 12 + sintab[(uint8_t)(c * 11)] / 24;
        XM_SET(XM_WR_INCR, MAP_W);  /* write down the column */
        vaddr(c);
        for (r = 0; r < MAP_H; r++) {
            if (r < h) {
                if (r >= 42)
                    w = tword(B_WATER, (r + c) & 1, 0, T_WAVE);
                else if (r > 4 && r < 16 && ((c * 7 + r * 3) % 23) < 3)
                    w = tword(B_CLOUD, 0, 0, T_CLOUD);
                else
                    w = tword(B_SKY, 0, 0, T_SKY0 + (r < 10 ? 3 : r < 20 ? 2 : r < 30 ? 1 : 0));
            } else if (r == h) {
                w = ((c % 9) == 4) ? tword(B_FLOWER, 0, 0, T_FLOWER) : tword(B_GRASS, 0, 0, T_GRASS);
            } else if (r < h + 4) {
                w = tword(B_DIRT, c & 1, r & 1, T_NOISE);
            } else {
                w = tword(B_STONE, 0, 0, T_BRICK);
            }
            VPUT(w);
        }
    }
    XM_SET(XM_WR_INCR, 1);
    /* a sign of four mirrored arrows: one tile image, four ways round */
    for (y = 0; y < 2; y++) {
        vaddr((uint16_t)(20 + y) * MAP_W + 12);
        for (x = 0; x < 2; x++)
            VPUT(tword(B_ARROW, x == 0, y == 0, T_ARROW));
    }
}

static void tiles_view(int px, int py)
{
    wait_vblank();
    xr_addr(XR_PA_DISP_ADDR);
    XR_NEXT((uint16_t)(py >> 3) * MAP_W + (px >> 3));
    xr_addr(XR_PA_H_SCROLL);
    XR_NEXT((px & 7) * 2);
    XR_NEXT((py & 7) << 2);
}

static const uint16_t zoom_gfx[7] = {
    GFX_4BPP | GFX_H1 | GFX_V1, GFX_4BPP | GFX_H2 | GFX_V2,
    GFX_4BPP | GFX_H3 | GFX_V3, GFX_4BPP | GFX_H4 | GFX_V4,
    GFX_4BPP | GFX_H1 | GFX_V1, GFX_4BPP | GFX_H1 | GFX_V1,
    GFX_4BPP | GFX_H2 | GFX_V2
};
static const uint16_t zoom_fs[7] = { 0, 0, 0, 0, 0x0303, 0x0101, 0x0303 };
/* tile rows visible at each zoom, to pick a start row that stays on the map */
static const uint8_t zoom_rows[7] = { 60, 30, 20, 15, 45, 30, 23 };
static const char * const zoom_txt[7] = {
    "Pixel repeat 1x: 640 x 480.",
    "Pixel repeat 2x: 320 x 240.",
    "Pixel repeat 3x: 213 x 160.",
    "Pixel repeat 4x: 160 x 120.",
    "Fractional scale, repeat 1 pixel in 4: 480 x 360.",
    "Fractional scale, repeat 1 pixel in 2: 320 x 240.",
    "Repeat 2x and fractional 1 in 4 together: 240 x 180."
};

static uint8_t part_tiles(void)
{
    uint8_t r, z, manual, row0;
    int px, py, vx;
    uint16_t t0;

    cap_part(4);
    cap_step("Making the tiles and the map...");
    tiles_setup();
    pa_set(GFX_4BPP | GFX_H2 | GFX_V2, TILE_VRAM_BASE | TILE_VRAM | 7, 0x0000, MAP_W);
    cap_step("8 x 8 tiles, 16 colors, map 128 x 64. Arrow keys scroll it by single pixels.");
    px = 40;
    py = 120;
    vx = 1;
    manual = 0;
    for (;;) {
        if (!manual) {
            px += vx;
            if (px >= 680 || px <= 0)
                vx = -vx;
            py = 120 + sintab[(uint8_t)(px / 2)] / 2;
        }
        tiles_view(px, py);
        r = nav();
        if (r == NAV_NEXT)
            break;
        if (r)
            return r;
        if (g_key >= K_UP && g_key <= K_RIGHT) {
            manual = 1;
            if (g_key == K_LEFT && px >= 4) px -= 4;
            if (g_key == K_RIGHT && px <= 692) px += 4;
            if (g_key == K_UP && py >= 4) py -= 4;
            if (g_key == K_DOWN && py <= 260) py += 4;
        }
    }

    cap_step("");
    xr_setw(XR_PA_H_SCROLL, 0);
    xr_setw(XR_PA_V_SCROLL, 0);
    z = 0;
    for (;;) {
        row0 = 38 - zoom_rows[z] / 2;
        if (row0 > MAP_H - zoom_rows[z])
            row0 = MAP_H - zoom_rows[z];
        wait_vblank();
        xr_setw(XR_PA_DISP_ADDR, (uint16_t)row0 * MAP_W + 30);
        xr_setw(XR_PA_GFX_CTRL, zoom_gfx[z]);
        xr_setw(XR_PA_HV_FSCALE, zoom_fs[z]);
        cap_step(zoom_txt[z]);
        t0 = xm_timer();
        do {
            r = nav();
            if (r == NAV_NEXT) {
                xr_setw(XR_PA_HV_FSCALE, 0);
                return NAV_NEXT;
            }
            if (r)
                return r;
        } while ((uint16_t)(xm_timer() - t0) < 25000);
        if (++z == 7)
            z = 0;
    }
}

/*
 * Part 5: two playfields and blending
 */
#define PB_BASE 0x4000

static void pb_label(uint16_t y, const char *s)
{
    vfill(PB_BASE + y * 160, 159, 9, 0, 0x6666);
    bm4_text(PB_BASE, 160, 8, y + 1, 15, 0xFF, s);
}

static uint8_t part_blend(void)
{
    static const char * const pct[4] = { "100%", " 75%", " 50%", " 25%" };
    uint8_t r, i, t, step, a;
    int dx, dy, dxw;

    /* playfield A: the moving rainbow pattern, 160 x 120 at 4x */
    pal_buf_rainbow(0);
    pal_cycle(0);
    pa_set(GFX_BITMAP | GFX_8BPP | GFX_H4 | GFX_V4, 0, 0x0000, 80);
    plasma_draw(0x0000);

    /* playfield B: 640 x 240, 16 colors, panels of different alpha.
     * Full width, so the labels come out 8x16 like the captions in the
     * other parts. At 320 they were 16x16 and the title ran off the end. */
    xr_addr(XR_COLOR_B_ADDR);
    XR_NEXT(0x0000);                /* 0 see-through           */
    XR_NEXT(0xFF00);                /* 1 red, alpha 15         */
    XR_NEXT(0xB0F0);                /* 2 green, alpha 11       */
    XR_NEXT(0x700F);                /* 3 blue, alpha 7         */
    XR_NEXT(0x3FF0);                /* 4 yellow, alpha 3       */
    XR_NEXT(0x0FFF);                /* 5 white, alpha animated */
    XR_NEXT(0xB000);                /* 6 dark glass for text   */
    for (i = 7; i < 15; i++)
        XR_NEXT(0);
    XR_NEXT(0xFFFF);                /* 15 solid white          */

    pb_set(GFX_BITMAP | GFX_4BPP | GFX_V2, 0, PB_BASE, 160);
    vfill(PB_BASE, 159, 239, 0, 0);
    for (i = 0; i < 4; i++) {
        vfill(PB_BASE + 50 * 160 + 8 + i * 38, 31, 99, 128, (uint16_t)(i + 1) * 0x1111);
        bm4_text(PB_BASE, 160, 80 + i * 152, 154, 15, 0xFF, pct[i]);
    }
    vfill(PB_BASE + 175 * 160, 159, 29, 0, 0x5555);
    bm4_text(PB_BASE, 160, 296, 186, 15, 0xFF, "fading");
    pb_label(4, "Part 5 of 9:  Two playfields and blending");

    t = 0;
    for (step = 0; step < 3; step++) {
        if (step == 0) {
            pb_label(220, "Playfield B is glass over A. Each color has its own alpha.");
        } else if (step == 1) {
            pal_buf_rainbow(0x8000);
            pb_label(220, "Additive blending: B adds light to A instead of covering it.");
        } else {
            pal_buf_rainbow(0);
            pb_label(220, "Playfield B scrolls on its own, over playfield A.");
        }
        for (;;) {
            a = sintab[(uint8_t)(t * 3)] / 9 + 14;   /* 0..28 -> 0..15 */
            a >>= 1;
            wait_vblank();
            pal_cycle(t);
            xr_setw(XR_COLOR_B_ADDR + 5, ((uint16_t)a << 12) | 0x0FFF);
            if (step == 2) {
                dx = sintab[t] / 2;
                dy = sintab[(uint8_t)(t * 2)] / 9;
                dxw = (dx + 3) >> 2;
                xr_setw(XR_PB_DISP_ADDR, PB_BASE - dy * 160 - dxw);
                xr_setw(XR_PB_H_SCROLL, (uint16_t)(dxw * 4 - dx));
            }
            t += 1;
            r = nav();
            if (r == NAV_NEXT)
                break;
            if (r)
                return r;
        }
    }
    return NAV_NEXT;
}

/*
 * Part 6, last step: a racing road
 *
 * The idea is from the racing demo in Daniel Cliche's XoseraLab. The road
 * is one straight picture, three screens wide, drawn once. The copper picks
 * where every line of it starts, so sliding the far lines more than the near
 * ones bends the road. The moving stripes are two sets of colors: the copper
 * picks a set for each line by changing the color base.
 *
 * Playfield B is caption text at the top and bottom, but the copper turns it
 * into a bitmap for the lines in between that hold the car. The car is drawn
 * once as well, and moves by changing where its lines start.
 *
 * Lines 0-143 sky, 144-207 hills, 208-447 road (119 rows of 2 lines,
 * and the last one shown twice).
 * All positions are in 1/64 pixel, so the high byte is a count of words and
 * the top 3 bits of the low byte are the fine scroll.
 */
/* The racing road in part 6. One entry for each line, used by xlow.asm. */
struct road_row {
    uint8_t  z;                     /* depth, for the stripes              */
    uint8_t  fog;                   /* color set for this distance         */
    uint16_t x;                     /* start of the line, 1/64 pixel       */
    uint16_t bend;                  /* how far one step of curve moves it  */
};
extern struct road_row road_tab[];
extern uint16_t road_cop_a, road_cop_b, road_base;
extern uint8_t  road_dist;
extern void road_push(void);
extern void road_left(void);
extern void road_right(void);

#define RD_ROWS  119
#define RD_SPLIT 72                 /* road row where the car lines start */
#define RD_LL    240                /* words in a road line, 960 pixels   */
#define RD_PIC   0x0000
#define CAR_LL   160
#define CAR_ROWS 48
#define CAR_PIC  0x7080             /* 3 pictures: left, straight, right  */
#define HILL_LL  210                /* 512 pixels, then the start again   */
#define HILL_H   32
#define HILL_PIC 0xCA80
#define SKY_PIC  0xE4C0             /* one line of color 0                */

#define RD_GFX   (GFX_BITMAP | GFX_4BPP | GFX_H2)
#define CAR_GFX  (0x1000 | GFX_BITMAP | GFX_4BPP | GFX_H2 | GFX_V2)

#define SPEED_MAX 768

static const struct { int8_t curve; int len; } track[] = {
    {   0, 300 }, {  24, 400 }, {   0, 150 }, { -36, 500 }, { 12, 300 },
    {  36, 400 }, { -24, 400 }, {   0, 300 }, { -12, 400 }, { 30, 300 }
};
#define NTRACK (sizeof(track) / sizeof(track[0]))

/* The car from behind, as boxes: first row, last row, left, right, color.
 * Sideways positions are from the middle of the car. */
static const int8_t car_box[][5] = {
    { 38, 41, -34,  34, 1 },        /* shadow            */
    { 28, 39, -31, -20, 2 },        /* tires             */
    { 28, 39,  20,  31, 2 },
    {  4,  5, -14,  14, 4 },        /* roof              */
    {  6,  8, -17,  17, 3 },
    {  9, 11, -19,  19, 3 },
    { 12, 14, -21,  21, 3 },
    {  7,  9, -14,  14, 6 },        /* rear window       */
    { 10, 13, -16,  16, 5 },
    { 15, 16, -30,  30, 4 },        /* body              */
    { 17, 30, -32,  32, 3 },
    { 19, 23, -29, -17, 8 },        /* lights            */
    { 19, 23,  17,  29, 8 },
    { 20, 21, -27, -19, 9 },
    { 20, 21,  19,  27, 9 },
    { 21, 26,  -8,   8, 7 },        /* plate             */
    { 23, 24,  -6,   6, 2 },
    { 28, 32, -32,  32, 10 },       /* bumper            */
    { 33, 35, -19,  19, 2 }
};

/* A run of 4-bit pixels, x0 up to but not including x1. */
static void hspan(uint16_t line, uint16_t x0, uint16_t x1, uint8_t color)
{
    uint16_t c = (uint16_t)color * 0x1111, n;
    uint8_t m0 = 0x0F >> (x0 & 3), m1 = (uint8_t)~(0x0F >> (x1 & 3)) & 0x0F;
    if (x0 >= x1)
        return;
    n = (x1 >> 2) - (x0 >> 2);
    vaddr(line + (x0 >> 2));
    if (!n) {
        XM_SYS_CTRL_L = m0 & m1;
        VPUT(c);
    } else {
        XM_SYS_CTRL_L = m0;
        VPUT(c);
        XM_SYS_CTRL_L = 0x0F;
        while (--n)
            VPUT(c);
        if (m1) {
            XM_SYS_CTRL_L = m1;
            VPUT(c);
        }
    }
    XM_SYS_CTRL_L = 0x0F;
}

static void road_draw(void)
{
    static uint8_t hh[512];         /* height of the far hills    */
    uint16_t line, x, w;
    uint8_t y, k, n, h, half;
    int skew;
    const int8_t *b;

    vfill(RD_PIC, RD_LL * RD_ROWS - 1, 0, 0, 0x1111);
    vfill(CAR_PIC, CAR_LL * CAR_ROWS * 3 - 1, 0, 0, 0);
    vfill(SKY_PIC, 81, 0, 0, 0);
    blit_done();

    line = RD_PIC;
    for (y = 0; y < RD_ROWS; y++) {
        half = y + 5;
        n = half + (half >> 2);     /* outside of the edge stripe */
        hspan(line, 480 - n, 480 + n, 2);
        hspan(line, 480 - half, 480 + half, 3);
        k = half / 24;
        if (k)
            hspan(line, 480 - k, 480 + k, 4);
        line += RD_LL;
    }

    for (n = 0; n < 3; n++) {
        for (k = 0; k < sizeof(car_box) / 5; k++) {
            b = car_box[k];
            for (y = b[0]; y <= (uint8_t)b[1]; y++) {
                skew = 0;           /* lean the top over in a turn */
                if (y < 32)
                    skew = ((32 - y) >> 2) * ((int)n - 1);
                hspan(CAR_PIC + ((uint16_t)n * CAR_ROWS + y + 2) * CAR_LL,
                      320 + b[2] + skew, 320 + b[3] + skew, b[4]);
            }
        }
    }

    for (x = 0; x < 512; x++)
        hh[x] = 17 + sintab[(uint8_t)(x >> 1)] / 16 +
                sintab[(uint8_t)(x + (x >> 1))] / 25;
    line = HILL_PIC;
    for (y = HILL_H; y; y--) {
        vaddr(line);
        for (x = 0; x < 512;) {
            w = 0;
            do {
                h = hh[x];
                w <<= 4;
                if (y <= h)         /* near hills are the far ones, moved */
                    w |= (y <= (uint8_t)(hh[(x + 200) & 511] >> 1)) ? 6 : 5;
                x++;
            } while (x & 3);
            VPUT(w);
        }
        line += HILL_LL;
    }
    blit(0, 0, 0, HILL_LL - 82, HILL_PIC, HILL_LL - 82, HILL_PIC + 128,
         0xFF00, HILL_H - 1, 81);
    blit_done();
}

/* Six sets of 16 colors: two for the stripes, times three for distance. */
static void road_colors(void)
{
    static const uint16_t lo[7] = { 0, 0x2A2, 0xD11, 0x555, 0xEEE, 0x768, 0x364 };
    static const uint16_t hi[7] = { 0, 0x181, 0xEEE, 0x444, 0x444, 0x768, 0x364 };
    static const uint16_t car[11] = {
        0x0000, 0x8000, 0xF111, 0xFC11, 0xFF55, 0xF124, 0xF36A, 0xFFF8,
        0xF700, 0xFF40, 0xF333
    };
    uint16_t m, a, b;
    uint8_t k, i;
    for (k = 0; k < 3; k++) {
        for (i = 0; i < 7; i++) {
            m = mix(lo[i], hi[i], 7);
            a = mix(lo[i], m, k * 15 / 2);
            b = mix(hi[i], m, k * 15 / 2);
            xr_setw(XR_COLOR_A_ADDR + k * 32 + i, a);
            xr_setw(XR_COLOR_A_ADDR + k * 32 + 16 + i, b);
        }
    }
    xr_addr(XR_COLOR_B_ADDR + 0x10);
    xr_write_words(car, 11);
}

static uint16_t cop_at;             /* copper address of the next word */

static void cop1(uint16_t w)
{
    XR_NEXT(w);
    cop_at++;
}

static void cop_set(uint16_t reg, uint16_t v)
{
    cop1(reg);
    cop1(v);
}

static uint16_t rd_hill_at, rd_car_at;  /* where the moving values are */

static void road_copper(void)
{
    uint8_t i;

    xr_setw(XR_COPP_CTRL, 0);
    xr_addr(XR_COPPER_ADDR);
    cop_at = XR_COPPER_ADDR;
    for (i = 0; i < 26; i++) {              /* sky color, every 8 lines */
        cop1(COP_VPOS((uint16_t)i * 8));
        if (i == 18) {
            cop_set(XR_PA_GFX_CTRL, RD_GFX | GFX_V2);
            rd_hill_at = cop_at;
            cop_set(XR_PA_LINE_ADDR, HILL_PIC);
            cop_set(XR_PA_H_SCROLL, 0);
            cop_set(XR_PA_LINE_LEN, HILL_LL);
        }
        cop_set(XR_COLOR_A_ADDR, (i < 13) ? mix(0x05B, 0x4AF, i + 2)
                                          : mix(0x4AF, 0xFEC, i - 11));
    }
    cop1(COP_VPOS(208));
    cop_set(XR_PA_LINE_LEN, 0);
    road_cop_a = cop_at;                    /* road_push fills these in */
    for (i = 0; i < RD_SPLIT; i++) {
        cop_set(XR_PA_GFX_CTRL, RD_GFX);
        cop_set(XR_PA_LINE_ADDR, RD_PIC);
        cop_set(XR_PA_H_SCROLL, 0);
        cop1(COP_HPOS(COP_H_EOL));
        cop1(COP_HPOS(COP_H_EOL));
    }
    cop_set(XR_PB_GFX_CTRL, CAR_GFX);       /* playfield B is the car */
    rd_car_at = cop_at;
    cop_set(XR_PB_LINE_ADDR, CAR_PIC);
    cop_set(XR_PB_H_SCROLL, 0);
    cop_set(XR_PB_LINE_LEN, CAR_LL);
    road_cop_b = cop_at;
    for (; i < RD_ROWS; i++) {
        cop_set(XR_PA_GFX_CTRL, RD_GFX);
        cop_set(XR_PA_LINE_ADDR, RD_PIC);
        cop_set(XR_PA_H_SCROLL, 0);
        cop1(COP_HPOS(COP_H_EOL));
        cop1(COP_HPOS(COP_H_EOL));
    }
    /* Text again from line 448. The card picks text or bitmap for a line as
     * soon as the line before it ends, so change over 2 lines early, where
     * the car picture is empty. Tile height 1 keeps it on the top line of
     * the letters until then. */
    cop_set(XR_PB_TILE_CTRL, FONT_ST_8X16);
    cop_set(XR_PB_GFX_CTRL, GFX_1BPP);
    cop1(COP_HPOS(COP_H_EOL));
    cop1(COP_HPOS(COP_H_EOL));
    cop_set(XR_PB_TILE_CTRL, FONT_ST_8X16 | 15);
    cop_set(XR_PB_LINE_ADDR, CAP_MAP + 28 * 80);
    cop_set(XR_PB_H_SCROLL, 0);
    cop_set(XR_PB_LINE_LEN, 80);
    cop1(COP_VPOS(480));
    cop_set(XR_PA_GFX_CTRL, RD_GFX);        /* ready for the next frame */
    cop_set(XR_PA_H_SCROLL, 0);
    cop1(COP_END());
}

static uint8_t road_step(void)
{
    uint8_t r, i, seg, tick, lean, hands;
    int curve, target, seg_left, speed, goal, car, push, d;
    uint16_t dist, acc, heading, at;
    uint32_t c;
    char line[24];

    video_reset();
    cap_part(6);
    cap_step("Drawing the road and the car...");
    road_colors();
    road_draw();
    pa_set(RD_GFX, 0, SKY_PIC, 0);

    for (i = 0; i < RD_ROWS; i++) {
        d = RD_ROWS - 1 - i;
        c = (uint32_t)(d * d) * d;          /* how far one step of curve */
        road_tab[i].bend = (uint16_t)(c * 40 / 205379UL);   /* moves it  */
        road_tab[i].x = 20480;
        road_tab[i].z = (uint8_t)(6900 / (i + 5));
        road_tab[i].fog = (i < 14) ? 0x40 : (i < 32) ? 0x20 : 0;
    }
    road_base = RD_PIC;
    road_dist = 0;
    road_copper();
    road_push();
    wait_vblank();
    xr_setw(XR_COPP_CTRL, 0x8000);
    cap_step("One still picture of a road. The copper bends it, line by line. Arrows drive.");

    curve = target = 0;
    seg = 0;
    seg_left = track[0].len;
    speed = 0;
    goal = SPEED_MAX;
    car = push = 0;
    dist = acc = heading = 0;
    tick = hands = lean = 0;
    for (;;) {
        wait_vblank();
        /* The copper gets to the road 8 ms from now, so there is time to
         * change its list before it reads it. */
        at = HILL_PIC + ((heading >> 8) & 127);
        xr_setw(rd_hill_at + 1, at);
        xr_setw(rd_hill_at + 3, (heading & 255) >> 5);
        at = 10240 - car;
        xr_setw(rd_car_at + 1, CAR_PIC + (uint16_t)lean * (CAR_LL * CAR_ROWS) + (at >> 8));
        xr_setw(rd_car_at + 3, (at & 255) >> 5);
        road_dist = dist >> 8;
        road_push();

        tick++;
        if (speed < goal) speed += 4;
        if (speed > goal) speed -= 8;
        if ((car > 7000 || car < -7000) && speed > 256)
            speed -= 16;                    /* on the grass */
        if (speed < 0) speed = 0;
        dist += speed;
        acc += speed;
        seg_left -= acc >> 8;
        acc &= 255;
        if (seg_left <= 0) {
            if (++seg == NTRACK)
                seg = 0;
            seg_left = track[seg].len;
            target = track[seg].curve;
        }
        if ((tick & 1) && speed > 128) {
            if (curve < target) { curve++; road_right(); }
            if (curve > target) { curve--; road_left(); }
        }
        d = curve * (speed >> 5);
        heading += d >> 2;

        /* Someone at the wheel: a turn pushes the car to the outside.
         * No arrow key for 5 seconds and it steers itself. */
        if (hands) {
            if (tick & 1)
                hands--;
            car -= d >> 4;
            if (push > 0) { push--; car += 192; }
            if (push < 0) { push++; car -= 192; }
            lean = (push > 0) ? 2 : (push < 0) ? 0 : 1;
        } else {
            car += (curve * 64 - car) / 16;
            lean = (curve > 9) ? 2 : (curve < -9) ? 0 : 1;
        }
        if (car > 8300) car = 8300;
        if (car < -8300) car = -8300;

        if (!(tick & 15)) {
            strcpy(line, " Speed ");
            strcat(line, u2s(speed >> 2));
            strcat(line, "  ");
            cap_puts(2, 2, ATTR(1, 15), line);
        }

        r = nav();
        if (r)
            return r;
        if (g_key == K_LEFT || g_key == K_RIGHT) {
            push = (g_key == K_LEFT) ? -12 : 12;
            hands = 150;
        }
        if (g_key == K_UP && goal < SPEED_MAX) goal += 128;
        if (g_key == K_DOWN && goal > 0) goal -= 128;
    }
}

/*
 * Part 6: the copper
 */
static uint8_t part_copper(void)
{
    static const uint16_t bar_col[4] = { 0xF44, 0x4F4, 0x48F, 0xFC2 };
    static uint16_t barc[4][24];
    static uint16_t bg[CT_N];
    uint8_t r, t, k, step;
    int pos, j;

    cap_part(6);
    xr_setw(XR_PA_GFX_CTRL, GFX_BLANK);
    map_big(CAP_MAP, 8, 8, 0x3020, "COPPER");
    for (k = 0; k < 4; k++)
        for (j = 0; j < 24; j++)
            barc[k][j] = dim(bar_col[k], (uint8_t)(sintab[(uint8_t)(j * 128 / 24)] / 8 + 1));
    for (j = 0; j < CT_N; j++)
        bg[j] = ((uint16_t)(j / 60) << 8) | (5 - j / 60);
    memcpy(ctab_a, bg, sizeof(bg));
    for (j = 0; j < CT_N; j++)
        ctab_b[j] = 0xCFFF;
    copper_start();

    t = 0;
    for (step = 0; step < 3; step++) {
        if (step == 0) {
            cap_step("The copper sets the background color every 2 lines. The CPU moves the bars.");
        } else if (step == 1) {
            cap_step("Now it also sets the color of the letters, line by line.");
        } else {
            /* Point the second table at the fine scroll register instead of
             * a color, so every line gets its own sideways shift. Put a flat
             * 16 in the table first, or one frame of color values lands in
             * the scroll register. Word 7 of the copper list is the address
             * that COP_MOVM writes to. */
            for (j = 0; j < CT_N; j++)
                ctab_b[j] = 16;
            copper_push();
            xr_setw(XR_COPPER_ADDR + 7, XR_PB_H_SCROLL);
            cap_step("The same list, but now it shifts each line sideways and the text waves.");
        }
        for (;;) {
            memcpy(ctab_a, bg, sizeof(bg));
            for (k = 0; k < 4; k++) {
                pos = 108 + (sintab[(uint8_t)(t * 2 + k * 40)] * 3) / 4;
                for (j = 0; j < 24; j++)
                    ctab_a[pos + j] = barc[k][j];
            }
            if (step == 1) {
                ctab_rainbow_b(t * 3, 0xC000);
            } else if (step == 2) {
                for (j = 0; j < CT_N; j++)
                    ctab_b[j] = 16 + sintab[(uint8_t)(j * 3 + t * 5)] / 10;
            }
            copper_push();
            t++;
            r = nav();
            if (r == NAV_NEXT)
                break;
            if (r)
                return r;
        }
    }
    return road_step();
}

/*
 * Part 7: the blitter
 */
#define BGBUF  0x9600
#define BALL   0xE100
#define NBALLS 12

static const uint16_t blit_shift[4] = { 0xF000, 0x7801, 0x3C02, 0x1E03 };

static void ball_make(void)
{
    int x, y, dx, dy, d, hx, hy, h, s;
    uint16_t w;
    blit_done();
    vaddr(BALL);
    for (y = 0; y < 32; y++) {
        for (x = 0; x < 32; x += 4) {
            w = 0;
            for (d = 0; d < 4; d++) {
                dx = (x + d) * 2 - 31;
                dy = y * 2 - 31;
                s = 0;
                if (dx * dx + dy * dy <= 900) {
                    hx = dx + 10;
                    hy = dy + 10;
                    h = hx * hx + hy * hy;
                    s = 7 - (h * 7) / 2400;
                    if (s < 1) s = 1;
                }
                w = (w << 4) | s;
            }
            VPUT(w);
        }
    }
}

static uint16_t exp_color[16] = {
    0x0000, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555, 0x6666, 0x7777,
    0x8888, 0x9999, 0xAAAA, 0xBBBB, 0xCCCC, 0xDDDD, 0xEEEE, 0xFFFF
};

static uint8_t part_blitter(void)
{
    static int bx[NBALLS], by[NBALLS], vx[NBALLS], vy[NBALLS];
    uint8_t r, i, back;
    uint16_t band, old;
    char line[60];

    cap_part(7);
    xr_addr(XR_COLOR_A_ADDR);
    XR_NEXT(0x112);
    XR_NEXT(0x300); XR_NEXT(0x500); XR_NEXT(0x800); XR_NEXT(0xA20);
    XR_NEXT(0xC40); XR_NEXT(0xE84); XR_NEXT(0xFDB);
    XR_NEXT(0x335);
    XR_NEXT(0x003); XR_NEXT(0x005); XR_NEXT(0x018); XR_NEXT(0x23A);
    XR_NEXT(0x45C); XR_NEXT(0x88E); XR_NEXT(0xCDF);
    pa_set(GFX_BITMAP | GFX_4BPP | GFX_H2 | GFX_V2, 0, BUF0, 80);

    cap_step("Rectangles filled by the blitter. The Z180 sets only 6 of its 10 registers.");
    uint16_t count = 0;
    uint16_t t0 = xm_timer();
    vfill_rect_setup();
    for (;;) {
        uint16_t x = rnd() % 80;
        uint16_t w = 1 + rnd() % 20;
        if (x + w > 80) w = 80 - x;
        uint16_t y = rnd() % 240;
        uint16_t h = 1 + rnd() % 60;
        if (y + h > 240) h = 240 - y;
        vfill_rect(BUF0 + y * 80 + x, w - 1, h - 1, 80 - w, exp_color[rnd() & 15]);
        count++;
        if ((uint16_t)(xm_timer() - t0) >= 10000) {
            strcpy(line, "Rectangles per second: ");
            strcat(line, u2s(count));
            strcat(line, "     ");
            cap_puts(26, 2, ATTR(1, 15), line);
            count = 0;
            t0 = xm_timer();
        }
        r = nav();
        if (r == NAV_NEXT)
            break;
        if (r)
            return r;
    }

    cap_bar(26, 0, "");
    cap_step("Logic: the blitter reads the picture, XORs it and writes it back.");
    band = 0;
    old = 0xFFFF;
    for (;;) {
        wait_vblank();
        if (old != 0xFFFF)          /* put the old band back */
            blit(0, 0, 0xFFFF, 0, BUF0 + old * 80, 0, BUF0 + old * 80, 0xFF00, 23, 79);
        blit(0, 0, 0xFFFF, 0, BUF0 + band * 80, 0, BUF0 + band * 80, 0xFF00, 23, 79);
        old = band;
        band += 2;
        if (band > 216)
            band = 0;
        r = nav();
        if (r == NAV_NEXT)
            break;
        if (r)
            return r;
    }

    cap_step("12 balls with see-through edges, shifted to any pixel, double buffered.");
    blit_done();
    for (uint16_t y = 0; y < 15; y++)        /* checkerboard background, 16 x 16 */
        for (uint16_t x = 0; x < 20; x++)
            vfill(BGBUF + y * 16 * 80 + x * 4, 3, 15, 76, ((x + y) & 1) ? 0x8888 : 0x0000);
    ball_make();
    for (uint16_t i = 0; i < NBALLS; i++) {
        bx[i] = rnd() % 280;
        by[i] = rnd() % 200;
        vx[i] = 1 + (rnd() & 3);
        vy[i] = 1 + (rnd() & 3);
        if (rnd() & 1) vx[i] = -vx[i];
        if (rnd() & 1) vy[i] = -vy[i];
    }
    back = 1;
    for (;;) {
        uint16_t w = back ? BUF1 : BUF0;
        blit(0, 0, 0, 0, BGBUF, 0, w, 0xFF00, 0, 80 * 240 - 1);
        for (i = 0; i < NBALLS; i++) {
            blit(0x0010, 0, (i & 1) ? 0x8888 : 0, 0xFFFF, BALL, 80 - 9,
                 w + by[i] * 80 + (bx[i] >> 2), blit_shift[bx[i] & 3], 31, 8);
            bx[i] += vx[i];
            by[i] += vy[i];
            if (bx[i] < 0 || bx[i] > 320 - 36) { vx[i] = -vx[i]; bx[i] += vx[i]; }
            if (by[i] < 8 || by[i] > 240 - 40) { vy[i] = -vy[i]; by[i] += vy[i]; }
        }
        blit_done();
        wait_vblank();
        xr_setw(XR_PA_DISP_ADDR, w);
        back ^= 1;
        r = nav();
        if (r)
            return r;
    }
}

/*
 * Part 8: the pointer sprite
 */
static const char * const arrow_art[19] = {
    "1...............",
    "11..............",
    "121.............",
    "1221............",
    "12221...........",
    "122221..........",
    "1222221.........",
    "12222221........",
    "122222221.......",
    "1222222221......",
    "12222222221.....",
    "12222221111.....",
    "1222122221......",
    "122113221.......",
    "121..12221......",
    "11...12221......",
    "1.....12221.....",
    "......12221.....",
    ".......111......"
};

static uint8_t part_pointer(void)
{
    uint8_t r, y, x, k;
    uint16_t w;
    int px, py;
    char line[40], c;

    cap_part(8);
    cap_step("Making the tiles and the map...");
    tiles_setup();
    pa_set(GFX_4BPP | GFX_H2 | GFX_V2, TILE_VRAM_BASE | TILE_VRAM | 7, 20 * MAP_W + 4, MAP_W);

    /* pointer colors: color A 0xF1-0xF3 (select 0xF in POINTER_V) */
    xr_setw(XR_COLOR_A_ADDR + 0xF1, 0x000);
    xr_setw(XR_COLOR_A_ADDR + 0xF2, 0xFFF);
    xr_setw(XR_COLOR_A_ADDR + 0xF3, 0xF80);
    xr_addr(XR_POINTER_ADDR);
    for (y = 0; y < 32; y++) {
        for (x = 0; x < 32; x += 4) {
            w = 0;
            for (k = 0; k < 4; k++) {
                c = '.';
                if (y < 19 && x + k < 16)
                    c = arrow_art[y][x + k];
                w = (w << 4) | (c == '.' ? 0 : c - '0');
            }
            XR_NEXT(w);
        }
    }
    cap_step("A 32 x 32 pointer in 15 colors, on top of playfield A. Use the arrow keys.");
    px = 304;
    py = 224;
    for (;;) {
        wait_vblank();
        xr_setw(XR_POINTER_H, 154 + px);
        xr_setw(XR_POINTER_V, 0xF000 | py);
        r = nav();
        if (r)
            return r;
        if (g_key >= K_UP && g_key <= K_RIGHT) {
            if (g_key == K_LEFT && px >= 8) px -= 8;
            if (g_key == K_RIGHT && px <= 600) px += 8;
            if (g_key == K_UP && py >= 8) py -= 8;
            if (g_key == K_DOWN && py <= 440) py += 8;
            strcpy(line, "Pointer at ");
            strcat(line, u2s(px));
            strcat(line, ", ");
            strcat(line, u2s(py));
            strcat(line, "    ");
            cap_puts(26, 2, ATTR(1, 15), line);
        }
    }
}

/*
 * Part 9: four-channel sound
 */
#define WAVE_BASE 0xE000
#define AUD_CLOCK_NOTE(n) note_period[(n) - NOTE_LO]

static int8_t wave[4][64];
static const char * const wave_name[4] = {
    "Channel 0: square wave, bass",
    "Channel 1: triangle wave, chord, left",
    "Channel 2: sawtooth wave, chord, right",
    "Channel 3: sine wave, tune, panning"
};
static const char * const note_name[12] = {
    "C ", "C#", "D ", "D#", "E ", "F ", "F#", "G ", "G#", "A ", "A#", "B "
};
static const uint8_t chord[4][3] = { {60, 64, 67}, {57, 60, 64}, {53, 57, 60}, {55, 59, 62} };
static const uint8_t bass_root[4] = { 36, 45, 41, 43 };
static const char * const chord_name[4] = {
    "Chord: C major", "Chord: A minor", "Chord: F major", "Chord: G major"
};
static const uint8_t arp_pat[8] = { 0, 1, 2, 1, 0, 1, 2, 1 };

static void aud_note(uint8_t ch, uint8_t note, uint8_t l, uint8_t r)
{
    xr_addr(XR_AUD0_VOL + ch * 4);
    XR_NEXT(((uint16_t)l << 8) | r);
    XR_NEXT(0x8000 | AUD_CLOCK_NOTE(note));     /* restart at the new pitch */
}

static void aud_vol(uint8_t ch, uint8_t l, uint8_t r)
{
    xr_setw(XR_AUD0_VOL + ch * 4, ((uint16_t)l << 8) | r);
}

static void meter(uint8_t ch, uint8_t level)
{
    uint16_t top = 28 + ch * 48;
    uint8_t h = level >> 2;         /* 0..32 */
    vfill(top * 80 + 74, 3, 31, 76, 0x0000);
    if (h)
        vfill((top + 32 - h) * 80 + 74, 3, h - 1, 76, (uint16_t)(ch + 9) * 0x1111);
}

static void show_note(uint8_t ch, uint8_t note)
{
    char s[5];
    s[0] = note_name[note % 12][0];
    s[1] = note_name[note % 12][1];
    s[2] = '0' + (note / 12 - 1);
    s[3] = 0;
    bm4_text(0, 80, 264, 40 + ch * 48, 15, 0, s);
}

static uint8_t part_sound(void)
{
    uint8_t r, ch, i, ci, st, arp_v, bass_v, n, pan;
    uint16_t t0, tick0, y0;
    int s;

    cap_part(9);
    pa_set(GFX_BITMAP | GFX_4BPP | GFX_H2 | GFX_V2, 0, 0x0000, 80);
    xr_addr(XR_COLOR_A_ADDR + 9);
    XR_NEXT(0xF84); XR_NEXT(0x8F4); XR_NEXT(0x4CF); XR_NEXT(0xF4F);

    /* the four waveforms, 64 signed 8-bit samples each */
    for (i = 0; i < 64; i++) {
        wave[0][i] = i < 32 ? 80 : -80;
        wave[1][i] = i < 32 ? -96 + i * 6 : 96 - (i - 32) * 6;
        wave[2][i] = -96 + i * 3;
        wave[3][i] = (sintab[(uint8_t)(i * 4)] * 3) / 4;
    }
    blit_done();
    vaddr(WAVE_BASE);
    for (ch = 0; ch < 4; ch++)
        for (i = 0; i < 64; i += 2)
            VPUT(((uint16_t)(uint8_t)wave[ch][i] << 8) | (uint8_t)wave[ch][i + 1]);

    /* draw them */
    for (ch = 0; ch < 4; ch++) {
        y0 = 28 + ch * 48;
        bm4_text(0, 80, 8, y0 - 10, 7, 0xFF, wave_name[ch]);
        vfill(y0 * 80 + 2, 63, 31, 16, 0x1111 * 8);
        for (i = 0; i < 64; i++) {
            s = 16 - wave[ch][i] / 8;
            vfill((y0 + s) * 80 + 2 + i, 0, 1, 79, (uint16_t)(ch + 9) * 0x1111);
        }
    }
    xr_setw(XR_COLOR_A_ADDR + 8, 0x223);

    /* channel set-up: 32 words (64 samples) from VRAM, looping */
    for (ch = 0; ch < 4; ch++) {
        xr_addr(XR_AUD0_VOL + ch * 4);
        XR_NEXT(0);
        XR_NEXT(1000);
        XR_NEXT(31);
        XR_NEXT(WAVE_BASE + ch * 32);
    }
    xr_setw(XR_AUD_CTRL, 1);
    cap_step("Four channels play sampled waves from video memory. Listen at the audio jack.");

    ci = 0;
    st = 0;
    arp_v = 0;
    bass_v = 0;
    pan = 0;
    t0 = xm_timer() - 2500;
    tick0 = xm_timer();
    for (;;) {
        if ((uint16_t)(xm_timer() - t0) >= 2500) {          /* every 250 ms */
            t0 += 2500;
            if (st == 0) {
                cap_bar(26, ATTR(1, 15), chord_name[ci]);
                aud_note(1, chord[ci][1] - 12, 0x30, 0x0C);
                aud_note(2, chord[ci][2] - 12, 0x0C, 0x24);
                show_note(1, chord[ci][1] - 12);
                show_note(2, chord[ci][2] - 12);
                meter(1, 0x30 * 2);
                meter(2, 0x24 * 2);
            }
            if (st == 0 || st == 4) {
                n = bass_root[ci] + (st == 4 ? 12 : 0);
                bass_v = 0x50;
                aud_note(0, n, bass_v, bass_v);
                show_note(0, n);
            }
            n = chord[ci][arp_pat[st]] + (st >= 4 ? 12 : 0);
            arp_v = 0x64;
            aud_note(3, n, arp_v, arp_v);
            show_note(3, n);
            if (++st == 8) {
                st = 0;
                if (++ci == 4)
                    ci = 0;
            }
        }
        if ((uint16_t)(xm_timer() - tick0) >= 200) {        /* every 20 ms */
            tick0 += 200;
            arp_v = arp_v - (arp_v >> 3);
            bass_v = bass_v > 2 ? bass_v - 2 : 0;
            pan += 3;
            s = sintab[pan];
            aud_vol(3, (uint8_t)(((uint16_t)arp_v * (128 + s)) >> 8),
                       (uint8_t)(((uint16_t)arp_v * (128 - s)) >> 8));
            aud_vol(0, bass_v, bass_v);
            meter(0, bass_v);
            meter(3, arp_v);
        }
        r = nav();
        if (r) {
            xr_setw(XR_AUD_CTRL, 0);
            for (ch = 0; ch < 4; ch++)
                aud_vol(ch, 0, 0);
            return r;
        }
    }
}

/*
 * Main
 */
typedef uint8_t (*part_fn)(void);

static const part_fn parts[NPARTS] = {
    part_title, part_text, part_color, part_pixels, part_tiles,
    part_blend, part_copper, part_blitter, part_pointer, part_sound
};

int main(int argc, char **argv)
{
    uint8_t p, r, i, d, serial_only;
    const char *o;

    serial_only = 0;
    g_attract = 0;
    g_pic_drive = 0;                /* 0 means the drive you are logged into */
    for (i = 1; i < (uint8_t)argc; i++) {
        o = argv[i];
        if (o[0] && o[1] == ':' && !o[2]) {
            d = (uint8_t)o[0];
            if (d >= 'a')
                d -= 32;
            if (d >= 'A' && d <= 'P')
                g_pic_drive = d - 'A' + 1;
            continue;
        }
        for (; *o; o++) {
            if (*o == 'S' || *o == 's')
                serial_only = 1;
            if (*o == 'A' || *o == 'a')
                g_attract = 1;
        }
    }

    con_puts("XDEMO: Xosera demo. Resetting the video card...\r\n");
    if (g_attract)
        con_puts("Attract mode: it steps along on its own. Any key takes over.\r\n");
    keys_init(serial_only);
    if (!xos_reset()) {
        con_puts("The Xosera card did not answer after its reset.\r\n");
        con_puts("Check that it is at I/O $A0. Press reset if the screen stays blank.\r\n");
        hb_vdaini(0);
        return 1;
    }
    read_card_info();
    make_rainbow();

    p = 0;
    attract_clear();
    for (;;) {
        video_reset();
        r = parts[p]();
        if (r == NAV_QUIT)
            break;
        if (r == NAV_JUMP && g_jump < NPARTS)
            p = g_jump;
        else if (++p == NPARTS)
            p = 0;
    }

    xos_reset();
    /* RomWBW shows VRAM as a 640 x 400 bitmap under its text and does not
     * clear it, so clear it here or the screen comes back gray. */
    vfill(0x0000, 0xFFFF, 0, 0, 0);
    blit_done();
    hb_vdaini(0);
    con_puts("\033[2J\033[H");
    con_puts("XDEMO finished. The screen is back with RomWBW.\r\n");
    return 0;
}
