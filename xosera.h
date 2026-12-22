/*
 * xosera.h - Xosera registers for a Z80/Z180 on an 8-bit bus
 *
 * Register map and copper macros come from REFERENCE.md and
 * xosera_m68k_defs.h in the Xosera project, v0.40 (git 088eca8).
 * Xosera is Copyright (c) 2020 Xark, MIT license.
 * https://github.com/XarkLabs/Xosera
 *
 * Each 16-bit XM register n is two I/O ports: XOS_BASE + 2n is the high
 * byte and XOS_BASE + 2n + 1 is the low byte. Do the high byte first,
 * both ways. Most registers act on the low byte write, and the timer
 * latches its low byte when you read the high one.
 */
#ifndef XOSERA_H
#define XOSERA_H

#include <stdint.h>

/* Has to match J4 on the card and XOS_BASE in the RomWBW config.
 * If you change it, change it in xlow.asm too. */
#define XOS_BASE 0xA0

/* Main registers, as byte ports */
__sfr __at (XOS_BASE + 0x00) XM_SYS_CTRL_H;
__sfr __at (XOS_BASE + 0x01) XM_SYS_CTRL_L;
__sfr __at (XOS_BASE + 0x02) XM_INT_CTRL_H;
__sfr __at (XOS_BASE + 0x03) XM_INT_CTRL_L;
__sfr __at (XOS_BASE + 0x04) XM_TIMER_H;
__sfr __at (XOS_BASE + 0x05) XM_TIMER_L;
__sfr __at (XOS_BASE + 0x06) XM_RD_XADDR_H;
__sfr __at (XOS_BASE + 0x07) XM_RD_XADDR_L;
__sfr __at (XOS_BASE + 0x08) XM_WR_XADDR_H;
__sfr __at (XOS_BASE + 0x09) XM_WR_XADDR_L;
__sfr __at (XOS_BASE + 0x0A) XM_XDATA_H;
__sfr __at (XOS_BASE + 0x0B) XM_XDATA_L;
__sfr __at (XOS_BASE + 0x0C) XM_RD_INCR_H;
__sfr __at (XOS_BASE + 0x0D) XM_RD_INCR_L;
__sfr __at (XOS_BASE + 0x0E) XM_RD_ADDR_H;
__sfr __at (XOS_BASE + 0x0F) XM_RD_ADDR_L;
__sfr __at (XOS_BASE + 0x10) XM_WR_INCR_H;
__sfr __at (XOS_BASE + 0x11) XM_WR_INCR_L;
__sfr __at (XOS_BASE + 0x12) XM_WR_ADDR_H;
__sfr __at (XOS_BASE + 0x13) XM_WR_ADDR_L;
__sfr __at (XOS_BASE + 0x14) XM_DATA_H;
__sfr __at (XOS_BASE + 0x15) XM_DATA_L;
__sfr __at (XOS_BASE + 0x16) XM_DATA_2_H;
__sfr __at (XOS_BASE + 0x17) XM_DATA_2_L;
__sfr __at (XOS_BASE + 0x18) XM_PIXEL_X_H;
__sfr __at (XOS_BASE + 0x19) XM_PIXEL_X_L;
__sfr __at (XOS_BASE + 0x1A) XM_PIXEL_Y_H;
__sfr __at (XOS_BASE + 0x1B) XM_PIXEL_Y_L;
__sfr __at (XOS_BASE + 0x1C) XM_UART_H;
__sfr __at (XOS_BASE + 0x1D) XM_UART_L;
__sfr __at (XOS_BASE + 0x1E) XM_FEATURE_H;
__sfr __at (XOS_BASE + 0x1F) XM_FEATURE_L;

/* Write a 16-bit value to a main register: high byte, then low byte. */
#define XM_SET(reg, v) do { uint16_t _xv = (v); \
    reg##_H = (uint8_t)(_xv >> 8); reg##_L = (uint8_t)_xv; } while (0)
#define XM_SETBH(reg, v) do { reg##_H = (uint8_t)(v); } while (0)
#define XM_SETBL(reg, v) do { reg##_L = (uint8_t)(v); } while (0)

/* XM_SYS_CTRL high byte status bits */
#define SYS_MEM_WAIT  0x80
#define SYS_BLIT_FULL 0x40
#define SYS_BLIT_BUSY 0x20
#define SYS_HBLANK    0x08
#define SYS_VBLANK    0x04
#define SYS_PIX_NOMSK 0x02
#define SYS_PIX_8BMSK 0x01

/* Extended (XR) registers and memory */
#define XR_VID_CTRL     0x00
#define XR_COPP_CTRL    0x01
#define XR_AUD_CTRL     0x02
#define XR_SCANLINE     0x03
#define XR_VID_LEFT     0x04
#define XR_VID_RIGHT    0x05
#define XR_POINTER_H    0x06
#define XR_POINTER_V    0x07

#define XR_PA_GFX_CTRL  0x10
#define XR_PA_TILE_CTRL 0x11
#define XR_PA_DISP_ADDR 0x12
#define XR_PA_LINE_LEN  0x13
#define XR_PA_HV_FSCALE 0x14
#define XR_PA_H_SCROLL  0x15
#define XR_PA_V_SCROLL  0x16
#define XR_PA_LINE_ADDR 0x17
#define XR_PB_GFX_CTRL  0x18
#define XR_PB_TILE_CTRL 0x19
#define XR_PB_DISP_ADDR 0x1A
#define XR_PB_LINE_LEN  0x1B
#define XR_PB_HV_FSCALE 0x1C
#define XR_PB_H_SCROLL  0x1D
#define XR_PB_V_SCROLL  0x1E
#define XR_PB_LINE_ADDR 0x1F

/* Audio channel n registers: XR_AUD0_xxx + 4 * n */
#define XR_AUD0_VOL     0x20
#define XR_AUD0_PERIOD  0x21
#define XR_AUD0_LENGTH  0x22
#define XR_AUD0_START   0x23

#define XR_BLIT_CTRL    0x40
#define XR_BLIT_ANDC    0x41
#define XR_BLIT_XOR     0x42
#define XR_BLIT_MOD_S   0x43
#define XR_BLIT_SRC_S   0x44
#define XR_BLIT_MOD_D   0x45
#define XR_BLIT_DST_D   0x46
#define XR_BLIT_SHIFT   0x47
#define XR_BLIT_LINES   0x48
#define XR_BLIT_WORDS   0x49

#define XR_TILE_ADDR    0x4000  /* 0x4000-0x53FF tile memory            */
#define XR_COLOR_A_ADDR 0x8000  /* 256 ARGB words, color map A          */
#define XR_COLOR_B_ADDR 0x8100  /* 256 ARGB words, color map B          */
#define XR_POINTER_ADDR 0x8200  /* 256 words, 32x32 4-bit pointer image  */
#define XR_COPPER_ADDR  0xC000  /* 0xC000-0xC5FF copper memory           */
#define XV_INFO_ADDR    0xC580  /* build information text after a reset  */

/* Built-in fonts in tile memory, as loaded by a card reset */
#define FONT_ST_8X16    0x4000
#define FONT_ST_8X8     0x4800
#define FONT_PC_8X8     0x4C00
#define FONT_HEX_8X8    0x5000

/* GFX_CTRL fields */
#define GFX_1BPP    0x00
#define GFX_4BPP    0x10
#define GFX_8BPP    0x20
#define GFX_BITMAP  0x40
#define GFX_BLANK   0x80
#define GFX_H1      0x00
#define GFX_H2      0x04
#define GFX_H3      0x08
#define GFX_H4      0x0C
#define GFX_V1      0x00
#define GFX_V2      0x01
#define GFX_V3      0x02
#define GFX_V4      0x03

/* TILE_CTRL fields */
#define TILE_VRAM     0x0100   /* tile images in VRAM, not tile memory  */
#define TILE_MAP_TMEM 0x0200   /* tile map in tile memory, not VRAM     */

/* Copper instructions (from xosera_m68k_defs.h) */
#define COP_RA      0x800
#define COP_RA_SUB  0x801
#define COP_RA_CMP  0x7FF
#define COP_H_EOL   0x7FF
#define COP_V_EOF   0x3FF
#define COP_SETM_OP 0x1000
/* each of these expands to the words of one instruction, for an array */
#define COP_MOVI(val, xadr)  ((xadr) & 0xCFFF), (val)
#define COP_MOVM(cadr, xadr) (0x1000 | ((cadr) & 0x0FFF)), (xadr)
#define COP_HPOS(h)          (0x2000 | ((h) & 0x07FF))
#define COP_VPOS(v)          (0x2800 | ((v) & 0x07FF))
#define COP_BRGE(cadr)       (0xF000 | ((cadr) & 0x07FF))
#define COP_BRLT(cadr)       (0xF800 | ((cadr) & 0x07FF))
#define COP_LDM(cadr)        (0x1000 | ((cadr) & 0x0FFF)), COP_RA
#define COP_STM(cadr)        (0x1000 | COP_RA), (((cadr) & 0x07FF) | 0xC000)
#define COP_ADDI(val)        COP_RA_SUB, ((uint16_t)(0 - (val)))
#define COP_CMPI(val)        (0xC000 | COP_RA_CMP), (val)
#define COP_END()            COP_VPOS(COP_V_EOF)

/* Helpers in xlow.asm */
/* Write count words from src to XM_XDATA (XR memory, address auto-steps). */
extern void xr_write_words(const uint16_t *src, uint16_t count) __smallc;
/* Write count words from src to XM_DATA (VRAM, steps by XM_WR_INCR). */
extern void xm_write_words(const uint16_t *src, uint16_t count) __smallc;
/* Write count long words from src to XM_DATA/XM_DATA2 (VRAM, steps by XM_WR_INCR). */
extern void xm_write_long_words(const uint16_t *src, uint16_t count) __smallc;
/* RomWBW HBIOS calls. Units are HBIOS character or video unit numbers. */
extern uint8_t hb_cist(uint8_t unit) __z88dk_fastcall;    /* chars waiting */
extern uint8_t hb_cin(uint8_t unit) __z88dk_fastcall;     /* read a char   */
extern uint8_t hb_ciodev(uint8_t unit) __z88dk_fastcall;  /* attribute byte */
extern uint8_t hb_ciocnt(void);                           /* char unit count */
extern void    hb_vdaini(uint8_t unit) __z88dk_fastcall;  /* reset video unit */
/* Interrupts off for a card reset; then clear the card's interrupt latch
 * with one acknowledge cycle and turn interrupts back on. See xlow.asm. */
extern void    int_off(void);
extern void    int_ack_on(void);

#endif
