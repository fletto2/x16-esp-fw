;----------------------------------------------------------------------
; I2C Driver
;----------------------------------------------------------------------
; (C)2015-2022 Dieter Hauer, Michael Steil, Joe Burks
; License: 2-clause BSD

pr  = $9f01
ddr = $9f03
SDA = (1 << 0)
SCL = (1 << 1)

i2c_mutex = $2c0

;---------------------------------------------------------------
; scl_high
;
; Function: Release I2C clock signal and let pullups float it to
;           logic 1 level.
;
; Pass:      None
;
; Return:    None
;
; I2C Exit:  SDA: unchanged
;            SCL: Z
;---------------------------------------------------------------
scl_high .macro 
	.block
	lda #SCL
	trb ddr

wait_for_clk:
	lda pr
	and #SCL
	beq wait_for_clk
	.endblock
	.endmacro

;---------------------------------------------------------------
; scl_low
;
; Function: Actively drive I2C clock low
;
; Pass:      None
;
; Return:    None
;
; I2C Exit:  SDA: unchanged
;            SCL: 0
;---------------------------------------------------------------
scl_low .macro
	lda #SCL
	tsb ddr
	.endmacro

;---------------------------------------------------------------
; sda_high
;
; Function: Release SDA signal and let pull up resistors return
;           it to logic 1 level
;
; Pass:      None
;
; Return:    None
;
; I2C Exit:  SDA: Z
;            SCL: unchanged
;---------------------------------------------------------------
sda_high .macro
	lda #SDA
	trb ddr
	.endmacro

;---------------------------------------------------------------
; sda_low
;
; Function: Actively drive the SDA signal low
;
; Pass:      None
;
; Return:    None
;
; I2C Exit:  SDA: 0
;            SCL: unchanged
;---------------------------------------------------------------
sda_low .macro
	lda #SDA
	tsb ddr
	.endmacro

;---------------------------------------------------------------
; send_bit
;
; Function: Send a single bit over I2C.
; Pass:      C    bit value to send.
;
; Return:    None
;
; I2C Exit: SDA: Z if C is set;
;                0 if C is clear
;           SCL: 0
;---------------------------------------------------------------
send_bit .macro
	.block
	bcs _1
	#sda_low
	bra _2
_1:	#sda_high
_2:	#scl_high
	#scl_low
	.endblock
	.endmacro

;---------------------------------------------------------------
; rec_bit
;
; Function: Clock in a single bit from a device over I2C
;
; Pass:      None
;
; Return:    c    bit value received
;
; I2C Exit:  SDA: Z
;            SCL: 0
;---------------------------------------------------------------
rec_bit .macro
	#sda_high		; Release SDA so that device can drive it
	#scl_high
	lda pr
	lsr a	                ; bit -> C
	#scl_low
	.endmacro

;---------------------------------------------------------------
; i2c_ack
;
; Function: Send an I2C ACK.
;
; Pass:      None
;
; Return:    None
;
; I2C Exit: SDA: Z
;           SCL: 0
;---------------------------------------------------------------
i2c_ack .macro
	clc
	#send_bit
	.endmacro

;---------------------------------------------------------------
; i2c_nack
;
; Function: Send an I2C NAK.
;
; Pass:      None
;
; Return:    None
;
; I2C Exit: SDA: Z
;           SCL: 0
;---------------------------------------------------------------
i2c_nack .macro
	sec
	#send_bit
	.endmacro

	.section code
;---------------------------------------------------------------
; i2c_write_byte
;
; Function: Write a byte value to an offset of an I2C device
;
; Pass:      a    value
;            x    7-bit device address
;            y    offset
;
; Return:    x    device (preserved)
;            y    offset (preserved)
;            c	  1 on error (NAK)
;---------------------------------------------------------------
i2c_write_byte	.proc
	php
	sei
	phx
	phy

	ldy i2c_mutex
	bne error
	
	ply
	phy

	jsr i2c_write_first_byte
	bcs error
	jsr i2c_write_stop

	ply
	plx
	plp
	clc
	rts

error:
	ply
	plx
	plp
	sec
	rts
	.endproc

;---------------------------------------------------------------
; i2c_write_first_byte
; 
; Function: Writes one byte over I2C without stopping the
;           transmission. Subsequent bytes may be written by
;           i2c_write_next_byte. When done, call function
;           i2c_write_stop to close the I2C transmission.
;
; Pass:      a    value
;            x    7-bit device address
;            y    offset
;
; Return:    c    1 on error (NAK)
;---------------------------------------------------------------
i2c_write_first_byte	.proc
	pha                ; value
	lda i2c_mutex
	bne error

	jsr i2c_init
	jsr i2c_start
	txa                ; device
	asl a
	phy
	jsr i2c_write
	ply
	bcs error
	tya                ; offset
	phy
	jsr i2c_write
	ply
	pla                ; value
	jsr i2c_write
	clc
	rts

error:
	pla                ; value
	sec
	rts
	.endproc

;---------------------------------------------------------------
; i2c_write_stop
;
; Function:	Stops I2C transmission that has been initialized
;			with i2c_write_first_byte
;
; Pass:		Nothing
;
; Return:	Nothing
;---------------------------------------------------------------
i2c_write_stop	.proc
	lda i2c_mutex
	beq +
	rts
+	jmp i2c_stop
	.endproc


;---------------------------------------------------------------
; Copyright (c) 2015, Dieter Hauer
; All rights reserved.
;
; Redistribution and use in source and binary forms, with or without
; modification, are permitted provided that the following conditions are met:
;
; 1. Redistributions of source code must retain the above copyright notice, this
;    list of conditions and the following disclaimer.
; 2. Redistributions in binary form must reproduce the above copyright notice,
;    this list of conditions and the following disclaimer in the documentation
;    and/or other materials provided with the distribution.
;
; THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
; ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
; WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
; DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR
; ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
; (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
; ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
; (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
; SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

;---------------------------------------------------------------
; i2c_write
;
; Function: Write a single byte over I2C
;
; Pass:      a    byte to write
;
; Return:    c    0 if ACK, 1 if NAK
;
; I2C Exit:  SDA: Z
;            SCL: 0
;---------------------------------------------------------------
i2c_write:
	ldx #8
i2c_write_loop:
	rol a
	tay
	#send_bit
	tya
	dex
	bne i2c_write_loop
	#rec_bit     ; C = 0: success
	rts

;---------------------------------------------------------------
; i2c_stop
;
; Function: Signal an I2C stop condition. This is done by driving
;           SDA high while SCL high.
;
; Pass:      None
;
; Return:    None
;
; I2C Exit:  SDA: Z
;            SCL: Z
;---------------------------------------------------------------
i2c_stop:
	sda_low
	jsr i2c_brief_delay
	scl_high
	jsr i2c_brief_delay
	sda_high
	jsr i2c_brief_delay
	rts

;---------------------------------------------------------------
; i2c_start
;
; Function: Signal an I2C start condition. The start condition
;           drives the SDA signal low prior to driving SCL low.
;           Start/Stop is the only time when it is legal to for
;           SDA to change while SCL is high. Both SDA and SCL
;           will be in the LOW state at the end of this function.
;
; Pass:      None
;
; Return:    None
;
; I2C Exit:  SDA: 0
;            SCL: 0
;---------------------------------------------------------------
i2c_start:
	sda_low
	jsr i2c_brief_delay
	scl_low
	rts

;---------------------------------------------------------------
; i2c_init
;
; Function: Configure VIA for being an I2C controller.
;
; Pass:      None
;
; Return:    None
;
; I2C Exit:  SDA: Z
;            SCL: Z
;---------------------------------------------------------------
i2c_init:
	lda #SDA | SCL
	trb pr
	#sda_high
	#scl_high
	rts

;---------------------------------------------------------------
; i2c_brief_delay
;
; Function: delay CPU execution to give I2C signals a chance to
;           settle and devices to respond.
;
; Pass:      None
;
; Return:    None
;---------------------------------------------------------------
i2c_brief_delay:
	pha
	pla
	pha
	pla
	rts

;---------------------------------------------------------------
; i2c_restore
;
; Function:
;   Restore i2c driver
;---------------------------------------------------------------
i2c_restore:
	stz i2c_mutex
	jmp i2c_stop

	.endsection
