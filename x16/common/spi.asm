	VERA_SPI_DATA = $9F3E
        VERA_SPI_CTRL = $9F3F
	VERA_ADDR_L = $9F20
	VERA_ADDR_M = $9F21
	VERA_ADDR_H = $9F22
	VERA_DATA0 = $9F23
	VERA_CTRL = $9F25
	VERA_L1_CONFIG = $9F34
	VERA_L1_MAPBASE = $9F35
	VIA1_DDRB = $9F02
	VIA1_ORB = $9F00
        krn_ptr1 = $91
        spi_mutex = $2b3
        ; ESP timed out: fail the rest of this operation at once
        ; (cleared by TALK/LISTEN and NET.BIN calls)
        esp_dead = $2b4

enable_cs .macro
	; lda #1
	; sta VERA_SPI_CTRL

	; stz VIA1_ORB

	stz VERA_SPI_CTRL
	.endmacro

enable_cs_autotx .macro
	; lda #%00000101
	; sta VERA_SPI_CTRL

	;stz VIA1_ORB
	;lda #%00000100
	;sta VERA_SPI_CTRL

	lda #%00000100
	sta VERA_SPI_CTRL
	.endmacro

disable_autotx .macro
	; lda #%00000001
	; sta VERA_SPI_CTRL

	stz VERA_SPI_CTRL
	.endmacro

; Start of a transaction. CMDR-DOS may leave the ESP selected, so
; deselect first: the ESP needs a CS edge per command. Clobbers A.
begin_cs .macro
	lda #1
	sta VERA_SPI_CTRL
	nop
	nop
	nop
	stz VERA_SPI_CTRL
	.endmacro

disable_cs .macro
	;lda #1
	;sta VIA1_ORB
	;stz VERA_SPI_CTRL

	lda #1
	sta VERA_SPI_CTRL
	.endmacro

wait_busy .macro
	.endmacro

; Wait for the SPI byte in flight. A byte takes ~0.7 us (12.5 MHz SCK plus
; VERA's clock-domain crossing); a fixed 3-cycle pause only covered that up
; to ~9 MHz, and VERA drops a write made while busy. Polling makes the
; driver correct at any CPU clock (10/12 MHz 65C816 boards).
wait_busy_or_nop .macro
	.block
-	bit VERA_SPI_CTRL
	bmi -
	.endblock
	.endmacro

spi_start_request .macro
	; Enable CS
	#begin_cs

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
	#disable_cs
	nop
	nop
	nop
	#enable_cs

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
	; finish the byte in flight: deselecting mid-byte truncates it
	#wait_busy_or_nop
	#disable_cs
	nop
	nop
	nop
	#enable_cs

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
	#disable_cs
        .endmacro

spi_start_response .macro
	; Enable CS
	#enable_cs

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
	#disable_cs
	nop
	nop
	nop
	#enable_cs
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
	; finish the byte in flight: deselecting mid-byte truncates it
	#wait_busy_or_nop
	#disable_cs
	nop
	nop
	nop
	#enable_cs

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
	#disable_cs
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

; Poll the ESP status byte until it reads `want`, at most n * 65536 times
; (~0.6 s per n at 8 MHz), else set esp_dead and jump to `fail`.
; Counter is on the stack: X is free, Y must survive (MACPTR address).
; Leaves CS enabled on success, disabled on timeout. Clobbers A, X.
spi_poll_status .macro want, n, fail
	.block
	lda esp_dead
	beq +
	#disable_cs
	jmp \fail
+	lda #\n
	pha
	lda #0
	pha
	pha
poll
	; CMD = Rd_BUF, ADDR = 0, DUMMY, DATA
	lda #2
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	pha
	; Toggle CS
	#disable_cs
	nop
	nop
	nop
	#enable_cs
	pla
	cmp #\want
	beq done
	.if \want == 1
	; collect a stale reply, the ESP won't take requests until then
	cmp #2
	bne +
	jsr spi_drain_reply
+
	.endif
	tsx
	dec $0101,x
	bne poll
	dec $0102,x
	bne poll
	dec $0103,x
	bne poll
	pla
	pla
	pla
	#disable_cs
	lda #1
	sta esp_dead
	jmp \fail
done
	pla
	pla
	pla
	.endblock
	.endmacro

; spi_start_request/spi_start_response with timeouts: ~2.5 s for ready,
; ~25 s for the reply (SD can be slow). On timeout esp_dead is set and they
; jump to `fail` with CS disabled. Clobbers A, X.
spi_start_request_or .macro fail
	#begin_cs
	#spi_poll_status 1, 4, \fail
	; CMD = Wr_DMA, ADDR = 0, DUMMY = 0
	lda #3
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; Ready to send DATA
	.endmacro

spi_start_response_or .macro fail
	#enable_cs
	#spi_poll_status 2, 40, \fail
	; CMD = Rd_DMA, ADDR = 0, DUMMY = 0
	lda #4
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	; Ready to receive DATA
	.endmacro

; Body of spi_drain_reply: read and ack a stale 2-byte reply, leave CS
; enabled for the next poll. Keeps Y.
spi_drain_reply_code .macro
	#disable_cs
	nop
	nop
	nop
	#enable_cs
	; CMD = Rd_DMA, ADDR = 0, DUMMY = 0
	lda #4
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	#spi_end_response
	nop
	nop
	nop
	#enable_cs
	rts
	.endmacro
