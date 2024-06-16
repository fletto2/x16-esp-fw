net	.proc
IP_V4	      = 4
IP_V6	      = 6

IP_PROTO_ICMP = 1

SOCK_RAW      = 0
SOCK_TCP      = 1
SOCK_DBG      = 2

SOCK_STAT_HAS_DATA  = 1
SOCK_STAT_CONNECTED = 2

; SOCK_DBG data looks like:
; tag [1 byte]
; tag-specific data [some bytes]
; ...

DBG_TAG_STR	= 0
; tag-specific data:
; null-terminated ASCII string, newline is \n only

DBG_TAG_UINT8	= 2
DBG_TAG_UINT16	= 4
DBG_TAG_UINT32	= 6
	DBG_BASE_HEX = 0
	DBG_BASE_DEC = 1
; tag-specific data:
; base: hex (0), decimal (1), binary (2) [1 byte]
; integer [1, 2, or 4 bytes]

DBG_TAG_INT8	= 1
DBG_TAG_INT16	= 3
DBG_TAG_INT32	= 5
; tag-specific data:
; integer [1, 2, or 4 bytes]

	open	.proc
	ip	    = $0004
	ip_ty	    = $0014
	socket	    = $0015
	socket_ty   = $0016
	socket_arg0 = $0017
	socket_arg1 = $0018
		.endproc

	close	.proc
	socket	= $0004
		.endproc

	send	.proc
	socket	= $0004
	buf_sz	= $0005
	buf	= $0007

	res	= $0004
	sent_sz	= $0005
		.endproc

	recv	.proc
	socket	= $0004
	buf_sz	= $0005
	buf	= $0007

	res	= $0004
	recv_sz	= $0005
		.endproc

	poll	.proc
	socket	= $0004
		.endproc

	gethostbyname .proc
	buf     = $0004
	size    = $0006
		.endproc
	.endproc
