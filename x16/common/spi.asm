	VERA_SPI_DATA = $9F3E
        VERA_SPI_CTRL = $9F3F
        krn_ptr1 = $91
        spi_mutex = $2b4

	cs_clock = %00000001
	cs_clock_autotx = %00000101

wait_busy .macro
	.endmacro

; 3-cycle nop with no side effects
wait_busy_or_nop .macro
	.block
	jmp +
+
	.endblock
	.endmacro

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

spi_send_cmd .macro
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
	.endmacro
