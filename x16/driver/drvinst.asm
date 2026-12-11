; vim: set syntax=64tass
; SPDX-License-Identifier: MIT

*	= $0801
	.byte $0b, $08
	.byte $d9, $07
	.byte $9e
	.null "2061"
	.word $0000

	romb = $1
	.weak
BANK	= 31		; -D BANK=30 builds a test installer for the blank bank 30
	.endweak
	GETIN = $ffe4
	CHROUT = $ffd2
	key = $02

main	.block
	ldx #0
-	lda msg, x
	beq waitkey
	jsr CHROUT
	inx
	bra -
waitkey	jsr GETIN
	cmp #0
	beq waitkey
	sta key
	ldx #0
-	lda msg2, x
	beq waitkey2
	jsr CHROUT
	inx
	bra -
waitkey2 jsr GETIN
	cmp #0
	beq waitkey2
	cmp key
	beq waitkey2

	; the image must be intact before anything is erased: a partial load
	; (e.g. started from another program) would flash a broken driver
	jsr imgsum
	lda sum1
	cmp #<DRVSUM
	bne badimg
	lda sum2
	cmp #>DRVSUM
	beq imgok
badimg	lda #<msgbad
	ldx #>msgbad
	jmp print

imgok	lda romb
	sta romsave
	; disable hooks first, the IRQ would call the old stub into the new bank
	.if BANK == 31
	lda $00
	pha
	stz $00
	stz $af00
	pla
	sta $00
	.endif
	sei

	; erase the four 4 KB sectors of the bank
	lda #$c0
-	sta dst+1
	stz dst
	jsr erasesect
	bcs failed
	lda dst+1
	clc
	adc #$10
	bne -

	; program 16 KB, each byte polled and read back
	lda #<driver
	sta src
	lda #>driver
	sta src+1
	stz dst
	lda #$c0
	sta dst+1
next	lda (src)
	cmp #$ff		; erased already
	beq +
	jsr writebyte
	bcs failed
+	inc src
	bne +
	inc src+1
+	inc dst
	bne next
	inc dst+1
	bne next		; $ffff -> $0000: all 16 KB done

	; compare the whole bank with the image (also covers the skipped $FF bytes)
	lda #<driver
	sta src
	lda #>driver
	sta src+1
	lda #$c0
	sta dst+1
	ldy #0
-	lda (src),y
	cmp (dst),y
	bne failed
	iny
	bne -
	inc src+1
	inc dst+1
	bne -

	.if BANK != 31
	; test build: leave the scratch bank blank again, and check every byte
	lda #$c0
-	sta dst+1
	stz dst
	jsr erasesect
	bcs failed
	lda dst+1
	clc
	adc #$10
	bne -
	lda #$c0
	sta dst+1
	ldy #0
-	lda (dst),y
	cmp #$ff
	bne failed
	iny
	bne -
	inc dst+1
	bne -
	.endif

	lda romsave
	sta romb
	cli
	lda #<msg3
	ldx #>msg3
	jmp print

failed	lda romsave
	sta romb
	cli
	lda #<msgfail
	ldx #>msgfail
	jmp print
.endblock

src	= $30
dst	= $32
sum1	= $34
sum2	= $35
tmp	= $36
cnt	= $37			; 3 bytes
romsave	= $3a

; Print the zero-terminated text at A/X (low/high). Clobbers A, Y, src.
print	.proc
	sta src
	stx src+1
	ldy #0
-	lda (src),y
	beq +
	jsr CHROUT
	iny
	bne -
+	rts
	.endproc

; Fletcher-16 style sum of the 16 KB image into sum1/sum2 (DRVSUM is filled
; in by the build, see drvsum.py). Clobbers A, X, Y, src.
imgsum	.proc
	lda #<driver
	sta src
	lda #>driver
	sta src+1
	stz sum1
	stz sum2
	ldx #64
	ldy #0
-	lda (src),y
	clc
	adc sum1
	sta sum1
	clc
	adc sum2
	sta sum2
	iny
	bne -
	inc src+1
	dex
	bne -
	rts
	.endproc

; Flash command preamble: $AA to $5555, $55 to $2AAA, then A to $5555.
; Bank 1 maps flash $4000-$7FFF, bank 0 $0000-$3FFF, at $C000.
; Leaves romb = 1. Clobbers A.
flashcmd .proc
	pha
	lda #1
	sta romb
	lda #$aa
	sta $c000 + $5555 - $4000
	stz romb
	lda #$55
	sta $c000 + $2aaa
	lda #1
	sta romb
	pla
	sta $c000 + $5555 - $4000
	rts
	.endproc

; Erase the sector at dst (bank BANK). C set on timeout or if not all $FF.
; Leaves romb = BANK. Clobbers A, cnt.
erasesect .proc
	lda #$80
	jsr flashcmd
	lda #$aa
	sta $c000 + $5555 - $4000
	stz romb
	lda #$55
	sta $c000 + $2aaa
	lda #BANK
	sta romb
	lda #$30
	sta (dst)
	lda #64			; ~4M polls: seconds even at 14 MHz (max erase 25 ms)
	jsr waitdone
	bcs +
	lda (dst)
	cmp #$ff		; C=1 on equal, so clear it explicitly
	sec
	bne +
	clc
+	rts
	.endproc

; Program the byte in A at dst (bank BANK) and read it back. C set on failure.
; Leaves romb = BANK. Clobbers A, tmp, cnt.
writebyte .proc
	sta tmp
	lda #$a0
	jsr flashcmd
	lda #BANK
	sta romb
	lda tmp
	sta (dst)
	lda #1			; 64K polls (max program 20 us)
	jsr waitdone
	bcs +
	lda (dst)
	cmp tmp			; C=1 on equal, so clear it explicitly
	sec
	bne +
	clc
+	rts
	.endproc

; Wait for the flash's embedded algorithm (DQ6 stops toggling) instead of a
; delay counted for 8 MHz, so any CPU clock works. A = timeout in 64K polls.
; C set on timeout. Clobbers A, cnt.
waitdone .proc
	sta cnt+2
	stz cnt
	stz cnt+1
-	lda (dst)
	eor (dst)
	and #$40
	beq done
	dec cnt
	bne -
	dec cnt+1
	bne -
	dec cnt+2
	bne -
	sec
	rts
done	clc
	rts
	.endproc

msg
	.text $93, "THIS PROGRAM WILL INSTALL THE CALYPSO", $0d
	.text "DRIVER INTO ROM BANK ", format("%d", BANK), $0d
	.text "", $0d
	.null "PRESS ANY KEY TO CONTINUE...", $0d

msg2
	.null "PRESS A DIFFERENT KEY TO CONTINUE...", $0d

msg3
	.text "", $0d
	.null "DONE, NOW RESET THE X16", $0d

msgbad
	.text "", $0d
	.text "THE DRIVER IMAGE IN MEMORY IS DAMAGED,", $0d
	.text "NOTHING WAS WRITTEN. LOAD AND RUN", $0d
	.null "DRVINST.PRG FROM THE BASIC PROMPT.", $0d

msgfail
	.text "", $0d
	.text "FLASH WRITE FAILED. IS THE ROM", $0d
	.text "WRITE-PROTECTED (JUMPER J1)? THE DRIVER", $0d
	.null "MAY BE MISSING UNTIL THIS SUCCEEDS.", $0d

.include "driver.asm"
