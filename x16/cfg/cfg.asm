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

vera	.block
	addrl = $9f20
	addrm = $9f21
	addrh = $9f22
	data0 = $9f23
	ctrl = $9f25
	.endblock

kernal	.block
GETIN = $ffe4
CHROUT	= $ffd2
SCREEN_MODE = $ff5f
EXTAPI = $feab
	E_SCNSIZ = $0d
SETNAM = $ffbd
RDTIM = $ffde
SETLFS = $ffba
LOAD = $ffd5
enter_basic = $ff47
kbdbuf_get_modifiers = $fec0
screen_set_charset = $ff62
	.endblock

x16	.block
ram_bank = $00
	.endblock

strptr = $22
dosxt_devn = $02b2	; KERNAL: bit n = device 8+n is the DOS extension

	.section main
main
	lda #1
	sta x16.ram_bank

	lda #size(net_bin_str)
	ldx #<net_bin_str
	ldy #>net_bin_str
	jsr kernal.SETNAM

	; load NET.BIN from the first Calypso unit (8 if none mapped)
	ldx #8
	lda dosxt_devn
	beq +
-	lsr a
	bcs +
	inx
	bra -
+	lda #0
	ldy #2
	jsr kernal.SETLFS

	ldx #<$a000
	ldy #>$a000
	lda #0
	jsr kernal.LOAD
	bcc net_loaded
	ldx #0
-	lda net_load_err_str, x
	beq +
	jsr kernal.CHROUT
	inx
	bra -
+	rts
net_loaded

	jsr do_80x24

	lda #127
	sta net.open.ip + 0
	stz net.open.ip + 1
	stz net.open.ip + 2
	lda #1
	sta net.open.ip + 3
	lda #23
	sta net.open.socket_arg0
	stz net.open.socket_arg0 + 1

	lda #net.IP_V4
	sta net.open.ip_ty
	stz net.open.socket
	lda #net.SOCK_TCP
	sta net.open.socket_ty
	jsr net.open

	; give up if the ESP doesn't connect within ~4 s
	jsr kernal.RDTIM
	sta conn_t0
-	jsr net.poll
	lda net.poll.socket
	and #net.SOCK_STAT_CONNECTED
	bne +
	jsr kernal.RDTIM
	sec
	sbc conn_t0
	cmp #240
	bcc -
	lda prev_screen_mode
	clc
	jsr kernal.SCREEN_MODE
	ldx #0
-	lda net_conn_err_str, x
	beq ++
	jsr kernal.CHROUT
	inx
	bra -
+	jmp ansi_term
+	rts
	.endsection

	.section code
do_80x24 .proc
        sec
        jsr kernal.SCREEN_MODE
        sta prev_screen_mode
	lda #1
        clc
        jsr kernal.SCREEN_MODE
        rts
	.endproc
	.endsection

	.section data
net_bin_str .text "NET.BIN"
net_load_err_str .null "CAN'T LOAD NET.BIN FROM THE CALYPSO", 13
net_conn_err_str .null "NO ANSWER FROM THE CALYPSO", 13
chrbuf	.fill 50, 0
prev_screen_mode .byte ?
conn_t0 .byte ?
	.endsection
