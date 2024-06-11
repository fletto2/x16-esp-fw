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
	clc
	xce

	jsr do_80x24

	#xy16
	ldx #test_str
	jsr printstr
	.xs

	lda #192
	sta net.open.ip
	lda #168
	sta net.open.ip + 1
	lda #1
	sta net.open.ip + 2
	lda #95
	sta net.open.ip + 3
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

	.endsection

	.section data
test_str
	.null "TCP TEST", $0d
waiting_str
	.null "WAITING...", $0d
connected_str
	.null "SOCKET CONNECTED", $0d
tmp_str
	.fill 32, 0
	.endsection
