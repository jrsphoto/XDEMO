;
; xlow.asm - fast VRAM writes and HBIOS calls for xdemo.c
;
; smallc functions get their arguments on the stack, last one nearest the
; return address. fastcall functions get their one argument in HL.
;

	SECTION	code_user

	defc	XOS_BASE   = $A0		; same as in xosera.h
	defc	XDATA_H    = XOS_BASE + $0A	; XM_XDATA high byte
	defc	XDATA_L    = XOS_BASE + $0B	; XM_XDATA low byte
	defc	DATA_H     = XOS_BASE + $14	; XM_DATA high byte
	defc	DATA_L     = XOS_BASE + $15	; XM_DATA low byte
	defc	DATA_2_H   = XOS_BASE + $16 ; XM_DATA high byte
	defc	DATA_2_L   = XOS_BASE + $17 ; XM_DATA low byte

	PUBLIC	_xr_write_words
	PUBLIC	_xm_write_words
	PUBLIC	_xm_write_long_words
	PUBLIC	_hb_cist
	PUBLIC	_hb_cin
	PUBLIC	_hb_ciodev
	PUBLIC	_hb_ciocnt
	PUBLIC	_hb_vdaini

; Fetch (src, count) from the stack: HL = src, BC = count.
; Stack on entry to the caller's function: ret, count, src.
getargs:
	ld	hl,4		; skip our own return address and the caller's
	add	hl,sp
	ld	c,(hl)
	inc	hl
	ld	b,(hl)		; BC = count
	inc	hl
	ld	e,(hl)
	inc	hl
	ld	d,(hl)		; DE = src
	ex	de,hl		; HL = src
	ret

; void xr_write_words(const uint16_t *src, uint16_t count) __smallc
_xr_write_words:
	call	getargs
xrw_loop:
	ld	a,b
	or	c
	ret	z
	inc	hl
	ld	a,(hl)		; high byte first
	out	(XDATA_H),a
	dec	hl
	ld	a,(hl)		; low byte writes the word
	out	(XDATA_L),a
	inc	hl
	inc	hl
	dec	bc
	jr	xrw_loop

; void xm_write_words(const uint16_t *src, uint16_t count) __smallc
_xm_write_words:
	call	getargs
xmw_loop:
	ld	a,b
	or	c
	ret	z
	inc	hl
	ld	a,(hl)
	out	(DATA_H),a
	dec	hl
	ld	a,(hl)
	out	(DATA_L),a
	inc	hl
	inc	hl
	dec	bc
	jr	xmw_loop

; void xm_write_long_words(const uint16_t *src, uint16_t count) __smallc
_xm_write_long_words:
	call    getargs
xmwl_loop:
	ld	a,b
	or	c
	ret	z
	ld	a,(hl)
	out	(DATA_H),a
	inc	hl
	ld	a,(hl)
	out	(DATA_L),a
	inc	hl
	ld	a,(hl)
	out	(DATA_2_H),a
	inc	hl
	ld	a,(hl)
	out	(DATA_2_L),a
	inc	hl
	dec	bc
	jr	xmwl_loop

; HBIOS is called with RST 08, function in B, unit in C.
; IX and IY are saved because the C library may rely on them.

; uint8_t hb_cist(uint8_t unit) __z88dk_fastcall
; Returns the number of characters waiting.
_hb_cist:
	push	ix
	push	iy
	ld	c,l
	ld	b,$02		; BF_CIOIST
	rst	$08
	pop	iy
	pop	ix
	ld	l,a
	ld	h,0
	ret

; uint8_t hb_cin(uint8_t unit) __z88dk_fastcall
; Waits for and returns one character.
_hb_cin:
	push	ix
	push	iy
	ld	c,l
	ld	b,$00		; BF_CIOIN
	rst	$08
	pop	iy
	pop	ix
	ld	l,e
	ld	h,0
	ret

; uint8_t hb_ciodev(uint8_t unit) __z88dk_fastcall
; Returns the device attribute byte. Top two bits 11 = terminal.
_hb_ciodev:
	push	ix
	push	iy
	ld	c,l
	ld	b,$06		; BF_CIODEVICE
	rst	$08
	pop	iy
	pop	ix
	ld	l,c
	ld	h,0
	ret

; uint8_t hb_ciocnt(void)
; Returns the number of character units.
_hb_ciocnt:
	push	ix
	push	iy
	ld	bc,$F800	; BF_SYSGET, BF_SYSGET_CIOCNT
	rst	$08
	pop	iy
	pop	ix
	ld	l,e
	ld	h,0
	ret

; void hb_vdaini(uint8_t unit) __z88dk_fastcall
; Asks the video driver to set its unit up again (mode 0, no font).
_hb_vdaini:
	push	ix
	push	iy
	ld	c,l
	ld	b,$40		; BF_VDAINI
	ld	e,0
	ld	hl,0
	rst	$08
	pop	iy
	pop	ix
	ret

; Interrupts around a card reset
;
; The card latches the FPGA interrupt pin in U5 (74LS74), which pulls /INT
; low through Q1. That pin goes high while the FPGA reloads, so resetting
; the card sets the latch. Only a bus reset or an interrupt acknowledge
; clears it, and RomWBW has no handler for it, so you get BAD INT.
;
; int_off asks HBIOS which interrupt mode it runs in, then turns
; interrupts off. Call it before the reset.
;
; int_ack_on takes the pending interrupt once in IM 1 with just a RET at
; 0038h, which clears the latch. Then it puts 0038h and the interrupt mode
; back the way RomWBW had them.

	PUBLIC	_int_off
	PUBLIC	_int_ack_on

_int_off:
	push	ix
	push	iy
	ld	bc,$FC00	; BF_SYSINT, BF_SYSINT_INFO
	rst	$08		; D = interrupt mode
	pop	iy
	pop	ix
	di
	ld	a,d
	ld	(intmode),a
	ret

_int_ack_on:
	di
	ld	a,(intmode)
	cp	3		; Z280 mode 3, leave it alone
	jr	z,ack_ei
	ld	a,($0038)
	ld	(save38),a
	ld	a,$C9		; RET, comes back with interrupts still off
	ld	($0038),a
	im	1
	ei
	ld	b,0
ack_wait:
	djnz	ack_wait	; pending /INT gets taken in here
	di
	ld	a,(save38)
	ld	($0038),a
	ld	a,(intmode)
	or	a
	ret	z		; RomWBW built without interrupts, leave them off
	cp	2
	jr	nz,ack_ei	; mode 1, already there
	im	2
ack_ei:
	ei
	ret

; The racing road at the end of part 6
;
; Everything about one line of the road is 6 bytes in _road_tab:
;   0 depth, 1 color set for that distance, 2-3 where the line starts in
;   1/64 pixel, 4-5 how far one step of curve moves it. Same as struct
;   road_row in xdemo.c.

	SECTION	code_user

	defc	XADDR_H    = XOS_BASE + $08	; XM_WR_XADDR high byte
	defc	XADDR_L    = XOS_BASE + $09	; XM_WR_XADDR low byte
	defc	ROAD_ROWS  = 119			; same as RD_ROWS in xdemo.c
	defc	ROAD_SPLIT = 72			; same as RD_SPLIT in xdemo.c

	PUBLIC	_road_push
	PUBLIC	_road_left
	PUBLIC	_road_right
	PUBLIC	_road_tab
	PUBLIC	_road_cop_a
	PUBLIC	_road_cop_b
	PUBLIC	_road_base
	PUBLIC	_road_dist

; void road_push(void)
; Writes the copper instructions for every road line, 8 words for each:
; color set, line address, fine scroll, then wait for the end of 2 lines.
_road_push:
	ld	hl,(_road_cop_a)
	ld	a,h
	out	(XADDR_H),a
	ld	a,l
	out	(XADDR_L),a
	ld	hl,_road_tab
	ld	de,(_road_base)
	ld	a,(_road_dist)
	ld	c,a
	ld	b,ROAD_SPLIT
	call	rp_row
	ld	a,(_road_cop_b+1)
	out	(XADDR_H),a
	ld	a,(_road_cop_b)
	out	(XADDR_L),a
	ld	b,ROAD_ROWS-ROAD_SPLIT

rp_row:
	xor	a
	out	(XDATA_H),a
	ld	a,$10			; PA_GFX_CTRL
	out	(XDATA_L),a
	ld	a,(hl)			; depth + distance driven picks the stripe
	add	a,c
	and	$10
	inc	hl
	or	(hl)
	out	(XDATA_H),a		; color base
	ld	a,$54			; bitmap, 4 bits, pixels 2 wide
	out	(XDATA_L),a

	xor	a
	out	(XDATA_H),a
	ld	a,$17			; PA_LINE_ADDR
	out	(XDATA_L),a
	inc	hl
	inc	hl
	ld	a,(hl)			; whole words
	add	a,e
	ld	a,d
	adc	a,0
	out	(XDATA_H),a
	ld	a,(hl)
	add	a,e
	out	(XDATA_L),a
	ld	a,e			; next line of the picture
	add	a,240
	ld	e,a
	jr	nc,rp_nc
	inc	d
rp_nc:
	xor	a
	out	(XDATA_H),a
	ld	a,$15			; PA_H_SCROLL
	out	(XDATA_L),a
	xor	a
	out	(XDATA_H),a
	dec	hl
	ld	a,(hl)			; top 3 bits are the fine scroll
	rlca
	rlca
	rlca
	and	7
	out	(XDATA_L),a

	ld	a,$27			; HPOS end of line, twice
	out	(XDATA_H),a
	ld	a,$FF
	out	(XDATA_L),a
	ld	a,$27
	out	(XDATA_H),a
	ld	a,$FF
	out	(XDATA_L),a
	inc	hl
	inc	hl
	inc	hl
	inc	hl
	djnz	rp_row
	ret

; void road_right(void), void road_left(void)
; Bend the road one step. For a bend to the right the picture has to start
; further left.
_road_right:
	ld	hl,_road_tab+2
	ld	b,ROAD_ROWS
rr_row:
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	inc	hl
	ld	a,e
	sub	(hl)
	ld	e,a
	inc	hl
	ld	a,d
	sbc	a,(hl)
	dec	hl
	dec	hl
	ld	(hl),a
	dec	hl
	ld	(hl),e
	ld	de,6
	add	hl,de
	djnz	rr_row
	ret

_road_left:
	ld	hl,_road_tab+2
	ld	b,ROAD_ROWS
rl_row:
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	inc	hl
	ld	a,e
	add	a,(hl)
	ld	e,a
	inc	hl
	ld	a,d
	adc	a,(hl)
	dec	hl
	dec	hl
	ld	(hl),a
	dec	hl
	ld	(hl),e
	ld	de,6
	add	hl,de
	djnz	rl_row
	ret

	SECTION	bss_user
save38:	defs	1
intmode: defs	1
_road_tab:	defs	ROAD_ROWS*6
_road_cop_a:	defs	2
_road_cop_b:	defs	2
_road_base:	defs	2
_road_dist:	defs	1
