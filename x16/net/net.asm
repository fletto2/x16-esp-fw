; vim: set syntax=64tass
; SPDX-License-Identifier: GPL-3.0-only

        .cpu "65816"
*	= $a000
	.dsection jumptab
	.dsection code

	.section jumptab
	jmp net_open
	jmp net_close
	jmp net_send
	jmp net_recv
	jmp net_poll
	jmp net_gethostbyname
	jmp net_caps
	.fill $a0fe - *
	; capability bits (net_caps.h); the firmware puts its own here when it
	; sends NET.BIN. Older NET.BINs have $0000 here (zero fill).
	.word net.CAPS_NETBIN
	.endsection

	.section code
net_open .proc
	.if emu == 0
	pha
	lda #net.CMD_OPEN
	pha
	lda #24
	sta net.num_zp_args
	jmp spi_txrx_zp
	.else
	wdm #net.CMD_OPEN
	rts
	.endif
	.endproc

net_close .proc
	.if emu == 0
	pha
	lda #net.CMD_CLOSE
	pha
	lda #4
	sta net.num_zp_args
	jmp spi_txrx_zp
	.else
	wdm #net.CMD_CLOSE
	rts
	.endif
	.endproc

net_send .proc
	.if emu == 0
	pha
	lda #net.CMD_SEND
	pha
	lda #1
	sta spi_mutex
	stz esp_dead
        #spi_start_request_or net_no_ready

        #spi_send_cmd

        ; Send socket
        lda net.send.socket
        sta VERA_SPI_DATA
        #wait_busy_or_nop
        ; Send size
        lda net.send.buf_sz
        sta VERA_SPI_DATA
        #wait_busy_or_nop
        lda net.send.buf_sz + 1
        sta VERA_SPI_DATA
        ; Send padding
        #wait_busy_or_nop
        sta VERA_SPI_DATA

        ; Send data (loop zeroes buf_sz, save low byte for padding)
	lda net.send.buf_sz
	pha
-	ldx #$00
	ldy #0
	lda net.send.buf_sz + 1
	beq +
	dec a
	sta net.send.buf_sz + 1
	bra ++
+	ldx net.send.buf_sz
	stz net.send.buf_sz
	beq ++
+
-       lda (net.send.buf), y
        sta VERA_SPI_DATA
        iny
        dex
	bne -
	inc net.send.buf + 1
	bra --

        ; Pad to 4 bytes
+	pla
	and #%00000111
	beq +
-	sta VERA_SPI_DATA
	ina
	and #%00000111
	bne -
+
        #spi_end_request
        #spi_start_response_or net_no_reply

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
	sta net.zp_args, x
	inx
	dey
	bra -

+	#spi_end_response
	stz spi_mutex
	.else
	wdm #net.CMD_SEND
	.endif
	rts
	.endproc

net_recv .proc
	.if emu == 0
        pha
        lda #net.CMD_RECV
        pha
	lda #1
	sta spi_mutex
	stz esp_dead
        #spi_start_request_or net_no_ready

        #spi_send_cmd

        ; Send socket
        lda net.recv.socket
        sta VERA_SPI_DATA
        #wait_busy_or_nop
        ; Send size
        lda net.recv.buf_sz
        sta VERA_SPI_DATA
        #wait_busy_or_nop
        lda net.recv.buf_sz + 1
        sta VERA_SPI_DATA
        ; Send padding
        #wait_busy_or_nop
        sta VERA_SPI_DATA

        #spi_end_request
        #spi_start_response_or net_no_reply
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
	sta net.zp_args, x
	inx
	dey
	bra -

+       ; Enable auto-tx
	#enable_cs_autotx
        ; Start auto-tx
        lda VERA_SPI_DATA

	lda net.recv.recv_sz
	pha
	lda net.recv.recv_sz + 1
	pha
	; Receive data
-	ldx #$00	; 256 bytes per full page
	ldy #0
	lda net.recv.recv_sz + 1
	beq +
	dec a
	sta net.recv.recv_sz + 1
	bra ++
+	ldx net.recv.recv_sz
	stz net.recv.recv_sz

	beq ++
+
- 	lda VERA_SPI_DATA
	sta (net.recv.buf), y
        iny
        dex
	bne -
	inc net.recv.buf + 1
	bra --

+	pla
	sta net.recv.recv_sz + 1
	pla
	sta net.recv.recv_sz

        ; Disable auto-tx
	#disable_autotx

        #spi_end_response
	stz spi_mutex
	.else
	wdm #net.CMD_RECV
	.endif
        rts
	.endproc

net_poll .proc
	.if emu == 0
	lda #1
	sta spi_mutex
	stz esp_dead

	; Each queued transfer resets the ESP's SPI slave (spi_ll_slave_reset),
	; and a status read during that returns wrong bytes. The handshake byte
	; (Rd_BUF address 0) is 1 once the ESP waits for a request: read the
	; status only while it is 1 twice in a row, and again after the read.
	; Bounded: a busy or dead ESP gives the status as it is read.
	lda #8			; up to 8 status reads
	pha
again	ldx #0			; 256 handshake reads
	ldy #2
-	jsr handshake
	bne +
	dey
	bne -
	bra read
+	ldy #2
	dex
	bne -

read	#begin_cs
	#enable_cs_autotx

	; CMD = Rd_BUF
	lda #2
	sta VERA_SPI_DATA

	; ADDR = 10
	#wait_busy_or_nop
	lda #10
	sta VERA_SPI_DATA

	; DUMMY = 0
	#wait_busy_or_nop
	stz VERA_SPI_DATA

	; Start auto-tx
	#wait_busy_or_nop
	lda VERA_SPI_DATA

	ldx #0
	ldy #4
-	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta net.zp_args, x
	inx
	dey
	bne -

	#disable_cs

	jsr handshake
	beq done
	pla
	dec a
	pha
	bne again
done	pla
	stz spi_mutex
	rts

	; Z set when the handshake byte is 1. Clobbers A.
handshake
	#begin_cs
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
	#disable_cs
	pla
	cmp #1
	rts
	.else
	; (CMD_POLL doesn't exist anymore)
	wdm #99
	rts
	.endif
	.endproc

net_gethostbyname .proc
	.if emu == 0
	pha
	lda #net.CMD_GETHOSTBYNAME
	pha
	lda #1
	sta spi_mutex
	stz esp_dead
	#spi_start_request_or net_no_ready

        #spi_send_cmd

	; Send size
	lda net.gethostbyname.size
	sta VERA_SPI_DATA

	; Send data
	ldx net.gethostbyname.size
	ldy #0
-	lda (net.gethostbyname.buf), y
	sta VERA_SPI_DATA
	iny
	dex
	bne -

	; Pad to 4 bytes
	lda net.gethostbyname.size
	ina
	and #%00000111
	beq +
-	sta VERA_SPI_DATA
	ina
	and #%00000111
	bne -
+
	#spi_end_request
	#spi_start_response_or net_no_reply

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
	sta net.zp_args, x
	inx
	dey
	bra -

+	#spi_end_response
	stz spi_mutex
	.else
	wdm #net.CMD_GETHOSTBYNAME
	.endif
	rts
	.endproc

; ESP timeout: return res = 1, no bytes transferred. Releases spi_mutex.
; net_no_ready also drops the 2 bytes pushed for the request.
; The firmware's capability bits in r1, $0000 if it has no such command.
; The frame is sent with zero padding so an older firmware, which leaves an
; unknown command's frame as the reply, answers with length 0.
net_caps .proc
	.if emu == 0
	lda #1
	sta spi_mutex
	stz esp_dead
	stz net.zp_args
	stz net.zp_args + 1
	#spi_start_request_or no_answer
	; the request's last header byte may still be in flight
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda #net.CMD_CAPS
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	#spi_end_request
	#spi_start_response_or no_answer

	#wait_busy_or_nop
	; Receive length, only 2 is an answer
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	cmp #2
	bne +
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta net.zp_args
	stz VERA_SPI_DATA
	#wait_busy_or_nop
	lda VERA_SPI_DATA
	sta net.zp_args + 1
+	#spi_end_response
no_answer	stz spi_mutex
	.else
	stz net.zp_args
	stz net.zp_args + 1
	.endif
	rts
	.endproc

net_no_ready
	pla
	pla
net_no_reply
	lda #1
	sta net.zp_args
	stz net.zp_args + 1
	stz net.zp_args + 2
	stz spi_mutex
	rts

; Read and ack a stale reply (spi_poll_status). Clobbers A, keeps X/Y.
spi_drain_reply
	#spi_drain_reply_code

spi_txrx_zp .proc
	lda #1
	sta spi_mutex
	stz esp_dead
	#spi_start_request_or net_no_ready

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
	ldy net.num_zp_args
	#wait_busy
-	lda net.zp_args, x
	sta VERA_SPI_DATA
	#wait_busy_or_nop
	inx
	dey
	bne -

	#spi_end_request
	#spi_start_response_or net_no_reply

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
	sta net.zp_args, x
	inx
	dey
	bra -

+	#spi_end_response
	stz spi_mutex
	rts
	.endproc
	.endsection
