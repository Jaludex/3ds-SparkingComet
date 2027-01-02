#include "sc_uds.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/*
 * Phase 5 kill-gate harness:
 * Runs 5,400 frames (3 minutes @ 30 Hz) of 2 lockstep peers over real POSIX
 * UDP loopback sockets (127.0.0.1) wrapped in a deterministic latency + packet-loss
 * impairment shim, verifying 0 desyncs and bit-identical final simulation state.
 */

#define SOAK_FRAMES      5400u
#define IMPAIR_QUEUE_CAP 64u

typedef struct QueuedPkt {
    uint8_t data[12];
    uint32_t deliver_tick;
    uint8_t used;
} QueuedPkt;

typedef struct ImpairedUdpLink {
    ScNetTransport raw_udp;
    QueuedPkt queue[IMPAIR_QUEUE_CAP];
    uint32_t cur_tick;
    uint32_t rng;
    uint32_t drop_pct;      /* 0..100 */
    uint32_t max_delay_ticks;
    uint32_t dropped_count;
} ImpairedUdpLink;

static uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13u;
    x ^= x >> 17u;
    x ^= x << 5u;
    *s = x;
    return x;
}

static int impaired_send(void *vctx, const void *buf, size_t len) {
    ImpairedUdpLink *link = (ImpairedUdpLink *)vctx;
    if (len != 12u) {
        return 0;
    }
    if ((xorshift32(&link->rng) % 100u) < link->drop_pct) {
        link->dropped_count++;
        return 1; // Pretend sent; packet was dropped on the air.
    }
    for (size_t i = 0u; i < IMPAIR_QUEUE_CAP; ++i) {
        if (!link->queue[i].used) {
            memcpy(link->queue[i].data, buf, 12u);
            uint32_t d = (link->max_delay_ticks > 0u)
                ? (1u + (xorshift32(&link->rng) % link->max_delay_ticks))
                : 0u;
            link->queue[i].deliver_tick = link->cur_tick + d;
            link->queue[i].used = 1u;
            return 1;
        }
    }
    return 0;
}

static void impaired_flush_due(ImpairedUdpLink *link) {
    for (size_t i = 0u; i < IMPAIR_QUEUE_CAP; ++i) {
        if (link->queue[i].used && link->cur_tick >= link->queue[i].deliver_tick) {
            link->raw_udp.send_fn(link->raw_udp.ctx, link->queue[i].data, 12u);
            link->queue[i].used = 0u;
        }
    }
    link->cur_tick++;
}

static int impaired_recv(void *vctx, void *buf, size_t max_len, size_t *out_len) {
    ImpairedUdpLink *link = (ImpairedUdpLink *)vctx;
    return link->raw_udp.recv_fn(link->raw_udp.ctx, buf, max_len, out_len);
}

static uint32_t step_sim_state(uint32_t prev_hash, uint32_t frame,
                               const ScNetInputPacket *p0, const ScNetInputPacket *p1) {
    // Deterministic FNV-1a-like fold of both players' ordered inputs.
    uint32_t h = prev_hash ^ 0x811C9DC5u;
    h = (h ^ frame) * 16777619u;
    h = (h ^ ((uint32_t)p0->buttons | ((uint32_t)p0->stick_x << 16u) | ((uint32_t)p0->stick_y << 24u))) * 16777619u;
    h = (h ^ ((uint32_t)p1->buttons | ((uint32_t)p1->stick_x << 16u) | ((uint32_t)p1->stick_y << 24u))) * 16777619u;
    return h == 0u ? 1u : h;
}

static void test_packet_wire_roundtrip(void) {
    ScNetInputPacket in = { 0xCAFEu, 0x20u, 0xE5u, 123456u, 0xDEADBEEFu };
    uint8_t wire[12];
    sc_net_pack_input(&in, wire);

    ScNetInputPacket out;
    assert(sc_net_unpack_input(wire, sizeof(wire), &out) == 1);
    assert(out.buttons == in.buttons);
    assert(out.stick_x == in.stick_x && out.stick_y == in.stick_y);
    assert(out.frame_seq == in.frame_seq && out.state_hash == in.state_hash);
    assert(sc_net_unpack_input(wire, 11u, &out) == 0);
}

static void test_udp_loopback_5400_frames_with_loss_and_latency(void) {
    ScUdpLoopback udp_a, udp_b;
    assert(sc_udp_loopback_open(&udp_a, 0u) == 1);
    assert(sc_udp_loopback_open(&udp_b, 0u) == 1);
    sc_udp_loopback_set_peer(&udp_a, udp_b.local_port);
    sc_udp_loopback_set_peer(&udp_b, udp_a.local_port);

    ImpairedUdpLink link_a, link_b;
    memset(&link_a, 0, sizeof(link_a));
    memset(&link_b, 0, sizeof(link_b));
    link_a.raw_udp = sc_udp_as_transport(&udp_a);
    link_b.raw_udp = sc_udp_as_transport(&udp_b);
    link_a.rng = 0x13579BDFu;
    link_b.rng = 0x2468ACE1u;
    link_a.drop_pct = 12u;         // 12% packet loss
    link_b.drop_pct = 12u;
    link_a.max_delay_ticks = 3u;   // 1..3 ticks jittered latency
    link_b.max_delay_ticks = 3u;

    ScNetTransport ta = { impaired_send, impaired_recv, &link_a };
    ScNetTransport tb = { impaired_send, impaired_recv, &link_b };

    ScLockstepPeer peer_a, peer_b;
    sc_lockstep_init(&peer_a, 1, 3u, ta);
    sc_lockstep_init(&peer_b, 0, 3u, tb);

    uint32_t sim_hash_a = 0x5A5A5A5Au;
    uint32_t sim_hash_b = 0x5A5A5A5Au;
    uint32_t input_rng_a = 0xA1B2C3D4u;
    uint32_t input_rng_b = 0x99887766u;

    uint32_t ticks = 0u;
    const uint32_t max_ticks = SOAK_FRAMES * 12u;

    while ((peer_a.next_exec_frame < SOAK_FRAMES || peer_b.next_exec_frame < SOAK_FRAMES) &&
           ticks < max_ticks) {
        // Submit next scheduled frame whenever ring has room.
        if (peer_a.next_submit_frame < SOAK_FRAMES + peer_a.frame_delay &&
            peer_a.next_submit_frame < peer_a.next_exec_frame + peer_a.frame_delay + 1u) {
            uint32_t r = xorshift32(&input_rng_a);
            sc_lockstep_submit_local(&peer_a, (uint16_t)(r & 0xFFFFu),
                                     (uint8_t)((r >> 16u) & 0xFFu),
                                     (uint8_t)((r >> 24u) & 0xFFu), sim_hash_a);
        } else {
            sc_lockstep_retransmit_pending(&peer_a);
        }

        if (peer_b.next_submit_frame < SOAK_FRAMES + peer_b.frame_delay &&
            peer_b.next_submit_frame < peer_b.next_exec_frame + peer_b.frame_delay + 1u) {
            uint32_t r = xorshift32(&input_rng_b);
            sc_lockstep_submit_local(&peer_b, (uint16_t)(r & 0xFFFFu),
                                     (uint8_t)((r >> 16u) & 0xFFu),
                                     (uint8_t)((r >> 24u) & 0xFFu), sim_hash_b);
        } else {
            sc_lockstep_retransmit_pending(&peer_b);
        }

        impaired_flush_due(&link_a);
        impaired_flush_due(&link_b);

        sc_lockstep_poll_remote(&peer_a);
        sc_lockstep_poll_remote(&peer_b);

        ScNetInputPacket loc, rem;
        if (peer_a.next_exec_frame < SOAK_FRAMES && sc_lockstep_try_consume(&peer_a, &loc, &rem)) {
            uint32_t executed = loc.frame_seq;
            sim_hash_a = step_sim_state(sim_hash_a, executed, &loc, &rem);
            sc_lockstep_record_hash(&peer_a, executed, sim_hash_a);
        }
        if (peer_b.next_exec_frame < SOAK_FRAMES && sc_lockstep_try_consume(&peer_b, &loc, &rem)) {
            uint32_t executed = loc.frame_seq;
            // Peer B orders (P0=host/remote, P1=client/local) identically to Peer A!
            sim_hash_b = step_sim_state(sim_hash_b, executed, &rem, &loc);
            sc_lockstep_record_hash(&peer_b, executed, sim_hash_b);
        }
        ticks++;
    }

    assert(peer_a.next_exec_frame == SOAK_FRAMES);
    assert(peer_b.next_exec_frame == SOAK_FRAMES);
    assert(peer_a.desync_detected == 0u);
    assert(peer_b.desync_detected == 0u);
    assert(sim_hash_a == sim_hash_b);
    assert(link_a.dropped_count > 100u && link_b.dropped_count > 100u);

    sc_udp_loopback_close(&udp_a);
    sc_udp_loopback_close(&udp_b);
}

static void test_desync_detection(void) {
    ScUdpLoopback udp_a, udp_b;
    assert(sc_udp_loopback_open(&udp_a, 0u) == 1);
    assert(sc_udp_loopback_open(&udp_b, 0u) == 1);
    sc_udp_loopback_set_peer(&udp_a, udp_b.local_port);
    sc_udp_loopback_set_peer(&udp_b, udp_a.local_port);

    ScLockstepPeer peer_a, peer_b;
    sc_lockstep_init(&peer_a, 1, 2u, sc_udp_as_transport(&udp_a));
    sc_lockstep_init(&peer_b, 0, 2u, sc_udp_as_transport(&udp_b));

    uint32_t hash_a = 1u;
    uint32_t hash_b = 1u;
    for (uint32_t step = 0u; step < 30u; ++step) {
        sc_lockstep_submit_local(&peer_a, 0x0010u, 0x7Fu, 0x7Fu, hash_a);
        sc_lockstep_submit_local(&peer_b, 0x0020u, 0x7Fu, 0x7Fu, hash_b);
        sc_lockstep_poll_remote(&peer_a);
        sc_lockstep_poll_remote(&peer_b);

        ScNetInputPacket la, ra, lb, rb;
        if (sc_lockstep_try_consume(&peer_a, &la, &ra)) {
            hash_a = step_sim_state(hash_a, la.frame_seq, &la, &ra);
            sc_lockstep_record_hash(&peer_a, la.frame_seq, hash_a);
        }
        if (sc_lockstep_try_consume(&peer_b, &lb, &rb)) {
            hash_b = step_sim_state(hash_b, lb.frame_seq, &rb, &lb);
            if (lb.frame_seq == 10u) {
                hash_b ^= 0x00FF0000u; // Inject intentional desync on frame 10!
            }
            sc_lockstep_record_hash(&peer_b, lb.frame_seq, hash_b);
        }
    }

    assert(peer_a.desync_detected == 1u);
    assert(peer_b.desync_detected == 1u);

    sc_udp_loopback_close(&udp_a);
    sc_udp_loopback_close(&udp_b);
}

static void test_lobby_packets_and_state_hash(void) {
    ScNetHandshake hs_in = {
        .magic = SC_NET_HANDSHAKE_MAGIC,
        .rng_seed = 0xDEADBEEFu,
        .stage_id = 4u,
        .chara = { 1u, 29u },
        .costume = { 2u, 1u },
        .bgm_id = 14u,
        .frame_delay = 3u,
        .protocol_ver = SC_NET_PROTOCOL_VER,
    };
    uint8_t wire_hs[20];
    sc_net_pack_handshake(&hs_in, wire_hs);
    ScNetHandshake hs_out;
    memset(&hs_out, 0, sizeof(hs_out));
    assert(sc_net_unpack_handshake(wire_hs, sizeof(wire_hs), &hs_out) == 1);
    assert(hs_out.magic == hs_in.magic);
    assert(hs_out.rng_seed == hs_in.rng_seed);
    assert(hs_out.stage_id == hs_in.stage_id);
    assert(hs_out.chara[0] == 1u && hs_out.chara[1] == 29u);
    assert(hs_out.costume[0] == 2u && hs_out.costume[1] == 1u && hs_out.bgm_id == 14u);
    assert(hs_out.frame_delay == 3u && hs_out.protocol_ver == SC_NET_PROTOCOL_VER);
    wire_hs[18] = 1u; /* old protocol_ver rejected */
    assert(sc_net_unpack_handshake(wire_hs, sizeof(wire_hs), &hs_out) == 0);
    wire_hs[18] = SC_NET_PROTOCOL_VER;
    wire_hs[0] ^= 0xFFu;
    assert(sc_net_unpack_handshake(wire_hs, sizeof(wire_hs), &hs_out) == 0);

    ScNetClientReady rd_in = {
        .magic = SC_NET_READY_MAGIC,
        .chara_p2 = 91u,
        .costume_p2 = 3u,
        .ready = 1u,
        .protocol_ver = SC_NET_PROTOCOL_VER,
    };
    uint8_t wire_rd[16];
    sc_net_pack_ready(&rd_in, wire_rd);
    ScNetClientReady rd_out;
    memset(&rd_out, 0, sizeof(rd_out));
    assert(sc_net_unpack_ready(wire_rd, sizeof(wire_rd), &rd_out) == 1);
    assert(rd_out.chara_p2 == 91u && rd_out.costume_p2 == 3u && rd_out.ready == 1u);
    wire_rd[8] = 1u; /* old protocol_ver rejected */
    assert(sc_net_unpack_ready(wire_rd, sizeof(wire_rd), &rd_out) == 0);

    uint32_t h1 = sc_net_hash_state(100u, 40000, 38500, 50000, 42000, 120, -340, -120, 340);
    uint32_t h2 = sc_net_hash_state(100u, 40000, 38500, 50000, 42000, 120, -340, -120, 340);
    uint32_t h3 = sc_net_hash_state(100u, 40000, 38499, 50000, 42000, 120, -340, -120, 340);
    assert(h1 != 0u && h1 == h2 && h1 != h3);
}

static void test_asymmetric_load_start_and_stale_lobby_pkts(void) {
    /* Simulates fast New 3DS entering Battle_Loop() while Old 3DS is still in Load_RunBlocking(),
     * plus leftover 20-byte ScNetHandshake / 16-byte ScNetClientReady lobby packets in the RX queue. */
    ScUdpLoopback udp_a, udp_b;
    assert(sc_udp_loopback_open(&udp_a, 0u) == 1);
    assert(sc_udp_loopback_open(&udp_b, 0u) == 1);
    sc_udp_loopback_set_peer(&udp_a, udp_b.local_port);
    sc_udp_loopback_set_peer(&udp_b, udp_a.local_port);

    ScNetTransport ta = sc_udp_as_transport(&udp_a);
    ScNetTransport tb = sc_udp_as_transport(&udp_b);

    /* Inject leftover lobby packets before lockstep starts. */
    ScNetHandshake hs = {
        .magic = SC_NET_HANDSHAKE_MAGIC, .rng_seed = 0x12345678u, .stage_id = 0u,
        .chara = { 0u, 1u }, .costume = { 0u, 1u }, .bgm_id = 8u,
        .frame_delay = 3u, .protocol_ver = SC_NET_PROTOCOL_VER,
    };
    ScNetClientReady rd = {
        .magic = SC_NET_READY_MAGIC, .chara_p2 = 1u, .costume_p2 = 1u,
        .ready = 1u, .protocol_ver = SC_NET_PROTOCOL_VER,
    };
    uint8_t wire_hs[20], wire_rd[16];
    sc_net_pack_handshake(&hs, wire_hs);
    sc_net_pack_ready(&rd, wire_rd);
    for (int i = 0; i < 4; ++i) {
        assert(ta.send_fn(ta.ctx, wire_hs, sizeof(wire_hs)) == 1);
        assert(tb.send_fn(tb.ctx, wire_rd, sizeof(wire_rd)) == 1);
    }

    ScLockstepPeer peer_a, peer_b;
    sc_lockstep_init(&peer_a, 1, 3u, ta);
    sc_lockstep_init(&peer_b, 0, 3u, tb);

    /* Peer A (fast N3DS) submits frame 0 and waits/retransmits for 10 ticks before Peer B finishes loading. */
    uint32_t hash_a = 1u, hash_b = 1u;
    sc_lockstep_submit_local(&peer_a, 0x0001u, SC_NET_STICK_CENTER, SC_NET_STICK_CENTER, hash_a);
    for (int wait_tick = 0; wait_tick < 10; ++wait_tick) {
        sc_lockstep_poll_remote(&peer_a);
        sc_lockstep_retransmit_pending(&peer_a);
    }

    /* Peer B (slower O3DS) joins and both run 120 frames with 0 desyncs. */
    for (uint32_t step = 0u; step < 240u && (peer_a.next_exec_frame < 120u || peer_b.next_exec_frame < 120u); ++step) {
        if (peer_a.next_submit_frame < 120u + peer_a.frame_delay &&
            peer_a.next_submit_frame < peer_a.next_exec_frame + peer_a.frame_delay + 1u) {
            sc_lockstep_submit_local(&peer_a, (uint16_t)(step & 0xFFu), 0x80u, 0x7Fu, hash_a);
        } else {
            sc_lockstep_retransmit_pending(&peer_a);
        }
        if (peer_b.next_submit_frame < 120u + peer_b.frame_delay &&
            peer_b.next_submit_frame < peer_b.next_exec_frame + peer_b.frame_delay + 1u) {
            sc_lockstep_submit_local(&peer_b, (uint16_t)((step * 3u) & 0xFFu), 0x7Fu, 0x80u, hash_b);
        } else {
            sc_lockstep_retransmit_pending(&peer_b);
        }
        sc_lockstep_poll_remote(&peer_a);
        sc_lockstep_poll_remote(&peer_b);
        ScNetInputPacket loc, rem;
        if (peer_a.next_exec_frame < 120u && sc_lockstep_try_consume(&peer_a, &loc, &rem)) {
            hash_a = step_sim_state(hash_a, loc.frame_seq, &loc, &rem);
            sc_lockstep_record_hash(&peer_a, loc.frame_seq, hash_a);
        }
        if (peer_b.next_exec_frame < 120u && sc_lockstep_try_consume(&peer_b, &loc, &rem)) {
            hash_b = step_sim_state(hash_b, loc.frame_seq, &rem, &loc);
            sc_lockstep_record_hash(&peer_b, loc.frame_seq, hash_b);
        }
    }

    assert(peer_a.next_exec_frame == 120u);
    assert(peer_b.next_exec_frame == 120u);
    assert(peer_a.desync_detected == 0u);
    assert(peer_b.desync_detected == 0u);
    assert(hash_a == hash_b);

    sc_udp_loopback_close(&udp_a);
    sc_udp_loopback_close(&udp_b);
}

int main(void) {
    test_packet_wire_roundtrip();
    test_lobby_packets_and_state_hash();
    test_asymmetric_load_start_and_stale_lobby_pkts();
    test_udp_loopback_5400_frames_with_loss_and_latency();
    test_desync_detection();
    printf("test_uds_loopback: PASS (5400 frames, 12%% loss + jitter, 0 desyncs)\n");
    return 0;
}
