/*
 * XMSG wire layer tests - the HDLC byte framing of external/libxmsg (src/libhdlc/byte_frame.c)
 * checked against frames that real SINTRAN III machines sent each other.
 *
 * Source of every frame below: NDInsight SINTRAN/XMSG/DOC/captures/TRIO-SEQUENCE-2026-08-11/
 * hdlc-trio.pcapng, the TCP streams of an HDLC-over-TCP link (TCP port 10366) between system 103
 * (real SINTRAN III on an emulated ND-100) and system 19999 (0x4E1F). Each line is the bytes
 * between two 0x7E flags, as they crossed the TCP stream: address, control, information, FCS low
 * byte, FCS high byte, with 0x7E/0x7D escaped as 0x7D 0x5E / 0x7D 0x5D. Every frame in that
 * capture (195 + 61 + 82 + 3) has a good FCS under CRC-16/X.25 (polynomial 0x8408, start 0xFFFF,
 * good residue 0xF0B8), the same rule as nd100x src/devices/hdlc/hdlc_frame.c.
 *
 * What the tests prove: libxmsg decodes each real frame with a good FCS, encodes the decoded
 * frame back to exactly the captured bytes when it escapes only 0x7E and 0x7D (as nd100x and the
 * real machines do), and finds a valid SINTRAN header (checksum included) in each data frame.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "libhdlc/byte_frame.h"
#include "libxmsg/sintran/sintran_hdr.h"
#include "libxmsg/xmsg/xmsg_dg.h"

static int checks;
static int failures;

static void check(int ok, const char *what)
{
    checks++;
    if (!ok) {
        failures++;
        printf("FAIL: %s\n", what);
    }
}

typedef struct {
    const char *name;
    const char *hex;  /* the bytes between the flags, escapes and FCS included */
    int datagram;     /* address 0x09 family: the information field starts with a SINTRAN header */
} RealFrame;

static const RealFrame frames[] = {
    /* system 103 to 19999: SABM with P, information = own system number 0x0067 */
    { "SABM from 103", "013f0067b53b", 0 },
    /* 103: UA with F, information 0x0067 */
    { "UA from 103", "017300676098", 0 },
    /* 103: reachability request, Flags1 FFFF */
    { "reachability from 103", "0922211300194e1f0067ffff0001904cc4a2", 1 },
    /* 103: data frame, the FA-SERVER connect letter */
    { "data from 103",
      "09442113000e4e1f0067000000249034210086e44e1f00000067033100241b410014ff0a2a46412d5345525645"
      "52fe0644313939393907e2000000026400a200ff0070aa", 1 },
    /* 19999 to 103: data frame whose information holds a 0x7E, sent as 7D 5E */
    { "data from 19999 with an escaped 7E",
      "09222113000e00674e1f00170008903921008284006703314e1f0211000807c00002008200007d5e18", 1 },
};

static size_t from_hex(const char *hex, uint8_t *out, size_t cap)
{
    size_t n = 0;
    while (hex[0] && hex[1] && n < cap) {
        unsigned v;
        sscanf(hex, "%2x", &v);
        out[n++] = (uint8_t)v;
        hex += 2;
    }
    return n;
}

static void test_real_frame(const RealFrame *f)
{
    char what[160];
    uint8_t wire[700];
    size_t n = 0;
    wire[n++] = BYTE_FRAME_FLAG;
    n += from_hex(f->hex, wire + n, sizeof wire - 2);
    wire[n++] = BYTE_FRAME_FLAG;

    uint8_t buf[700];
    byte_frame_rx rx;
    byte_frame_rx_init(&rx, buf, sizeof buf, true);
    size_t used = 0;
    byte_frame_rx_status st = byte_frame_rx_feed(&rx, wire, n, &used);
    snprintf(what, sizeof what, "%s: decodes as one frame with a good FCS", f->name);
    check(st == BYTE_FRAME_RX_FRAME && used == n, what);
    if (st != BYTE_FRAME_RX_FRAME) return;

    size_t len = 0;
    const uint8_t *fr = byte_frame_rx_frame(&rx, &len);
    uint8_t frame[700];
    memcpy(frame, fr, len);

    uint8_t again[1500];
    size_t m = byte_frame_encode_accm(frame, len, BYTE_FRAME_ACCM_NONE, true, again, sizeof again);
    snprintf(what, sizeof what, "%s: encodes back to the captured bytes", f->name);
    check(m == n && memcmp(again, wire, n) == 0, what);

    if (f->datagram) {
        XmsgDatagram dg;
        snprintf(what, sizeof what, "%s: SINTRAN header parses with a good checksum", f->name);
        check(len > 2 && xmsg_dg_parse(frame + 2, len - 2, &dg) == XMSG_OK, what);
    }
}

static void test_bad_fcs_is_refused(void)
{
    /* The SABM above with the last FCS byte changed. */
    uint8_t wire[] = { 0x7E, 0x01, 0x3F, 0x00, 0x67, 0xB5, 0x3C, 0x7E };
    uint8_t buf[64];
    byte_frame_rx rx;
    byte_frame_rx_init(&rx, buf, sizeof buf, true);
    size_t used = 0;
    check(byte_frame_rx_feed(&rx, wire, sizeof wire, &used) == BYTE_FRAME_RX_FCS_ERROR,
          "a real frame with one FCS byte changed is refused as an FCS error");
}

int main(void)
{
    for (size_t i = 0; i < sizeof frames / sizeof frames[0]; i++) test_real_frame(&frames[i]);
    test_bad_fcs_is_refused();
    printf("test_xmsg_wire: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
