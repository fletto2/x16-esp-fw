%import textio
%import floats
%import shared_floats_functions
%import conv
%zeropage basicsafe
%encoding iso
%option enable_floats

net {
    const byte IP_V4 = 4
    const byte IP_V6 = 4

    const byte IP_PROTO_ICMP = 1

    const byte SOCK_RAW = 0
}

net_open {
    &ubyte[16] ip = $0004
    &ubyte ip_ty = $0014
    &ubyte socket = $0015
    &ubyte socket_ty = $0016
    &ubyte socket_arg0 = $0017

    &ubyte res = $0004

    inline asmsub go() clobbers(A,X,Y) {
        %asm {{
            jsr p8b_main.p8s_asmhack.net_open
        }}
    }
}

net_send {
    &ubyte socket = $0004
    &uword buf_sz = $0005
    &uword buf = $0007

    &ubyte res = $0004
    &uword sent_sz = $0005

    inline asmsub go() clobbers(A,X,Y) {
        %asm {{
            jsr p8b_main.p8s_asmhack.net_send
        }}
    }
}

net_recv {
    &ubyte socket = $0004
    &uword buf_sz = $0005
    &uword buf = $0007

    &ubyte res = $0004
    &ubyte recv_sz = $0005

    inline asmsub go() clobbers(A,X,Y) {
        %asm {{
            jsr p8b_main.p8s_asmhack.net_recv
        }}
    }
}

net_poll {
    &ubyte[4] socket = $0004

    inline asmsub go() clobbers(A,X,Y) {
        %asm {{
            jsr p8b_main.p8s_asmhack.net_poll
        }}
    }
}

main {
    %option force_output
    ubyte[4] ip

    sub asmhack() {
        %asminclude "../common/spi.asm"
        %asminclude "net.asm"
    }

    asmsub nmi() {
        %asm {{
            lda #$FF
            sta $9f15
            inc p8b_main.p8s_ping.p8v_time_overflow
            pla
            sta $01
            pla
            rti
        }}
    }

    asmsub innmi() {
        %asm {{
            pha
            php
            sep #$20
            lda $01
            pha
            lda #$FF
            sta $9f15
            inc p8b_main.p8s_ping.p8v_time_overflow
            pla
            sta $01
            plp
            pla
            rti
        }}
    }

    asmsub brk() {
        %asm {{
            lda #3
            sta $9f23
            lda #16
            sta $9f23
            lda $01
            sta $9f23
            lda #16
            sta $9f23
            stp
        }}
    }

    sub irq_setup() {
        &uword INNMI = $033c
        INNMI = &innmi
        &uword INBRK = $033a
        INBRK = &brk
        cx16.CBINV = &brk
        cx16.NMINV = &nmi
    }

    sub native() {
        %asm {{
            clc
            xce
        }}
    }

    sub unnative() {
        %asm {{
            sec
            xce
        }}
    }

    sub ping() {
        &uword via2_t1 = $9f14
        &ubyte via2_ier = $9f1e
        uword[8] icmp_echo
        uword seq
        uword time_end
        ubyte time_end_overflow
        ubyte time_overflow

        for seq in 0 to 9 {
            icmp_echo[0] = $0008         ; type = 8, code = 0
            icmp_echo[2] = $1234         ; identifier
            icmp_echo[3] = seq           ; sequence number
            icmp_echo[1] = 0
            icmp_echo[1] += icmp_echo[0]
            icmp_echo[1] += icmp_echo[2]
            icmp_echo[1] += icmp_echo[3]
            icmp_echo[1] = ~icmp_echo[1] ; checksum
            net_send.socket = 0
            net_send.buf_sz = 8
            net_send.buf = &icmp_echo
            time_overflow = 0
            via2_t1 = $ffff
            via2_ier = %11000000
            net_send.go()

            do {
                net_poll.go()
            } until net_poll.socket[0] == 1

            ubyte[36] icmp_resp
            net_recv.socket = 0
            net_recv.buf_sz = 36
            net_recv.buf = &icmp_resp
            net_recv.go()
            time_end = via2_t1
            time_end_overflow = time_overflow
            via2_ier = %01000000

            txt.print("0 bytes from ")
            print_ip()
            txt.print(": icmp_seq=")
            txt.print_ub(icmp_resp[20 + 6])
            txt.print(" ttl=")
            txt.print_ub(icmp_resp[8])
            txt.print(" time=")

            uword time_diff = $ffff - time_end
            float time = time_diff as float

            repeat time_end_overflow {
                time += 65536
            }

            time *= 0.25
            time *= 0.001
            floats.print(time)
            txt.print("ms")
            txt.nl()
        }
        via2_ier = %01000000
    }

    sub read_ip() {
        ubyte[80] buf
        ubyte sz
        ubyte i
        ubyte ip_part = 0
        uword next_chunk = &buf

        txt.print("Enter IPv4 address: ")
        sz = txt.input_chars(buf)

        for i in 0 to sz {
            if buf[i] != '.' and i != sz {
                continue
            }

            buf[i] = 0

            ip[ip_part] = conv.str2ubyte(next_chunk)

            if cx16.r15 == 0 {
                txt.print("\rInvalid address\r")
                goto read_ip
            }

            next_chunk = &buf[i + 1]
            ip_part += 1
        }

        txt.nl()
    }

    sub print_ip() {
        txt.print_ub(ip[0])
        txt.print(".")
        txt.print_ub(ip[1])
        txt.print(".")
        txt.print_ub(ip[2])
        txt.print(".")
        txt.print_ub(ip[3])
    }

    sub start() {
        native()
        irq_setup()
        txt.iso()

        read_ip()

        net_open.ip[0] = ip[0]
        net_open.ip[1] = ip[1]
        net_open.ip[2] = ip[2]
        net_open.ip[3] = ip[3]
        net_open.ip_ty = net.IP_V4
        net_open.socket = 0
        net_open.socket_ty = net.SOCK_RAW
        net_open.socket_arg0 = net.IP_PROTO_ICMP
        net_open.go()
        
        txt.print("PING ")
        print_ip()
        txt.print(", 0(28) bytes of data.")
        txt.nl()

        ping()

        unnative()
        return
    }
}
