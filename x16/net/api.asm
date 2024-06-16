net	.proc
IP_V4	      = 4
IP_V6	      = 6

IP_PROTO_ICMP = 1

SOCK_RAW      = 0
SOCK_TCP      = 1

SOCK_STAT_HAS_DATA  = 1
SOCK_STAT_CONNECTED = 2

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
