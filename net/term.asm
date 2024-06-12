; vim: set syntax=64tass
	.cpu "65816"

*	= $0022
	.dsection zp

*	= $0801
	.byte $0b, $08
	.byte $d9, $07
	.byte $9e
	.null "2061"
	.word $0000

	.dsection main
	.dsection code
	.dsection data

	prog8 = 0

kernal	.proc
GETIN = $ffe4
CHROUT	= $ffd2
SCREEN_MODE = $ff5f
EXTAPI = $feab
E_SCNSIZ = $0d
	.endproc

xy16	.macro	
	.xl
	rep #$10
	.endmacro

xy8	.macro
	.xs
	sep #$10
	.endmacro

strptr = $22

	.section main
main
	jsr cpu_check
	bcs +
	rts

+	clc
	xce

	jsr do_80x24

	#xy16
	ldx #term_str
	jsr printstr
	.xs

	jsr get_ip

	lda #net.IP_V4
	sta net.open.ip_ty
	lda #net.SOCK_TCP
	sta net.open.socket_ty
	lda #<128
	sta net.open.socket_arg0
	lda #>128
	sta net.open.socket_arg1
	jsr net_open

	#xy16
	ldx #waiting_str
	jsr printstr
	.xs

-	jsr net_poll
	lda net.poll.socket
	and #net.SOCK_STAT_CONNECTED
	beq -

	#xy16
	ldx #connected_str
	jsr printstr
	.xs

	lda #$93
	jsr kernal.CHROUT

poll	jsr net_poll
	lda net.poll.socket
	and #net.SOCK_STAT_HAS_DATA
	beq key

	stz net.recv.socket
	lda #32
	sta net.recv.buf_sz
	stz net.recv.buf_sz + 1
	lda #<tmp_str
	sta net.recv.buf
	lda #>tmp_str
	sta net.recv.buf + 1
	jsr net_recv

	ldx #0
-	cpx net.recv.recv_sz
	beq key
	lda tmp_str, x
	cmp #$8f
	beq +
	cmp #$01
	beq +
	jsr kernal.CHROUT
+	inx
	bra -

key	jsr kernal.GETIN
	cmp #0
	beq poll
	sta tmp_str
	stz net.send.socket 
	lda #1
	sta net.send.buf_sz
	stz net.send.buf_sz + 1
	lda #<tmp_str
	sta net.send.buf
	lda #>tmp_str
	sta net.send.buf + 1
	jsr net_send
	bra poll

+	sec
	xce
	rts
	.endsection

	.section code
do_80x24 .proc
	lda #1
        clc
        jsr kernal.SCREEN_MODE
        ldx #80
        ldy #24
        lda #kernal.E_SCNSIZ
        jsr kernal.EXTAPI
        rts
	.endproc

	; x - pointer to null-terminated string
	; enter Px = 0, exit Px = 1
printstr .proc
	.xl
	stx strptr
	#xy8
	ldy #0
-	lda (strptr), y
	beq +
	jsr kernal.CHROUT
	iny
	bra -
+	rts
	.endproc

	; check for 65c816
	; Pc set if 65c816
cpu_check .proc
	clc
	sep #$01
	bcs good
	ldx #0
-	lda c816_req_str, x
	beq bad
	jsr kernal.CHROUT
	inx
	bra -
bad	clc
good	rts
	.endproc

get_ip	.proc
	#xy16
	ldx #enter_ip_str
	jsr printstr
	.xs

	ldy #0
-	phy
	jsr kernal.GETIN
	ply
	cmp #$00
	beq -
	cmp #$0d
	beq enter
	cmp #$14
	beq back
	cpy #15
	beq -
	sta tmp_str, y
	jsr kernal.CHROUT
	iny
	bra -
back	cpy #0
	beq -
	dey
	lda #$9d	; cursor left
	jsr kernal.CHROUT
	lda #$20	; space
	jsr kernal.CHROUT
	lda #$9d	; cursor left
	jsr kernal.CHROUT
	bra -
enter
	stz ip_idx
	dey
	sty tmp_str_end
	ldx #0
	ldy #0
-	lda tmp_str, x
	cmp #'.'
	bne +
	dex
	dey
	bra num
+	sta num_str, y
	cpx tmp_str_end
	beq num
+	cpy #2
	beq num
	inx
	iny
	bra -
num
	phx
	sty num_str_end
	ldx #0
	lda #0
	pha
digit
	lda $01, s
	clc
	rol
	rol
	rol
	clc
	adc $01, s
	adc $01, s
	sta $01, s
	lda num_str, x
	phx
	phy
	jsr kernal.CHROUT
	ply
	plx
	lda num_str, x
	sec
	sbc #$30
	clc
	adc $01, s
	sta $01, s
	cpx num_str_end
	beq num_done
	inx
	bra digit
num_done pla
	ldx ip_idx
	phx
	phy
	pha
	lda #$20
	jsr kernal.CHROUT
	txa
	adc #$30
	jsr kernal.CHROUT
	pla
	ply
	plx
	sta net.open.ip, x
	inx
	cpx #4
	beq done
	stx ip_idx
	plx
	inx
	inx
	ldy #0
	phx
	phy
	lda #$0d
	jsr kernal.CHROUT
	ply
	plx
	bra -
done	plx
	rts
	.endproc

	.endsection

	.section data
c816_req_str
	.null "65C816 REQUIRED", $0d
term_str
	.null "TERMINAL", $0d
waiting_str
	.null "WAITING...", $0d
connected_str
	.null "SOCKET CONNECTED", $0d
enter_ip_str
	.null "ENTER IP ADDRESS: "
tmp_str
	.fill 32, 0
tmp_str_end
	.fill 1
num_str
	.fill 3, 0
num_str_end
	.fill 1
ip_idx
	.fill 1, 0
	.endsection
