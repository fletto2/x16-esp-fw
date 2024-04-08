	.data
nmi_tmp:
	.space 8
	.global spi_ready
spi_ready:
	.word 0

	.section .iram1,"ax"
	.global xt_nmi
	.type xt_nmi,@function
	.align 4
xt_nmi:
	movi a0, nmi_tmp
	s32i a1, a0, 0
	s32i a2, a0, 4

	movi a0, 0x60004040
	l32i a1, a0, 0
	movi a0, 0x6000430C
	bbci a1, 6, _cs_low
_cs_high:
	movi a1, (1 << 7) | 0x38
	s32i a1, a0, 0
	j _exit
_cs_low:
	movi a2, spi_ready
	l32i a1, a2, 0
	beqz a1, _exit
	movi a1, 0
	s32i a1, a2, 0
	movi a1, (1 << 7) | 0x3C
	s32i a1, a0, 0
_exit:
	movi a0, nmi_tmp
	l32i a1, a0, 0
	l32i a2, a0, 4
	rsr a0, EXCSAVE7
	rfi 7
