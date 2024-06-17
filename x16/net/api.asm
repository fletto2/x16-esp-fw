net	.namespace

num_zp_args	= $02
zp_args		= $04

CMD_OPEN           = 10
CMD_CLOSE          = 11
CMD_SEND           = 12
CMD_RECV           = 13
CMD_POLL           = 14
CMD_GETHOSTBYNAME  = 15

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

		.virtual $a000
	open	.block
	ip	    = $0004
	ip_ty	    = $0014
	socket	    = $0015
	socket_ty   = $0016
	socket_arg0 = $0017
	socket_arg1 = $0018
		.endblock
		.endvirtual

		.virtual $a003
	close	.block
	socket	= $0004
		.endblock
		.endvirtual

		.virtual $a006
	send	.block
	socket	= $0004
	buf_sz	= $0005
	buf	= $0007

	res	= $0004
	sent_sz	= $0005
		.endblock
		.endvirtual

		.virtual $a009
	recv	.block
	socket	= $0004
	buf_sz	= $0005
	buf	= $0007

	res	= $0004
	recv_sz	= $0005
		.endblock
		.endvirtual

		.virtual $a00c
	poll	.block
	socket	= $0004
		.endblock
		.endvirtual

		.virtual $a00f
	gethostbyname	.block
	buf     = $0004
	size    = $0006
		.endblock
		.endvirtual
	.endnamespace
