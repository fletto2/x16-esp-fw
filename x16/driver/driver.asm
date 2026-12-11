; vim: set syntax=64tass
; SPDX-License-Identifier: MIT


	.align $4000
driver	.block
	.logical $c000
	.dsection hdr
        .dsection code
	.fill $ffd2 - *, ?
	.dsection jmptab
	.endlogical

	.section hdr
	.text "DOSXT"
	.text "CALYPSO  "
	.endsection

        DOS_BANK = 2
        ieee_status = $0287
        ram_bank = 0
        rom_bank = 1
	bank_save = $93
	mousey = $a88c
	mousex = $a88a

        .section code
spi_init:
	pla
	#disable_cs
	stz $af00
	lda #1
	sta spi_mutex

	; Enable CS
	#enable_cs

	; CMD = Rd_BUF
	lda #2
	sta VERA_SPI_DATA

	; ADDR = 9
	#wait_busy_or_nop
	lda #9
	sta VERA_SPI_DATA

	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA

	; DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	#disable_cs
	lda VERA_SPI_DATA
	stz spi_mutex
	cmp #$42
	beq +
	; Magic number $42 not correct
	; 1 = Device not available
	lda #1
	pha
	jmp ext_ret
	; 0 = Device available
+	lda #0
	pha

	ldx #af06_data_len
	ldy #0
-	lda af06_data, y
	sta $af06, y
	iny
	dex
	bne -
	; enable hooks after the stub is copied (IRQ calls it)
	lda #3
	sta $af00

	jmp ext_ret

af06_data:
	.logical $af06
	jmp af06_get_keyboard
	jmp af06_get_mouse
	jmp af06_set_leds
af06_get_keyboard:
	lda rom_bank
	pha
	lda #31
	sta rom_bank
	php
	sei
	lda spi_mutex
	bne af06_nomutex
	lda #$01
	sta spi_mutex
	plp
	jsr spi_get_keyboard
	; $afff = 1 -> reset X16
	lda $afff
	cmp #1
	bne af06_done
	sec
	.byte $fb	; xce
	stz rom_bank
	jmp ($fffc)
	bra af06_done
af06_get_mouse:
	lda rom_bank
	pha
	lda #31
	sta rom_bank
	php
	sei
	lda spi_mutex
	bne af06_nomutex
	lda #$01
	sta spi_mutex
	plp
	jsr spi_get_mouse
	bra af06_done
af06_set_leds:
	; X = keyboard LEDs state
	lda rom_bank
	pha
	lda #31
	sta rom_bank
	php
	sei
	lda spi_mutex
	bne af06_nomutex
	lda #$01
	sta spi_mutex
	plp
	jsr spi_set_leds
	bra af06_done
af06_nomutex:
	stz $af05
	plp
	pla
	sta rom_bank
	rts
af06_done:
	stz spi_mutex
	pla
	sta rom_bank
	rts
	.endlogical
af06_data_len = * - af06_data

BANKING_START .macro
	lda ram_bank
	sta bank_save
	stz ram_bank
.endmacro

BANKING_END .macro
	pha
	lda bank_save
	sta ram_bank
	pla
.endmacro

spi_secnd:
	#BANKING_START
	lda #1
	sta spi_mutex
	lda #4
	pha
	jmp spi_txrx

spi_tksa:
	#BANKING_START
	lda #1
	sta spi_mutex
	lda #1
	pha
	jmp spi_txrx

spi_acptr:
	#BANKING_START
	lda #1
	sta spi_mutex
        pla
	lda #0
	pha
	lda #7
	pha
	jmp spi_txrx

spi_ciout:
	#BANKING_START
	lda #1
	sta spi_mutex
	lda #6
	pha
	jmp spi_txrx

spi_untlk:
	#BANKING_START
	lda #1
	sta spi_mutex
        pla
	lda #0
	pha
	lda #2
	pha
	jmp spi_txrx

spi_unlsn:
	#BANKING_START
	lda #1
	sta spi_mutex
        pla
	lda #0
	pha
	lda #5
	pha
	jmp spi_txrx

spi_listn:
	#BANKING_START
	lda #1
	sta spi_mutex
	stz esp_dead
	lda #3
	pha
	jmp spi_txrx

spi_talk:
	BANKING_START
	lda #1
	sta spi_mutex
	stz esp_dead
	lda #0
	pha
	jmp spi_txrx

spi_txrx:
	#spi_start_request_or txrx_no_ready

	; Garbage padding bytes
	pha
	pha

	; Send 4 byte request
	ldx #4
	#wait_busy
-	pla
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	dex
	bne -

	#spi_end_request
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	#spi_start_response_or txrx_no_reply

	#wait_busy_or_nop
	; Receive 2 byte response
	ldx #2
	#wait_busy
-	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	pha
	dex
	bne -

	#spi_end_response

	clc
	pla
	sta ieee_status
	stz spi_mutex
	#BANKING_END
	jmp ext_ret

; ESP timeout: return "device not present" (ST = $C0), one data byte on
; the stack, C clear. Releases spi_mutex.
txrx_no_ready:
	pla			; the command; its data byte stays
	bra txrx_fail
txrx_no_reply:
	lda #0
	pha
txrx_fail:
	; not present + EOI, so a LOAD/read loop stops
	lda #$c0
	sta ieee_status
	stz spi_mutex
	#BANKING_END
	clc
	jmp ext_ret

; Read and ack a stale reply (spi_poll_status). Clobbers A, keeps X/Y.
spi_drain_reply:
	#spi_drain_reply_code

; MACPTR/MCIOUT fail path: nothing transferred (X = Y = 0), "device not
; present", C clear. Releases spi_mutex.
xfer_fail:
	ldx #0
	ldy #0
	lda #$c0		; not present + EOI: LOAD/SAVE stop here
	sta ieee_status
	clc
	phx
	phy
	pha
	#BANKING_START
	stz spi_mutex
	#BANKING_END
	jmp ext_ret

spi_macptr: .block
	#BANKING_START
	lda #1
	sta spi_mutex
	#BANKING_END
        pla
        ply
	sty krn_ptr1+1
        plx
	stx krn_ptr1
	php			; the caller's C (don't increment)
	pha			; count

	; Buffers 62-63 = "LF": firmware can send the length before the
	; data, so only that many bytes get stored
	#begin_cs
	lda #2			; Rd_BUF
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	lda #62
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA	; DUMMY
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	ldx VERA_SPI_DATA
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	cpx #$4c
	bne +
	cmp #$46
	bne +
	ldx #$4c		; ask for a length-first reply
	bra ++
+	ldx #3			; default padding
+	#disable_cs		; clobbers A
	pla			; count
	plp
	phx			; the flag, for the reply
        pha
	php
	pha

	lda #9
	pha

	#spi_start_request_or no_ready

	; Padding bytes: the second one asks for a length-first reply
	tsx
	lda $0105,x
	pha
	pha

	; Send 4 byte request
	ldx #4
	#wait_busy
-	pla
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	dex
	bne -

	#spi_end_request
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	#spi_start_response_or no_reply

	; Enable auto-tx
	#enable_cs_autotx

	; Start auto-tx
	ldx VERA_SPI_DATA

	plp			; C: don't increment the address
	plx			; bytes asked for
	pla			; flag
	eor #$4c
	beq lenfirst

	jsr store

	; Receive length low
	#wait_busy
	ldx VERA_SPI_DATA

	; Receive length high
	#wait_busy_or_nop
	ldy VERA_SPI_DATA

	; Disable auto-tx
	#wait_busy_or_nop
	#disable_autotx

	#wait_busy
	; Receive status
	lda VERA_SPI_DATA
	sta ieee_status
	bra received

lenfirst:
	; length, status, then exactly that many bytes
	lda VERA_SPI_DATA
	tax			; length low
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	tay			; length high
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta ieee_status
	; at most 256; a dropped request answers length $8000
	php			; C: don't increment, for store
	cpy #2
	bcs badlen
	cpy #1
	bne lenok
	cpx #0
	beq lenok
badlen:
	plp
	lda #$c0
	sta ieee_status
	ldx #0
	ldy #0
	phx
	phy
	bra none
lenok:
	plp
	phx
	phy
	tya
	beq short
	ldx #0			; 256
	bra some
short:
	txa
	beq none
some:
	ldy krn_ptr1+1
	jsr store
none:
	#wait_busy_or_nop
	#disable_autotx
	ply
	plx

received:
	#spi_end_response

	clc
	lda ieee_status
        phx
        phy
        pha
	#BANKING_START
	stz spi_mutex
	#BANKING_END
        jmp ext_ret

; Store X bytes (0 = 256) from the auto-tx stream at krn_ptr1. C set: all
; at the same address. Y: krn_ptr1's high byte. Clobbers A, X, Y.
store:
	bcs noinc
	cpy #$BF
	bne nowrap

	; will wrap on bank
-	#wait_busy
	lda VERA_SPI_DATA
	sta (krn_ptr1)
	inc krn_ptr1
	bne ++
	stz krn_ptr1
	lda krn_ptr1+1
	cmp #$BF
	bne +
	lda #$A0
	sta krn_ptr1+1
	inc ram_bank
	bra ++
+	ina
	sta krn_ptr1+1
+	dex
	bne -
	rts

nowrap:
	; will not wrap on bank
	ldy #0
-	#wait_busy
	lda VERA_SPI_DATA
	sta (krn_ptr1), y
	iny
	bne +
	inc krn_ptr1+1
+	dex
	bne -
	rts

noinc:
	; will not increment dest addr
-	#wait_busy
	lda VERA_SPI_DATA
	sta (krn_ptr1)
	dex
	bne -
	rts

no_ready:
	pla			; command
	pla			; count
no_reply:
	plp
	pla			; count
	pla			; flag
	jmp xfer_fail
        .endblock

; a - bytes
; x - lo
; y - hi
spi_mciout: .block
	#BANKING_START
	lda #1
	sta spi_mutex
	#BANKING_END
	pla
        ply
        sty krn_ptr1+1
        plx
        stx krn_ptr1
        pha
	php
	pha

	#spi_start_request_or no_ready

	#wait_busy_or_nop
	sta VERA_SPI_DATA	; junk
	#wait_busy_or_nop
	sta VERA_SPI_DATA	; junk
	#wait_busy_or_nop
	lda #8			; MCIOUT
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	plx
	stx VERA_SPI_DATA	; length

	plp
	bcs noinc
	cpy #$BF
	bne nowrap

	; Send 'A'-byte request (will wrap on bank)
-	lda (krn_ptr1)
	sta VERA_SPI_DATA
	inc krn_ptr1
	bne ++
	lda krn_ptr1+1
	cmp #$BF
	bne +
	lda #$A0
	sta krn_ptr1+1
	inc ram_bank
	bra ++
+	ina
	sta krn_ptr1+1
+	dex
	bne -
	bra pad

	; Send 'A'-byte request (will not wrap on bank)
nowrap:
	ldy #0
-	lda (krn_ptr1), y
	sta VERA_SPI_DATA
	iny
	bne +
	inc krn_ptr1+1
+	dex
	bne -
	bra pad

noinc:
	; Send 'A'-byte request (will not increment dest addr)
-	lda (krn_ptr1)
	sta VERA_SPI_DATA
	dex
	bne -

pad:
	; Need to pad to 4 bytes to appease DMA controller
	pla
	and #%00000111
	beq +
-	sta VERA_SPI_DATA
	ina
	and #%00000111
	bne -
+
	#spi_end_request
	#spi_start_response_or xfer_fail

	; Enable auto-tx
	#enable_cs_autotx
	lda VERA_SPI_DATA

	; Receive length low
	#wait_busy_or_nop
	ldx VERA_SPI_DATA

	; Receive length high
	#wait_busy_or_nop
	ldy VERA_SPI_DATA

	; Disable auto-tx
	#wait_busy_or_nop
	#disable_autotx

	; Receive status
	lda VERA_SPI_DATA
	sta ieee_status

	#spi_end_response

	clc
        phx
        phy
        pha
	#BANKING_START
	stz spi_mutex
	#BANKING_END
        jmp ext_ret

no_ready:
	pla			; count
	plp
	pla			; count
	jmp xfer_fail
        .endblock

spi_get_keyboard .block
	; Enable CS
	#begin_cs
	; CMD = Rd_BUF
	lda #2
	sta VERA_SPI_DATA
	; ADDR = 1
	#wait_busy_or_nop
	lda #1
	sta VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta $af01
	beq +
	lda #1
	sta $af05

+	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta $afff

	; Disable CS
	#disable_cs
	#wait_busy_or_nop
	; Enable CS
	#enable_cs
	; CMD = CMD9
	lda #9
	sta VERA_SPI_DATA
	; ADDR = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; DATA = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	; Disable CS
	#disable_cs

	; anything but 1 is a bad read, not a reset request
	lda $afff
	cmp #1
	bne +
	jmp spi_wait_reset
+	stz $afff
	jmp screen_poll
	.endblock

; Screen dump for the UDP debug port. ESP buffer byte 20 = row+1 requests
; a row of the layer 1 text map, sent as two Wr_BUF chunks at 21:
; tag (row, bit 7 = second half) + 40 screen codes. One row per frame.
; Rows past 59 are ignored. Runs in the IRQ, so VERA address/ctrl are
; saved and restored. Clobbers A, X, Y.
screen_poll .block
	#begin_cs
	; CMD = Rd_BUF
	lda #2
	sta VERA_SPI_DATA
	; ADDR = 20
	#wait_busy_or_nop
	lda #20
	sta VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	tay
	#disable_cs
	tya
	bne +
	rts
+	dey
	cpy #60
	bcc +
	rts

+	lda VERA_CTRL
	pha
	and #$7e		; ADDRSEL 0, never the reset bit
	sta VERA_CTRL
	lda VERA_ADDR_L
	pha
	lda VERA_ADDR_M
	pha
	lda VERA_ADDR_H
	pha

	; row offset = row << (6 + map width code), built in ADDR_L/M
	sty VERA_ADDR_L
	stz VERA_ADDR_M
	lda VERA_L1_CONFIG
	lsr a
	lsr a
	lsr a
	lsr a
	and #3
	clc
	adc #6
	tax
-	asl VERA_ADDR_L
	rol VERA_ADDR_M
	dex
	bne -
	; + map base (L1_MAPBASE = address bits 16..9), increment 2 (chars only)
	lda VERA_L1_MAPBASE
	asl a
	pha
	lda #0
	rol a
	tax
	pla
	clc
	adc VERA_ADDR_M
	sta VERA_ADDR_M
	txa
	adc #0
	ora #$20
	sta VERA_ADDR_H

	ldx #0
chunk	#begin_cs
	; CMD = Wr_BUF
	lda #1
	sta VERA_SPI_DATA
	; ADDR = 21
	#wait_busy_or_nop
	lda #21
	sta VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	tya
	cpx #0
	beq +
	ora #$80
+	sta VERA_SPI_DATA
	phx
	ldx #40
loop	lda VERA_DATA0
	#wait_busy_or_nop
	sta VERA_SPI_DATA
	dex
	bne loop
	plx
	#wait_busy_or_nop
	#disable_cs
	inx
	cpx #2
	bne chunk

	pla
	sta VERA_ADDR_H
	pla
	sta VERA_ADDR_M
	pla
	sta VERA_ADDR_L
	pla
	and #$7f
	sta VERA_CTRL
	rts
	.endblock

spi_wait_reset .block
	; runs in the IRQ: give up after ~65536 polls and don't reset
	ldx #0
	ldy #0
poll
	; Enable CS
	#enable_cs
	; CMD = Rd_BUF
	lda #2
	sta VERA_SPI_DATA
	; ADDR = 2
	#wait_busy_or_nop
	lda #2
	sta VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	cmp #2
	beq +
	; Disable CS
	#disable_cs
	dex
	bne poll
	dey
	bne poll
	stz $afff
	rts

+	; Disable CS
	#disable_cs
	; Enable CS
	#enable_cs
	; CMD = CMD9
	lda #9
	sta VERA_SPI_DATA
	; ADDR = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; DATA = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	; Disable CS
	#disable_cs

	rts
	.endblock

spi_get_mouse .block
	; Enable CS
	#begin_cs
	; CMD = Rd_BUF
	lda #2
	sta VERA_SPI_DATA
	; ADDR = 3
	#wait_busy_or_nop
	lda #3
	sta VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	; DATA (5 bytes)
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta $af01

	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta $af02

	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta $af03

	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta $af04

	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta $af05

	; Disable CS
	#disable_cs
	nop
	nop
	nop

absolute_mouse:
	; Enable CS
	#enable_cs
	; Read absolute mouse position
	; CMD = Rd_BUF
	lda #2
	sta VERA_SPI_DATA
	; ADDR = 15
	#wait_busy_or_nop
	lda #15
	sta VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop

	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	; bit 0 = absolute mouse position available
	; bit 7 = Calypso wants to access I2C
	beq ++
	bpl +
	; Disable CS
	#disable_cs
	jsr i2c_access
	rts

+   stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta mousex

	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta mousex + 1

	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta mousey

	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta mousey + 1

	; Disable CS
	#disable_cs
	nop
	nop
	nop

	; Enable CS
	#enable_cs
	; Clear "absolute mouse position valid" byte
	; CMD = Wr_BUF
	lda #1
	sta VERA_SPI_DATA
	; ADDR = 15
	#wait_busy_or_nop
	lda #15
	sta VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop

	; Disable CS
+	#disable_cs
	nop
	nop
	nop
	; Enable CS
	#enable_cs
	; CMD = CMDA
	lda #$A
	sta VERA_SPI_DATA
	; ADDR = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; DATA = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	; Disable CS
	#disable_cs
	rts
	.endblock

spi_set_leds .block
	; Enable CS
	#begin_cs
	; CMD = Wr_BUF
	lda #1
	sta VERA_SPI_DATA
	; ADDR = 14
	#wait_busy_or_nop
	lda #14
	sta VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; DATA (1 byte)
	#wait_busy_or_nop
	stx VERA_SPI_DATA
	#wait_busy_or_nop
	; Disable CS
	#disable_cs
	rts
	.endblock

; Called when Calypso indicates it wants access to I2C.
; Runs in the IRQ: skip while the KERNAL holds the bus (retried next
; poll), and do at most 32 accesses
i2c_mutex = $02c0	; KERNAL i2c_mutex (kernal/drivers/x16/i2c.s), set while it owns the bus

i2c_access .block
	lda i2c_mutex
	bne done
	lda #32
	pha
-	jsr i2c_one
	bcc +
	pla
	dea
	pha
	bne -
+	pla
done	rts
	.endblock

; One access as given in buffers 16-18. C set: the ESP wants another. C clear:
; done, or the ESP didn't clear its waiting toggle within ~0.4 s (the
; request is then dropped). Clobbers A, X, Y.
i2c_one .block
	; Enable CS
	#enable_cs
	; Read I2C address, register offset, and register value
	; CMD = Rd_BUF
	lda #2
	sta VERA_SPI_DATA
	; ADDR = 16
	#wait_busy_or_nop
	lda #16
	sta VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop

    ; I2C register value
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA

	; I2C register offset
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	ldy VERA_SPI_DATA

	; I2C device address
	stz VERA_SPI_DATA
	#wait_busy_or_nop

	pha
	#disable_cs
	pla
	ldx VERA_SPI_DATA
	bmi i2c_wr

i2c_rd  jsr i2c_read_byte
    bra i2c_cont
i2c_wr  jsr i2c_write_byte
i2c_cont
    ; Set "waiting toggle" bit in register 15, and set register 16
    ; to I2C register value just read
    pha
    ; Enable CS
    #enable_cs
    ; CMD = Wr_BUF
	lda #1
	sta VERA_SPI_DATA
	; ADDR = 15
	#wait_busy_or_nop
	lda #15
	sta VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; Waiting toggle bit
	#wait_busy_or_nop
	lda #%11000000
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	; I2C register value
	pla
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	; Disable CS
	#disable_cs

    ; Trigger CMDA to tell Calypso we've done the I2C access
    nop
    nop
    nop
	; Enable CS
	#enable_cs
	; CMD = CMDA
	lda #$A
	sta VERA_SPI_DATA
	; ADDR = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; DATA = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	; Disable CS
	#disable_cs
    nop
    nop
    nop

	ldx #0
	ldy #0
i2c_wait ; Enable CS
    #enable_cs
	; CMD = Rd_BUF
	lda #2
	sta VERA_SPI_DATA
	; ADDR = 15
	#wait_busy_or_nop
	lda #15
	sta VERA_SPI_DATA
	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	; DATA = waiting toggle bit
	stz VERA_SPI_DATA
	#wait_busy_or_nop

	; Disable CS
	#disable_cs

	bit VERA_SPI_DATA
	bvc +               ; waiting toggle cleared
	dex                 ; still set, wait up to ~0.4 s
	bne i2c_wait
	dey
	bne i2c_wait
	; timeout: clear the ESP's request (buffer 15) so it isn't retried
	#enable_cs
	lda #1              ; Wr_BUF
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	lda #15
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA   ; DUMMY
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	#disable_cs
	clc
	rts
+	bpl i2c_done        ; Calypso wants I2C bit is not set, we're done

	; More I2C access required
	sec
	rts

i2c_done clc
	rts
.endblock

.include "i2c.asm"

        .endsection

        .section jmptab

ext_jmptab:
        .fill 3
	jmp spi_secnd
	jmp spi_tksa
	jmp spi_acptr
	jmp spi_ciout
	jmp spi_untlk
	jmp spi_unlsn
	jmp spi_listn
	jmp spi_talk
	jmp spi_init
	jmp spi_macptr
	jmp spi_mciout
ext_ret:
	lda #DOS_BANK
	sta rom_bank
	.fill 6, 0

        .endsection
	.endblock
