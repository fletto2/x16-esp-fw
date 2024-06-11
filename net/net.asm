; vim: set syntax=64tass
; SPDX-License-Identifier: GPL-3.0-only

        .cpu "65816"
        VERA_SPI_DATA = $9F3E
        VERA_SPI_CTRL = $9F3F
        krn_ptr1 = $91

	cs_clock = %00000001
	cs_clock_autotx = %00000101
	wait_busy .macro
		.endmacro
	wait_busy_or_nop .macro
		nop
		nop
		nop
		.endmacro
	
	NET_CMD_OPEN = 10
	NET_CMD_SEND = 11
	NET_CMD_RECV = 12
	NET_CMD_POLL = 13

cx16	.proc
	r0L = $02
	r1L = $04
	r1H = $05
	r2L = $06
	r2H = $07
	.endproc

spi_start_request .macro
	; Enable CS
	lda #cs_clock
	sta VERA_SPI_CTRL

-	; CMD = Rd_BUF
	lda #2
	sta VERA_SPI_DATA

	; ADDR = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA

	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA

	#wait_busy_or_nop
	stz VERA_SPI_DATA

	#wait_busy_or_nop
	ldx VERA_SPI_DATA
	
	; Toggle CS
	stz VERA_SPI_CTRL
	nop
	nop
	nop
	lda #cs_clock
	sta VERA_SPI_CTRL

	cpx #1
	bne -

	; CMD = Wr_DMA
	lda #3
	sta VERA_SPI_DATA

	; ADDR = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA

	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA

	; Ready to send DATA
        .endmacro

spi_end_request .macro
	stz VERA_SPI_CTRL
	lda #cs_clock
	nop
	nop
	nop
	sta VERA_SPI_CTRL

	; CMD = WR_DONE
	lda #7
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

	; Disable CS
	#wait_busy_or_nop
	stz VERA_SPI_CTRL
        .endmacro

spi_start_response .macro
	; Enable CS
	lda #cs_clock
	sta VERA_SPI_CTRL

-	; CMD = Rd_BUF
	lda #2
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
	ldx VERA_SPI_DATA
	stz VERA_SPI_CTRL
	nop
	nop
	nop
	lda #cs_clock
	sta VERA_SPI_CTRL
	cpx #2
	bne -

	; CMD = Rd_DMA
	lda #4
	sta VERA_SPI_DATA

	; ADDR = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA

	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA

	; Ready to receive DATA
        .endmacro

spi_end_response .macro
	stz VERA_SPI_CTRL
	nop
	nop
	nop
	lda #cs_clock
	sta VERA_SPI_CTRL

	; CMD = CMD8
	lda #8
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
	stz VERA_SPI_CTRL
        .endmacro


	.weak
	prog8 = 1
	.endweak
	.if prog8 == 1
	.dsection code
	.endif
	.section code

net_open .proc
	pha
	lda #NET_CMD_OPEN
	pha
	lda #24
	sta cx16.r0L
	jmp spi_txrx_zp
	.endproc

net_send .proc
	pha
	lda #NET_CMD_SEND
	pha
        #spi_start_request

        ; Garbage padding bytes
        pha
        pha

        ldx #4
        #wait_busy
-       pla
        sta VERA_SPI_DATA
        #wait_busy_or_nop
        dex
        bne -

        ; Send socket
        lda cx16.r1L
        sta VERA_SPI_DATA
        #wait_busy_or_nop
        ; Send size
        lda cx16.r1H
        sta VERA_SPI_DATA
        #wait_busy_or_nop
        lda cx16.r2L
        sta VERA_SPI_DATA
        ; Send padding
        #wait_busy_or_nop
        sta VERA_SPI_DATA

        ; Send data
        rep #$10
        .xl
        ldx cx16.r1H
        ldy #0
-       lda (cx16.r2H), y
        sta VERA_SPI_DATA
        iny
        dex
        bne -
        sep #$10
        .xs

        ; Pad to 4 bytes
        lda cx16.r1H
        and #%00000111
	beq +
-	sta VERA_SPI_DATA
	ina
	and #%00000111
	bne -
+
        #spi_end_request
        #spi_start_response

	#wait_busy_or_nop
	; Receive length
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	ldx #0
	ldy VERA_SPI_DATA 

	; Receive return values
-	beq +
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta cx16.r1L, x
	inx
	dey
	bra -

+	#spi_end_response
	rts
	.endproc

net_recv .proc
        pha
        lda #NET_CMD_RECV
        pha
        #spi_start_request

        ; Garbage padding bytes
        pha
        pha
        ldx #4
        #wait_busy
-       pla
        sta VERA_SPI_DATA
        #wait_busy_or_nop
        dex
        bne -

        ; Send socket
        lda cx16.r1L
        sta VERA_SPI_DATA
        #wait_busy_or_nop
        ; Send size
        lda cx16.r1H
        sta VERA_SPI_DATA
        #wait_busy_or_nop
        lda cx16.r2L
        sta VERA_SPI_DATA
        ; Send padding
        #wait_busy_or_nop
        sta VERA_SPI_DATA

        #spi_end_request
        #spi_start_response
        #wait_busy_or_nop
        ; Receive length of return values
        stz VERA_SPI_DATA
	#wait_busy_or_nop
        ldx #0
	ldy VERA_SPI_DATA 

	; Receive return values
-	beq +
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta cx16.r1L, x
	inx
	dey
	bra -

+       rep #$10
        .xl

        ; Enable auto-tx
        lda #cs_clock_autotx
        sta VERA_SPI_CTRL
        ; Start auto-tx
        lda VERA_SPI_DATA

        ; Length of data
        ldx cx16.r1H
        ldy #0

        #wait_busy_or_nop
-       lda VERA_SPI_DATA
        sta (cx16.r2H), y
        iny
        dex
        bne -

        sep #$10
        .xs

        ; Disable auto-tx
        lda #cs_clock
        sta VERA_SPI_CTRL

        #spi_end_response
        rts
	.endproc

net_poll .proc
        pha
        lda #NET_CMD_POLL
        pha
        #spi_start_request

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
	#spi_start_response

	#wait_busy_or_nop
	; Receive length
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	ldx #0
	ldy VERA_SPI_DATA 

	; Receive return values
-	beq +
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta cx16.r1L, x
	inx
	dey
	bra -

+	#spi_end_response
	rts
	.endproc

spi_txrx .proc
	#spi_start_request

	; Garbage padding bytes
	pha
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
	#spi_start_response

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
        ;sta ieee_status
	pla
	beq +
	sec
+	rts
	.endproc

spi_txrx_zp .proc
	#spi_start_request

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

	; Send function parameters
	ldx #0
	ldy cx16.r0L
	#wait_busy
-	lda cx16.r1L, x
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	inx
	dey
	bne -

	#spi_end_request
	#spi_start_response

	#wait_busy_or_nop
	; Receive length
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	ldx #0
	ldy VERA_SPI_DATA 

	; Receive return values
-	beq +
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta cx16.r1L, x
	inx
	dey
	bra -

+	#spi_end_response
	rts
	.endproc
	.endsection
