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
SETLFS = $ffba
LOAD = $ffd5
enter_basic = $ff47
kbdbuf_get_modifiers = $fec0
screen_set_charset = $ff62
	.endblock

x16	.block
ram_bank = $00
	.endblock

.if cfg==0
xy16	.macro
	.xl
	rep #$10
	.endmacro

xy8	.macro
	.xs
	sep #$10
	.endmacro

am16	.macro
	.al
	rep #$20
	.endmacro

am8	.macro
	.as
	sep #$20
	.endmacro
.endif

strptr = $22

	.section main
main
.if cfg==0
	jsr cpu_check
	bcs +
	rts

+	clc
	xce
.endif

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

	jsr do_80x24

.if cfg==0
	#xy16
	ldx #term_str
	jsr printstr
	.xs
.endif

.if cfg==1
	lda #127
	sta net.open.ip + 0
	stz net.open.ip + 1
	stz net.open.ip + 2
	lda #1
	sta net.open.ip + 3
	lda #23
	sta net.open.socket_arg0
	stz net.open.socket_arg0 + 1
.else
	jsr get_address
	lda #$0d
	jsr kernal.CHROUT
	jsr get_port
.endif

	lda #net.IP_V4
	sta net.open.ip_ty
	stz net.open.socket
	lda #net.SOCK_TCP
	sta net.open.socket_ty
	jsr net.open

.if cfg==0
	#xy16
	ldx #waiting_str
	jsr printstr
	.xs
.endif

-	jsr net.poll
	lda net.poll.socket
	and #net.SOCK_STAT_CONNECTED
	beq -

.if cfg==1
	jmp ansi_term
.endif

.if cfg==0
	#xy16
	ldx #connected_str
	jsr printstr
	.xs

	lda #$93
	jsr kernal.CHROUT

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
	sec
	xce
	jmp kernal.enter_basic
.endif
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

.if cfg==0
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

	; input string from user
	; Args
	;   Y - max length
	; Result
	;   Y - length
	; Clobbers
	;   A
	;   X
	;   Y
	; Mode
	;   Px = 1
	;   Pm = 1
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
	#xy16
	ldx #enter_address_str
	jsr printstr
	.xs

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
	#xy16
	ldx #invalid_address_str
	jsr printstr
	.xs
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
	#xy16
	ldx #enter_port_str
	jsr printstr
	.xs
getstr	ldy #5
	jsr get_str
	dey
	phy
cpystr	lda tmp_str, y
	sta num_str, y
	dey
	bpl cpystr
	#am16
	ply
	jsr str2bin16
	bcc valid
	#am8
	#xy16
	ldx #invalid_port_str
	jsr printstr
	.xs
	bra getstr
valid	sta net.open.socket_arg0
	#am8
	rts
	.endproc

str2bin_ .macro
	; convert string in num_str[0:num_str_end] to unsigned integer
	; Args
	;   num_str - number
	;   num_str_end - last character of number
	; Result
	;   A - integer result
	;   C - set if overflow or invalid
	; Clobbers
	;   X
	; Mode
	;   Pm = 0 - 16-bit result
	;   Pm = 1 - 8-bit result
	;   Px = 1
	sty num_str_end
	ldx #0
	lda #0
	pha
digit
	lda $01, s
	clc
	rol a
	bcs num_bad
	rol a
	bcs num_bad
	rol a
	bcs num_bad
	adc $01, s
	bcs num_bad
	adc $01, s
	bcs num_bad
	sta $01, s
	lda num_str, x
	and #$ff
	cmp #$30
	bmi num_bad
	cmp #$3a
	bpl num_bad
	sec
	sbc #$30
	clc
	adc $01, s
	bcs num_bad
	sta $01, s
	cpx num_str_end
	beq num_good
	inx
	bra digit
num_good
	clc
	pla
	rts
num_bad
	sec
	pla
	rts
	.endmacro


	; convert string in num_str[0:num_str_end] to unsigned integer
	; Args
	;   num_str - number
	;   num_str_end - last character of number
	; Result
	;   A - integer result
	;   C - set if overflow or invalid
	; Clobbers
	;   X
	; Mode
	;   Pm = 0
	;   Px = 1
str2bin16 .proc
	.al
	#str2bin_
	.endproc

	; convert string in num_str[0:num_str_end] to unsigned integer
	; Args
	;   num_str - number
	;   num_str_end - last character of number
	; Result
	;   A - integer result
	;   C - set if overflow or invalid
	; Clobbers
	;   X
	; Mode
	;   Pm = 1
	;   Px = 1
str2bin8 .proc
	.as
	#str2bin_
	.endproc
.endif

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
net_bin_str .text "NET.BIN"
	.endsection
