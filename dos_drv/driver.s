; vim: set syntax=64tass
; SPDX-License-Identifier: GPL-3.0-only

*       = $C000
        .dsection code
*       = $FFD2
        .dsection jmptab


        DOS_BANK = 2
        VERA_SPI_DATA = $9F3E
        VERA_SPI_CTRL = $9F3F
        ieee_status = $0287
        krn_ptr1 = $91
        ram_bank = 0
        rom_bank = 1

        .section code
spi_init:
        brk
	rts

spi_secnd:
	lda #4
	pha
	jmp spi_txrx

spi_tksa:
	lda #1
	pha
	jmp spi_txrx

spi_acptr:
        pla
	lda #0
	pha
	lda #7
	pha
	jmp spi_txrx

spi_ciout:
	lda #6
	pha
	jmp spi_txrx

spi_untlk:
        pla
	lda #0
	pha
	lda #2
	pha
	jmp spi_txrx

spi_unlsn:
        pla
	lda #0
	pha
	lda #5
	pha
	jmp spi_txrx

spi_listn:
	lda #3
	pha
	jmp spi_txrx

spi_talk:
	lda #0
	pha
	jmp spi_txrx

spi_start_request .macro
        php
        sei
	; Enable CS
	lda #1
	sta VERA_SPI_CTRL

-	; CMD = Rd_BUF
	lda #2
	sta VERA_SPI_DATA

	nop
	nop
	; ADDR = 0
	stz VERA_SPI_DATA

	nop
	nop
	; DUMMY = 0
	stz VERA_SPI_DATA

	nop
	nop
	stz VERA_SPI_DATA
	nop
	nop
	ldx VERA_SPI_DATA
	
	; Toggle CS
	stz VERA_SPI_CTRL
	lda #1
	nop
	nop
	nop
	sta VERA_SPI_CTRL

	cpx #1
	bne -

	; CMD = Wr_DMA
	lda #3
	sta VERA_SPI_DATA

	nop
	nop
	; ADDR = 0
	stz VERA_SPI_DATA

	nop
	nop
	; DUMMY = 0
	stz VERA_SPI_DATA

	; Ready to send DATA
        plp
        .endmacro

spi_end_request .macro
        php
        sei
	stz VERA_SPI_CTRL
	lda #1
	nop
	nop
	nop
	sta VERA_SPI_CTRL

	; CMD = WR_DONE
	lda #7
	sta VERA_SPI_DATA

	nop
	nop
	; ADDR = 0
	stz VERA_SPI_DATA

	nop
	nop
	; DUMMY = 0
	stz VERA_SPI_DATA

	nop
	nop
	; DATA = 0
	stz VERA_SPI_DATA
	nop
	nop

	stz VERA_SPI_CTRL
        plp
        .endmacro

spi_start_response .macro
        php
        sei
	; Enable CS
	lda #1
	sta VERA_SPI_CTRL

-	; CMD = Rd_BUF
	lda #2
	sta VERA_SPI_DATA

	nop
	nop
	; ADDR = 0
	stz VERA_SPI_DATA

	nop
	nop
	; DUMMY = 0
	stz VERA_SPI_DATA

	nop
	nop
	; DATA = 0
	stz VERA_SPI_DATA
	nop
	nop
	ldx VERA_SPI_DATA
	stz VERA_SPI_CTRL
	lda #1
	nop
	nop
	nop
	sta VERA_SPI_CTRL
	cpx #2
	bne -

	; CMD = Rd_DMA
	lda #4
	sta VERA_SPI_DATA

	nop
	nop
	; ADDR = 0
	stz VERA_SPI_DATA

	nop
	nop
	; DUMMY = 0
	stz VERA_SPI_DATA

	; Ready to receive DATA
        plp
        .endmacro

spi_end_response .macro
        php
        sei
	stz VERA_SPI_CTRL
	lda #1
	nop
	nop
	nop
	sta VERA_SPI_CTRL

	; CMD = CMD8
	lda #8
	sta VERA_SPI_DATA

	nop
	nop
	; ADDR = 0
	stz VERA_SPI_DATA

	nop
	nop
	; DUMMY = 0
	stz VERA_SPI_DATA

	nop
	nop
	; DATA = 0
	stz VERA_SPI_DATA
	nop
	nop

	stz VERA_SPI_CTRL
        plp
        .endmacro

spi_txrx:
	#spi_start_request

	; Garbage padding bytes
	pha
	pha

	; Send 4 byte request 
	ldx #4
-	pla
	sta VERA_SPI_DATA
-	lda VERA_SPI_CTRL
	bmi -
	dex
	bne --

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
	#spi_start_response

	; Receive 2 byte response
	ldx #2
-	stz VERA_SPI_DATA
-	lda VERA_SPI_CTRL
	bmi -
	lda VERA_SPI_DATA
	pha
	dex
	bne --

	#spi_end_response
	
	clc
	pla
	sta ieee_status
	beq +
	sec
+	jmp ext_ret

spi_macptr: .block
        pla
        ply
	sty krn_ptr1+1
        plx
	stx krn_ptr1
        pha
	php
	pha

	lda #9
	pha

	#spi_start_request

	; Garbage padding bytes
	pha
	pha

	; Send 4 byte request
	ldx #4
-	pla
	sta VERA_SPI_DATA
-	lda VERA_SPI_CTRL
	bmi -
	dex
	bne --

	#spi_end_request
	#spi_start_response

	; Enable auto-tx
	lda #%00000101
	sta VERA_SPI_CTRL

	; Start auto-tx
	ldx VERA_SPI_DATA

	plp
	bcs noinc
	cpy #$BF
	bne nowrap

	; Receive 'A'-byte response (will wrap on bank)
	plx
-	lda VERA_SPI_DATA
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
	bra status

nowrap:
	; Receive 'A'-byte response (will not wrap on bank)
	plx
	ldy #0
-	lda VERA_SPI_DATA
	sta (krn_ptr1), y
	iny
	bne +
	inc krn_ptr1+1
+	dex
	bne -
	bra status

noinc:
	; Receive 'A'-byte response (will not increment dest addr)
	plx
_	lda VERA_SPI_DATA
	sta (krn_ptr1)
	dex
	bne -

status:
	; Receive length low
	ldx VERA_SPI_DATA
	nop
	nop

	; Receive length high
	ldy VERA_SPI_DATA
	nop
	nop

	; Disable auto-tx
	lda #1
	sta VERA_SPI_CTRL
	nop

	; Receive status
	lda VERA_SPI_DATA
	sta ieee_status

	#spi_end_response

	clc
        pha
        phy
        phx
        jmp ext_ret
        .endblock

; a - bytes
; x - lo
; y - hi
spi_mciout: .block
	pla
        ply
        sty krn_ptr1+1
        plx
        stx krn_ptr1
        pha
	php
	pha

	#spi_start_request

	nop
	nop
	sta VERA_SPI_DATA	; junk
	nop
	nop
	sta VERA_SPI_DATA	; junk
	lda #8			; MCIOUT
	nop
	sta VERA_SPI_DATA
	nop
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
	#spi_start_response

	; Enable auto-tx
	lda #%00000101
	sta VERA_SPI_CTRL
	lda VERA_SPI_DATA
	nop
	nop

	; Receive length low
	ldx VERA_SPI_DATA
	nop
	nop

	; Receive length high
	ldy VERA_SPI_DATA
	nop
	nop

	; Disable auto-tx
	lda #1
	sta VERA_SPI_CTRL
	nop

	; Receive status
	lda VERA_SPI_DATA
	sta ieee_status

	#spi_end_response

	clc
        pha
        phy
        phx
        jmp ext_ret
        .endblock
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
	.fill 6

        .endsection
