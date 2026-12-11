/* NETTEST.PRG: checks of the Calypso socket API (NET.BIN) against
 * calypso_net_testsrv.py on the PC. Build: cl65 -t cx16 -O -o NETTEST.PRG nettest.c
 * Run: LOAD"NETTEST.PRG",8 then RUN; the PC's address is set below. LOAD it
 * again before each RUN: cc65's run-once startup code is overwritten by the
 * variables. Works without a card in the Calypso (NET.BIN is built in;
 * LOAD"HTTP://PC:PORT/NETTEST.PRG",8).
 */
#include <cbm.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifndef PC_IP
#define PC_IP 192, 168, 1, 78
#endif

#define ZP      ((volatile unsigned char *)0x04)
#define NET_BANK 1

static const unsigned char pc_ip[4] = { PC_IP };
static unsigned char       buf[4096];
static unsigned            fails;
/* "HELLO" in ASCII, as it comes from the network */
static const unsigned char hello[5] = { 0x48, 0x45, 0x4C, 0x4C, 0x4F };
/* "GOT", "PING", "PONG" */
static const unsigned char got[3]  = { 0x47, 0x4F, 0x54 };
static const unsigned char ping[4] = { 0x50, 0x49, 0x4E, 0x47 };
static const unsigned char pong[4] = { 0x50, 0x4F, 0x4E, 0x47 };

static void call(unsigned addr)
{
    *(volatile unsigned char *)0 = NET_BANK;
    ((void (*)(void))addr)();
}

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        fails++;
}

static unsigned char poll1(unsigned char sock)
{
    call(0xA00C);
    return ZP[sock];
}

static unsigned char gethost(const char *name, unsigned char *ip)
{
    static char n[64];
    strcpy(n, name);
    *(char **)(ZP + 0) = n;
    ZP[2] = (unsigned char)strlen(n);
    call(0xA00F);
    memcpy(ip, (const void *)ZP, 17);
    return ZP[17];
}

static unsigned char sopen(unsigned char sock, unsigned char type, const unsigned char *ip4, unsigned port)
{
    memset((void *)ZP, 0, 21);
    if (ip4 != NULL)
        memcpy((void *)ZP, ip4, 4);
    ZP[16] = 4;
    ZP[17] = sock;
    ZP[18] = type;
    ZP[19] = (unsigned char)port;
    ZP[20] = (unsigned char)(port >> 8);
    call(0xA000);
    return ZP[0];
}

static void sclose(unsigned char sock)
{
    ZP[0] = sock;
    call(0xA003);
}

static unsigned ssend(unsigned char sock, const void *p, unsigned n, unsigned char *res)
{
    ZP[0] = sock;
    *(unsigned *)(ZP + 1) = n;
    *(const void **)(ZP + 3) = p;
    call(0xA006);
    *res = ZP[0];
    return *(unsigned *)(ZP + 1);
}

static unsigned srecv(unsigned char sock, void *p, unsigned n, unsigned char *res)
{
    ZP[0] = sock;
    *(unsigned *)(ZP + 1) = n;
    *(void **)(ZP + 3) = p;
    call(0xA009);
    *res = ZP[0];
    return *(unsigned *)(ZP + 1);
}

/* waits for one of the bits; 0 on timeout */
static unsigned char wait_stat(unsigned char sock, unsigned char mask, unsigned secs)
{
    clock_t end = clock() + secs * CLOCKS_PER_SEC;
    unsigned char st;
    do {
        st = poll1(sock);
        if (st & mask)
            return st;
    } while (clock() < end);
    return 0;
}

static unsigned char pat(unsigned long i)
{
    return (unsigned char)(i * 7 + (i >> 8) + 3);
}

/* T3: echo, also many open/close cycles (pcb leak, detach) */
static void echo_rounds(unsigned rounds)
{
    unsigned r, i, got, n;
    unsigned char res, st, bad = 0;

    for (r = 0; r < rounds && !bad; r++) {
        sopen(0, 1, pc_ip, 8790);
        if (!(wait_stat(0, 2, 10) & 2)) {
            printf("  round %u: no connect\n", r);
            bad = 1;
            break;
        }
        for (i = 0; i < 1000; i++)
            buf[i] = pat(i + r);
        n = 0;
        while (n < 1000) {
            n += ssend(0, buf + n, 1000 - n, &res);
            if (res != 0) {
                bad = 2;
                break;
            }
        }
        memset(buf, 0, 1000);
        got = 0;
        while (got < 1000 && !bad) {
            st = wait_stat(0, 1, 10);
            if (!(st & 1)) {
                printf("  round %u: echo stalled at %u\n", r, got);
                bad = 3;
                break;
            }
            got += srecv(0, buf + got, 1000 - got, &res);
        }
        for (i = 0; i < 1000 && !bad; i++)
            if (buf[i] != pat(i + r))
                bad = 4;
        sclose(0);
    }
    printf("  %u rounds\n", r);
    check(!bad, "tcp echo 1000 bytes, open/close each");
}

int main(void)
{
    unsigned char ip[17], res, st, ok;
    unsigned      i, n, total;
    clock_t       t;

    printf("nettest\n");
    *(unsigned char *)0 = NET_BANK;
    cbm_k_setlfs(1, 8, 2);
    /* cc65 turns "A"-"Z" into shifted PETSCII: lowercase is the plain name */
    cbm_k_setnam("net.bin");
    i = cbm_k_load(0, 0xA000);
    if (i <= 0xA000) {
        printf("net.bin load failed: %04x st %02x\n", i, cbm_k_readst());
        return 1;
    }

    /* T1, T2: name lookups, also one that fails (crashed the ESP) */
    res = gethost("192.168.1.78", ip);
    check(res == 0 && ip[16] == 4 && memcmp(ip, pc_ip, 4) == 0, "gethostbyname literal");
    res = gethost("nosuchhost.invalid", ip);
    check(res == 1, "gethostbyname unknown -> 1");
    res = gethost("codeberg.org", ip);
    printf("  codeberg.org %u.%u.%u.%u type %u res %u\n", ip[0], ip[1], ip[2], ip[3], ip[16], res);
    check(res == 0 && ip[16] == 4 && ip[0] != 0, "gethostbyname dns");

    /* T3: 40 connections, more than lwIP's 16 pcbs */
    echo_rounds(40);

    /* T4: the server closes first, 24 times: the pcb was never freed */
    ok = 1;
    for (i = 0; i < 24 && ok; i++) {
        sopen(1, 1, pc_ip, 8791);
        st = wait_stat(1, 1, 10);
        if (!(st & 1))
            ok = 0;
        t = clock() + CLOCKS_PER_SEC * 5;
        while ((poll1(1) & 2) && clock() < t)
            ;
        if (poll1(1) & 2)
            ok = 0;
        sclose(1);
        if (poll1(1) & 1) {
            printf("  has-data after close\n");
            ok = 0;
        }
    }
    printf("  %u connections\n", i);
    check(ok, "peer closes first, close, reopen");
    echo_rounds(3);

    /* T5: 200 KB to a slow reader: sent sizes must add up */
    sopen(2, 1, pc_ip, 8793);
    ok = (wait_stat(2, 2, 10) & 2) != 0;
    for (i = 0; i < sizeof(buf); i++)
        buf[i] = pat(i);
    total = 0;
    n = 0;
    t = clock() + CLOCKS_PER_SEC * 120;
    while (ok && total < 50 && clock() < t) {
        unsigned s = ssend(2, buf + n, sizeof(buf) - n, &res);
        if (res != 0) {
            printf("  send res %u\n", res);
            ok = 0;
        }
        n += s;
        if (n == sizeof(buf)) {
            n = 0;
            total++;
        }
    }
    sclose(2);
    printf("  sent %u x 4096\n", total);
    check(ok && total == 50, "tcp send 200 KB to a slow reader (see server log)");

    /* T6: UDP: the sender's address must have type 4 */
    ok = sopen(3, 4, NULL, 8792) == 0;
    printf("  udp open %u, waiting for datagram\n", ok);
    st = wait_stat(3, 1, 30);
    n = srecv(3, buf, sizeof(buf), &res);
    printf("  udp %u bytes from %u.%u.%u.%u type %u\n", n, buf[0], buf[1], buf[2], buf[3], buf[16]);
    check((st & 1) && n == 17 + 2 + 5 && buf[16] == 4 && memcmp(buf, pc_ip, 4) == 0 && memcmp(buf + 19, hello, 5) == 0,
        "udp sender address");

    /* T7: a second UDP socket on a port in use must fail */
    res = sopen(2, 4, NULL, 8792);
    printf("  second udp open on 8792: res %u\n", res);
    check(res != 0, "udp open on a port in use fails");
    sclose(2);
    sclose(3);

    /* T8: refused connect: error bit 2 with the code in bits 5-7 */
    sopen(2, 1, pc_ip, 8799);
    st = wait_stat(2, 4, 10);
    printf("  closed port: status %02x, code %u\n", st, st >> 5);
    check((st & 4) != 0 && (st & 2) == 0, "error bit on a refused connect");
    sclose(2);
    st = poll1(2);
    sopen(2, 1, pc_ip, 8790);
    st = wait_stat(2, 2, 10);
    check((st & 2) != 0 && (st & 4) == 0, "reopen clears the error bit");
    sclose(2);

    /* T9: the capability word of the NET.BIN read from the Calypso is the
     * firmware's, the same as net_caps ($a012) answers */
    i = *(unsigned *)0xA0FE;
    ZP[0] = ZP[1] = 0xFF;
    call(0xA012);
    n = *(unsigned *)ZP;
    printf("  net.bin caps %04x, firmware %04x\n", i, n);
    check(i != 0 && n == i, "caps word and net_caps agree");

    /* T10: the server sends BYE and closes its side (FIN): bit 3 set,
     * connected clear, and sending still works. The server tells what it
     * got by UDP to port 8795. */
    sopen(3, 4, NULL, 8795);
    sopen(2, 1, pc_ip, 8794);
    st = wait_stat(2, 8, 10);
    printf("  half close: status %02x\n", st);
    ok = (st & 8) != 0 && (st & 2) == 0;
    n = srecv(2, buf, sizeof(buf), &res);
    ok = ok && n == 5 && res == 0;
    n = ssend(2, hello, 5, &res);
    printf("  send after fin: %u bytes, res %u\n", n, res);
    ok = ok && n == 5 && res == 0;
    st = wait_stat(3, 1, 20);
    n = srecv(3, buf, sizeof(buf), &res);
    ok = ok && (st & 1) && n == 19 + 8 && memcmp(buf + 19, got, 3) == 0 && memcmp(buf + 22, hello, 5) == 0;
    sclose(2);
    ok = ok && (poll1(2) & 8) == 0;
    sclose(3);
    check(ok, "send after the peer closed its side");

    /* T11: a failed net_open shows at once: TCP to address 0.0.0.0 */
    res = sopen(2, 1, NULL, 8790);
    st = poll1(2);
    printf("  open 0.0.0.0: res %u, status %02x\n", res, st);
    check(res != 0 && st == 0xE4, "failed open shows $e4");

    /* T12: net_open on an open socket closes it: 24 times without
     * net_close (more than lwIP's 16 pcbs), then an echo */
    ok = 1;
    for (i = 0; i < 24 && ok; i++) {
        if (sopen(2, 1, pc_ip, 8790) != 0 || !(wait_stat(2, 2, 10) & 2))
            ok = 0;
    }
    printf("  %u opens\n", i);
    if (ok) {
        ssend(2, hello, 5, &res);
        st = wait_stat(2, 1, 10);
        n = srecv(2, buf, sizeof(buf), &res);
        ok = (st & 1) && n == 5 && memcmp(buf, hello, 5) == 0;
    }
    sclose(2);
    check(ok, "reopen without close");

    /* T13: UDP send: PING to the server's UDP echo on 8796, which
     * answers PONG + the data to the sending port */
    ok = sopen(3, 4, NULL, 8796) == 0;
    memset(buf, 0, 19);
    memcpy(buf, pc_ip, 4);
    buf[16] = 4;
    buf[17] = (unsigned char)8796;
    buf[18] = 8796 >> 8;
    memcpy(buf + 19, ping, 4);
    n = ssend(3, buf, 19 + 4, &res);
    printf("  udp send: %u bytes, res %u\n", n, res);
    ok = ok && n == 19 + 4 && res == 0;
    st = wait_stat(3, 1, 10);
    n = srecv(3, buf, sizeof(buf), &res);
    ok = ok && (st & 1) && n == 19 + 8 && memcmp(buf, pc_ip, 4) == 0 && buf[17] == (unsigned char)8796 &&
        memcmp(buf + 19, pong, 4) == 0 && memcmp(buf + 23, ping, 4) == 0;
    sclose(3);
    check(ok, "udp send and answer");

    printf("%u failed\n", fails);
    return 0;
}
