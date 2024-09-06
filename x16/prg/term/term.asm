; vim: set syntax=64tass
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
	.section main
main
	; Load net.bin into RAM bank 1
	lda #1
	sta x16.ram_bank

	lda #size(net_bin_str)
	ldx #<net_bin_str
	ldy #>net_bin_str
	jsr kernal.SETNAM

	lda #0
	ldx #8
	ldy #2
	jsr kernal.SETLFS

	ldx #<$a000
	ldy #>$a000
	lda #0
	jsr kernal.LOAD

	; Set text screen mode
	jsr do_80x24

	; Print TERMINAL
	ldx #<term_str
	ldy #>term_str
	jsr printstr

	; Get address and port from user
	jsr get_address
	lda #$0d
	jsr kernal.CHROUT
	jsr get_port

	; Open socket
	lda #net.IP_V4
	sta net.open.ip_ty
	stz net.open.socket
	lda #net.SOCK_TCP
	sta net.open.socket_ty
	jsr net.open

	; Print WAITING...
	ldx #<waiting_str
	ldy #>waiting_str
	jsr printstr

	; Wait for connection
-	jsr net.poll
	lda net.poll.socket
	and #net.SOCK_STAT_CONNECTED
	beq -

	; Print SOCKET CONNECTED
	ldx #<connected_str
	ldy #>connected_str
	jsr printstr

	lda #$93
	jsr kernal.CHROUT

	; Main loop
_poll	jsr net.poll
	lda net.poll.socket
	and #net.SOCK_STAT_HAS_DATA
	beq _key

	stz net.recv.socket
	lda #32
	sta net.recv.buf_sz
	stz net.recv.buf_sz + 1
	lda #<tmp_str
	sta net.recv.buf
	lda #>tmp_str
	sta net.recv.buf + 1
	jsr net.recv

	ldx #0
-	cpx net.recv.recv_sz
	beq _key
	lda tmp_str, x
	cmp #$8f
	beq +
	cmp #$01
	beq +
	jsr kernal.CHROUT
+	inx
	bra -

_key	jsr kernal.kbdbuf_get_modifiers
	bit #%00000010	; alt
	bne _keyalt
	jsr kernal.GETIN
	cmp #0
	beq _poll
	sta tmp_str
	stz net.send.socket
	lda #1
	sta net.send.buf_sz
	stz net.send.buf_sz + 1
	lda #<tmp_str
	sta net.send.buf
	lda #>tmp_str
	sta net.send.buf + 1
	jsr net.send
	bra _poll

_keyalt	jsr kernal.GETIN
	cmp #0
	beq _poll
	cmp #171	; Alt-Q
	bne +
	bra _quit
+	bra _poll

_quit
	stz net.close.socket
	jsr net.close
	jmp kernal.enter_basic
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

	; Y:X - pointer to null-terminated string
printstr .proc
	stx strptr
	sty strptr + 1
	ldy #0
-	lda (strptr), y
	beq +
	jsr kernal.CHROUT
	iny
	bra -
+	rts
	.endproc

	; input string from user
	; Args
	;   Y - max length
	; Result
	;   Y - length
	; Clobbers
	;   A
	;   X
	;   Y
get_str	.proc
	sty strlen+1
	ldy #0
key	phy
	jsr kernal.GETIN
	ply
	cmp #$00
	beq key
	cmp #$0d
	beq enter
	cmp #$14
	beq back
strlen	cpy #0
	beq key
	sta tmp_str, y
	jsr kernal.CHROUT
	iny
	bra key
back	cpy #0
	beq key
	dey
	lda #$9d	; cursor left
	jsr kernal.CHROUT
	lda #$20	; space
	jsr kernal.CHROUT
	lda #$9d	; cursor left
	jsr kernal.CHROUT
	bra key
enter	rts
	.endproc

get_address .proc
	ldx #<enter_address_str
	ldy #>enter_address_str
	jsr printstr

getstr	ldy #50
	jsr get_str
	lda #<tmp_str
	sta net.gethostbyname.buf
	lda #>tmp_str
	sta net.gethostbyname.buf + 1
	sty net.gethostbyname.size
	sty tmp_str_end
	ldx #0
isip	lda tmp_str, x
	cmp #'.'
	beq isipok
	cmp #'9'
	beq isipok
	bpl isnotip
	cmp #'0'
	bpl isipok
isnotip	jsr net.gethostbyname
	rts
isipok	inx
	cpx tmp_str_end
	bne isip
parseip dec tmp_str_end
	stz ip_idx
	ldx #0
	ldy #0
chr	lda tmp_str, x
	cmp #'.'
	bne notdot
	dex
	dey
	bra num
notdot	sta num_str, y
	cpx tmp_str_end
	beq num
	cpy #2
	beq num
	inx
	iny
	bra chr
num	phx
	jsr str2bin8
	bcc valid
	ldx #<invalid_address_str
	ldy #>invalid_address_str
	jsr printstr
	ldy #0
	bra getstr
valid	ldx ip_idx
	sta net.open.ip, x
	inx
	cpx #4
	beq done
	stx ip_idx
	plx
	inx
	inx
	ldy #0
	bra chr
done	plx
	rts
	.endproc

get_port .proc
	ldx #<enter_port_str
	ldy #>enter_port_str
	jsr printstr
getstr	ldy #5
	jsr get_str
	dey
	phy
cpystr	lda tmp_str, y
	sta num_str, y
	dey
	bpl cpystr

	ply
	jsr str2bin16
	bcc valid
	ldx #<invalid_port_str
	ldy #>invalid_port_str
	jsr printstr
	bra getstr
valid	lda tmp_num
	sta net.open.socket_arg0
	lda tmp_num + 1
	sta net.open.socket_arg0 + 1
	rts
	.endproc

	; convert string in num_str[0:Y] to unsigned integer
	; Args
	;   num_str - number
	;   Y - index of last character of number
	; Result
	;   tmp_num - integer result
	;   C - set if overflow or invalid
	; Clobbers
	;   X
	; Mode
str2bin16 .proc
	sty num_str_end
	; x - position in string
	ldx #0
	; tmp_num - the result
	stz tmp_num
	stz tmp_num + 1
	clc
digit
	; tmp_num2 = tmp_num
	lda tmp_num
	sta tmp_num2
	lda tmp_num + 1
	sta tmp_num2 + 1
	; tmp_num *= 8
	; any overflow = invalid number
	rol tmp_num
	rol tmp_num + 1
	bcs num_bad
	rol tmp_num
	rol tmp_num + 1
	bcs num_bad
	rol tmp_num
	rol tmp_num + 1
	bcs num_bad
	; tmp_num += tmp_num2
	; again fail on overflow
	lda tmp_num
	adc tmp_num2
	sta tmp_num
	lda tmp_num + 1
	adc tmp_num2 + 1
	sta tmp_num + 1
	bcs num_bad
	; tmp_num += tmp_num2
	; again fail on overflow
	lda tmp_num
	adc tmp_num2
	sta tmp_num
	lda tmp_num + 1
	adc tmp_num2 + 1
	sta tmp_num + 1
	bcs num_bad
	; add next digit
	; again fail on overflow
	lda num_str, x
	and #$ff
	cmp #$30
	bmi num_bad
	cmp #$3a
	bpl num_bad
	sec
	sbc #$30
	clc
	adc tmp_num
	sta tmp_num
	lda tmp_num + 1
	adc #0
	sta tmp_num + 1
	; at end of string?
	cpx num_str_end
	; yes, exit
	beq num_good
	; no, next digit
	inx
	bra digit
num_good
	clc
	rts
num_bad
	sec
	rts
	.endproc

	; convert string in num_str[0:Y] to unsigned integer
	; Args
	;   num_str - number
	;   Y - index of last character of number
	; Result
	;   A - integer result
	;   C - set if overflow or invalid
	; Clobbers
	;   X
str2bin8 .proc
	sty num_str_end
	; x - position in string
	ldx #0
	; tmp_num - the result
	stz tmp_num
digit
	; tmp_num *= 10
	; any overflow = invalid number
	lda tmp_num
	clc
	rol a
	bcs num_bad
	rol a
	bcs num_bad
	rol a
	bcs num_bad
	adc tmp_num
	bcs num_bad
	adc tmp_num
	bcs num_bad
	sta tmp_num
	; add next digit
	; again fail on overflow
	lda num_str, x
	and #$ff
	cmp #$30
	bmi num_bad
	cmp #$3a
	bpl num_bad
	sec
	sbc #$30
	clc
	adc tmp_num
	bcs num_bad
	sta tmp_num
	; at end of string?
	cpx num_str_end
	; yes, exit
	beq num_good
	; no, next digit
	inx
	bra digit
num_good
	lda tmp_num
	clc
	rts
num_bad
	sec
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
invalid_address_str
	.text $0d, "INVALID ADDRESS", $0d
enter_address_str
	.null "ENTER ADDRESS: "
invalid_port_str
	.text $0d, "INVALID PORT", $0d
enter_port_str
	.null "ENTER PORT: "
chrbuf
tmp_str
	.fill 50, 0
tmp_str_end
	.fill 1
num_str
	.fill 5, 0
num_str_end
	.fill 1
ip_idx
	.fill 1, 0
tmp_num
	.fill 2
tmp_num2
	.fill 2
net_bin_str .text "NET.BIN"
	.endsection
