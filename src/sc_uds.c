#define _POSIX_C_SOURCE 200809L

#include "sc_uds.h"

#include <string.h>

#ifdef __3DS__
#include <3ds.h>
#include <stdlib.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

// ---- Wire serialization (12-byte little-endian ScNetInputPacket) ----

void sc_net_pack_input(const ScNetInputPacket *pkt, uint8_t out_buf[12]) {
    if (pkt == NULL || out_buf == NULL) {
        return;
    }
    out_buf[0] = (uint8_t)(pkt->buttons & 0xFFu);
    out_buf[1] = (uint8_t)((pkt->buttons >> 8u) & 0xFFu);
    out_buf[2] = pkt->stick_x;
    out_buf[3] = pkt->stick_y;
    out_buf[4] = (uint8_t)(pkt->frame_seq & 0xFFu);
    out_buf[5] = (uint8_t)((pkt->frame_seq >> 8u) & 0xFFu);
    out_buf[6] = (uint8_t)((pkt->frame_seq >> 16u) & 0xFFu);
    out_buf[7] = (uint8_t)((pkt->frame_seq >> 24u) & 0xFFu);
    out_buf[8] = (uint8_t)(pkt->state_hash & 0xFFu);
    out_buf[9] = (uint8_t)((pkt->state_hash >> 8u) & 0xFFu);
    out_buf[10] = (uint8_t)((pkt->state_hash >> 16u) & 0xFFu);
    out_buf[11] = (uint8_t)((pkt->state_hash >> 24u) & 0xFFu);
}

int sc_net_unpack_input(const uint8_t *buf, size_t len, ScNetInputPacket *out_pkt) {
    if (buf == NULL || out_pkt == NULL || len != 12u) {
        return 0;
    }
    out_pkt->buttons = (uint16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8u));
    out_pkt->stick_x = buf[2];
    out_pkt->stick_y = buf[3];
    out_pkt->frame_seq = (uint32_t)buf[4] |
                         ((uint32_t)buf[5] << 8u) |
                         ((uint32_t)buf[6] << 16u) |
                         ((uint32_t)buf[7] << 24u);
    out_pkt->state_hash = (uint32_t)buf[8] |
                          ((uint32_t)buf[9] << 8u) |
                          ((uint32_t)buf[10] << 16u) |
                          ((uint32_t)buf[11] << 24u);
    return 1;
}

void sc_net_pack_handshake(const ScNetHandshake *hs, uint8_t out_buf[20]) {
    if (hs == NULL || out_buf == NULL) {
        return;
    }
    out_buf[0]  = (uint8_t)(hs->magic & 0xFFu);
    out_buf[1]  = (uint8_t)((hs->magic >> 8u) & 0xFFu);
    out_buf[2]  = (uint8_t)((hs->magic >> 16u) & 0xFFu);
    out_buf[3]  = (uint8_t)((hs->magic >> 24u) & 0xFFu);
    out_buf[4]  = (uint8_t)(hs->rng_seed & 0xFFu);
    out_buf[5]  = (uint8_t)((hs->rng_seed >> 8u) & 0xFFu);
    out_buf[6]  = (uint8_t)((hs->rng_seed >> 16u) & 0xFFu);
    out_buf[7]  = (uint8_t)((hs->rng_seed >> 24u) & 0xFFu);
    out_buf[8]  = (uint8_t)(hs->stage_id & 0xFFu);
    out_buf[9]  = (uint8_t)((hs->stage_id >> 8u) & 0xFFu);
    out_buf[10] = (uint8_t)(hs->chara[0] & 0xFFu);
    out_buf[11] = (uint8_t)((hs->chara[0] >> 8u) & 0xFFu);
    out_buf[12] = (uint8_t)(hs->chara[1] & 0xFFu);
    out_buf[13] = (uint8_t)((hs->chara[1] >> 8u) & 0xFFu);
    out_buf[14] = hs->costume[0];
    out_buf[15] = hs->costume[1];
    out_buf[16] = hs->bgm_id;
    out_buf[17] = hs->frame_delay;
    out_buf[18] = hs->protocol_ver;
    out_buf[19] = 0u;
}

int sc_net_unpack_handshake(const uint8_t *buf, size_t len, ScNetHandshake *out_hs) {
    if (buf == NULL || out_hs == NULL || len != 20u) {
        return 0;
    }
    uint32_t magic = (uint32_t)buf[0] | ((uint32_t)buf[1] << 8u) |
                     ((uint32_t)buf[2] << 16u) | ((uint32_t)buf[3] << 24u);
    if (magic != SC_NET_HANDSHAKE_MAGIC || buf[18] != SC_NET_PROTOCOL_VER) {
        return 0;
    }
    out_hs->magic = magic;
    out_hs->rng_seed = (uint32_t)buf[4] | ((uint32_t)buf[5] << 8u) |
                       ((uint32_t)buf[6] << 16u) | ((uint32_t)buf[7] << 24u);
    out_hs->stage_id = (uint16_t)((uint16_t)buf[8] | ((uint16_t)buf[9] << 8u));
    out_hs->chara[0] = (uint16_t)((uint16_t)buf[10] | ((uint16_t)buf[11] << 8u));
    out_hs->chara[1] = (uint16_t)((uint16_t)buf[12] | ((uint16_t)buf[13] << 8u));
    out_hs->costume[0] = buf[14];
    out_hs->costume[1] = buf[15];
    out_hs->bgm_id = buf[16];
    out_hs->frame_delay = buf[17];
    out_hs->protocol_ver = buf[18];
    out_hs->_pad = 0u;
    return 1;
}

void sc_net_pack_ready(const ScNetClientReady *rd, uint8_t out_buf[16]) {
    if (rd == NULL || out_buf == NULL) {
        return;
    }
    memset(out_buf, 0, 16u);
    out_buf[0] = (uint8_t)(rd->magic & 0xFFu);
    out_buf[1] = (uint8_t)((rd->magic >> 8u) & 0xFFu);
    out_buf[2] = (uint8_t)((rd->magic >> 16u) & 0xFFu);
    out_buf[3] = (uint8_t)((rd->magic >> 24u) & 0xFFu);
    out_buf[4] = (uint8_t)(rd->chara_p2 & 0xFFu);
    out_buf[5] = (uint8_t)((rd->chara_p2 >> 8u) & 0xFFu);
    out_buf[6] = rd->costume_p2;
    out_buf[7] = rd->ready;
    out_buf[8] = rd->protocol_ver;
}

int sc_net_unpack_ready(const uint8_t *buf, size_t len, ScNetClientReady *out_rd) {
    if (buf == NULL || out_rd == NULL || len != 16u) {
        return 0;
    }
    uint32_t magic = (uint32_t)buf[0] | ((uint32_t)buf[1] << 8u) |
                     ((uint32_t)buf[2] << 16u) | ((uint32_t)buf[3] << 24u);
    if (magic != SC_NET_READY_MAGIC || buf[8] != SC_NET_PROTOCOL_VER) {
        return 0;
    }
    memset(out_rd, 0, sizeof(*out_rd));
    out_rd->magic = magic;
    out_rd->chara_p2 = (uint16_t)((uint16_t)buf[4] | ((uint16_t)buf[5] << 8u));
    out_rd->costume_p2 = buf[6];
    out_rd->ready = buf[7];
    out_rd->protocol_ver = buf[8];
    return 1;
}

static uint32_t fnv1a_u32(uint32_t h, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        h ^= (v & 0xFFu);
        h *= 16777619u;
        v >>= 8u;
    }
    return h;
}

uint32_t sc_net_hash_state(uint32_t frame, int32_t hp0, int32_t hp1, int32_t ki0, int32_t ki1,
                           int32_t x0, int32_t z0, int32_t x1, int32_t z1) {
    uint32_t h = 2166136261u;
    h = fnv1a_u32(h, frame);
    h = fnv1a_u32(h, (uint32_t)hp0);
    h = fnv1a_u32(h, (uint32_t)hp1);
    h = fnv1a_u32(h, (uint32_t)ki0);
    h = fnv1a_u32(h, (uint32_t)ki1);
    h = fnv1a_u32(h, (uint32_t)x0);
    h = fnv1a_u32(h, (uint32_t)z0);
    h = fnv1a_u32(h, (uint32_t)x1);
    h = fnv1a_u32(h, (uint32_t)z1);
    return (h == 0u) ? 1u : h;
}

// ---- Lockstep state machine (8-entry ring, 2..4 frame delay) ----

static void verify_remote_hash(ScLockstepPeer *peer, uint32_t frame_seq, uint32_t remote_hash) {
    // Packet `frame_seq` carries the checksum of `checked_frame = frame_seq - delay - 1`.
    if (frame_seq <= peer->frame_delay || remote_hash == 0u) {
        return;
    }
    uint32_t checked_frame = frame_seq - peer->frame_delay - 1u;
    uint32_t idx = checked_frame & SC_NET_RING_MASK;
    if (peer->hash_history_valid[idx] && peer->hash_history_frame[idx] == checked_frame) {
        if (peer->hash_history_val[idx] != remote_hash && !peer->desync_detected) {
            peer->desync_detected = 1u;
            peer->desync_frame = checked_frame;
            peer->desync_local_hash = peer->hash_history_val[idx];
            peer->desync_remote_hash = remote_hash;
        }
    }
}

void sc_lockstep_init(ScLockstepPeer *peer, int is_host, uint32_t frame_delay, ScNetTransport transport) {
    if (peer == NULL) {
        return;
    }
    memset(peer, 0, sizeof(*peer));
    if (frame_delay < SC_NET_DELAY_MIN) frame_delay = SC_NET_DELAY_MIN;
    if (frame_delay > SC_NET_DELAY_MAX) frame_delay = SC_NET_DELAY_MAX;

    peer->is_host = is_host ? 1u : 0u;
    peer->frame_delay = frame_delay;
    peer->next_exec_frame = 0u;
    peer->next_submit_frame = frame_delay;
    peer->transport = transport;

    // Prefill lead-in delay frames [0 .. frame_delay-1] with identical neutral inputs on both peers.
    for (uint32_t f = 0u; f < frame_delay; ++f) {
        ScNetInputPacket neutral;
        neutral.buttons = 0u;
        neutral.stick_x = SC_NET_STICK_CENTER;
        neutral.stick_y = SC_NET_STICK_CENTER;
        neutral.frame_seq = f;
        neutral.state_hash = 0u;

        uint32_t idx = f & SC_NET_RING_MASK;
        peer->local_ring[idx].pkt = neutral;
        peer->local_ring[idx].valid = 1u;
        peer->remote_ring[idx].pkt = neutral;
        peer->remote_ring[idx].valid = 1u;
    }
}

static int send_packet(ScLockstepPeer *peer, const ScNetInputPacket *pkt) {
    if (peer->transport.send_fn == NULL) {
        return 0;
    }
    uint8_t wire[12];
    sc_net_pack_input(pkt, wire);
    int ok = peer->transport.send_fn(peer->transport.ctx, wire, sizeof(wire));
    if (ok) {
        peer->packets_sent++;
    }
    return ok;
}

int sc_lockstep_submit_local(ScLockstepPeer *peer, uint16_t buttons,
                             uint8_t stick_x, uint8_t stick_y, uint32_t last_state_hash) {
    if (peer == NULL) {
        return 0;
    }
    // Keep ring bounded within SC_NET_RING_SIZE entries ahead of next_exec_frame.
    if (peer->next_submit_frame >= peer->next_exec_frame + SC_NET_RING_SIZE) {
        return 0;
    }

    ScNetInputPacket pkt;
    pkt.buttons = buttons;
    pkt.stick_x = stick_x;
    pkt.stick_y = stick_y;
    pkt.frame_seq = peer->next_submit_frame;
    pkt.state_hash = 0u;
    (void)last_state_hash;
    if (pkt.frame_seq > peer->frame_delay) {
        uint32_t hframe = pkt.frame_seq - peer->frame_delay - 1u;
        uint32_t hidx = hframe & SC_NET_RING_MASK;
        if (peer->hash_history_valid[hidx] && peer->hash_history_frame[hidx] == hframe) {
            pkt.state_hash = peer->hash_history_val[hidx];
        }
    }

    uint32_t idx = pkt.frame_seq & SC_NET_RING_MASK;
    peer->local_ring[idx].pkt = pkt;
    peer->local_ring[idx].valid = 1u;
    peer->last_local_hash = pkt.state_hash;
    peer->next_submit_frame++;

    return send_packet(peer, &pkt);
}

int sc_lockstep_retransmit_pending(ScLockstepPeer *peer) {
    if (peer == NULL || peer->transport.send_fn == NULL) {
        return 0;
    }
    int count = 0;
    uint32_t end = peer->next_submit_frame;
    // Include up to 2 * frame_delay + 2 frames back so a peer stalled by packet loss
    // always receives frames we already executed locally.
    uint32_t window = peer->frame_delay * 2u + 2u;
    if (window > SC_NET_RING_SIZE) {
        window = SC_NET_RING_SIZE;
    }
    uint32_t start = (end > window) ? (end - window) : 0u;
    for (uint32_t f = start; f < end; ++f) {
        uint32_t idx = f & SC_NET_RING_MASK;
        if (peer->local_ring[idx].valid && peer->local_ring[idx].pkt.frame_seq == f) {
            if (send_packet(peer, &peer->local_ring[idx].pkt)) {
                peer->packets_retransmitted++;
                count++;
            }
        }
    }
    return count;
}

int sc_lockstep_poll_remote(ScLockstepPeer *peer) {
    if (peer == NULL || peer->transport.recv_fn == NULL) {
        return 0;
    }
    int received = 0;
    for (int iter = 0; iter < 32; ++iter) {
        uint8_t wire[32];
        size_t actual = 0u;
        int got = peer->transport.recv_fn(peer->transport.ctx, wire, sizeof(wire), &actual);
        if (got <= 0) {
            break;
        }
        ScNetInputPacket pkt;
        if (!sc_net_unpack_input(wire, actual, &pkt)) {
            continue;
        }
        peer->packets_received++;
        received++;

        verify_remote_hash(peer, pkt.frame_seq, pkt.state_hash);

        // Ignore stale frames already executed or frames beyond our 8-entry ring window.
        if (pkt.frame_seq < peer->next_exec_frame ||
            pkt.frame_seq >= peer->next_exec_frame + SC_NET_RING_SIZE) {
            continue;
        }

        uint32_t idx = pkt.frame_seq & SC_NET_RING_MASK;
        if (!peer->remote_ring[idx].valid || peer->remote_ring[idx].pkt.frame_seq != pkt.frame_seq) {
            peer->remote_ring[idx].pkt = pkt;
            peer->remote_ring[idx].valid = 1u;
        }
    }
    return received;
}

int sc_lockstep_try_consume(ScLockstepPeer *peer,
                            ScNetInputPacket *out_local,
                            ScNetInputPacket *out_remote) {
    if (peer == NULL || out_local == NULL || out_remote == NULL) {
        return 0;
    }
    uint32_t f = peer->next_exec_frame;
    uint32_t idx = f & SC_NET_RING_MASK;
    if (!peer->local_ring[idx].valid || peer->local_ring[idx].pkt.frame_seq != f) {
        return 0;
    }
    if (!peer->remote_ring[idx].valid || peer->remote_ring[idx].pkt.frame_seq != f) {
        return 0;
    }

    *out_local = peer->local_ring[idx].pkt;
    *out_remote = peer->remote_ring[idx].pkt;
    peer->next_exec_frame++;
    return 1;
}

void sc_lockstep_record_hash(ScLockstepPeer *peer, uint32_t executed_frame, uint32_t state_hash) {
    if (peer == NULL) {
        return;
    }
    uint32_t idx = executed_frame & SC_NET_RING_MASK;
    peer->hash_history_frame[idx] = executed_frame;
    peer->hash_history_val[idx] = state_hash;
    peer->hash_history_valid[idx] = 1u;

    // Also check if the corresponding remote packet carrying this frame's hash already arrived.
    uint32_t check_pkt_frame = executed_frame + peer->frame_delay + 1u;
    uint32_t ridx = check_pkt_frame & SC_NET_RING_MASK;
    if (peer->remote_ring[ridx].valid &&
        peer->remote_ring[ridx].pkt.frame_seq == check_pkt_frame &&
        peer->remote_ring[ridx].pkt.state_hash != 0u) {
        if (peer->remote_ring[ridx].pkt.state_hash != state_hash && !peer->desync_detected) {
            peer->desync_detected = 1u;
            peer->desync_frame = executed_frame;
            peer->desync_local_hash = state_hash;
            peer->desync_remote_hash = peer->remote_ring[ridx].pkt.state_hash;
        }
    }
}

// ---- Platform transport backends ----

#ifdef __3DS__

#define SC_UDS_SHAREDMEM_SIZE 0x3000u
#define SC_UDS_RECV_BUF_SIZE  UDS_DEFAULT_RECVBUFSIZE

static int uds_send_cb(void *vctx, const void *buf, size_t len) {
    ScUdsContext *ctx = (ScUdsContext *)vctx;
    if (ctx == NULL || !ctx->connected) {
        return 0;
    }
    u16 dst = UDS_HOST_NETWORKNODEID;
    if (ctx->is_host) {
        dst = (ctx->peer_node_id > UDS_HOST_NETWORKNODEID &&
               ctx->peer_node_id != UDS_BROADCAST_NETWORKNODEID)
                  ? ctx->peer_node_id
                  : UDS_BROADCAST_NETWORKNODEID;
    }
    Result rc = udsSendTo(dst, SC_NET_DATA_CHANNEL, UDS_SENDFLAG_Default, buf, len);
    return R_SUCCEEDED(rc) ? 1 : 0;
}

static int uds_recv_cb(void *vctx, void *buf, size_t max_len, size_t *out_len) {
    ScUdsContext *ctx = (ScUdsContext *)vctx;
    if (ctx == NULL || !ctx->connected || out_len == NULL) {
        return 0;
    }
    for (;;) {
        size_t actual = 0u;
        u16 src_node = 0u;
        Result rc = udsPullPacket(&ctx->bind_ctx, buf, max_len, &actual, &src_node);
        if (R_FAILED(rc) || actual == 0u) {
            return 0;
        }
        /* Ignore self-echoed broadcast packets from this console. */
        if (ctx->local_node_id != 0u && src_node == ctx->local_node_id) {
            continue;
        }
        ctx->peer_node_id = src_node;
        *out_len = actual;
        return 1;
    }
}

int sc_uds_scan_rooms(ScUdsRoomInfo *out_rooms, uint32_t max_rooms, uint32_t *out_count) {
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (out_rooms == NULL || max_rooms == 0u) {
        return 0;
    }
    if (R_FAILED(udsInit(SC_UDS_SHAREDMEM_SIZE, NULL))) {
        return 0;
    }
    const size_t scan_buf_sz = 0x4000u;
    void *scan_buf = malloc(scan_buf_sz);
    if (scan_buf == NULL) {
        udsExit();
        return 0;
    }
    udsNetworkScanInfo *networks = NULL;
    size_t total = 0u;
    Result rc = udsScanBeacons(scan_buf, scan_buf_sz, &networks, &total,
                               SC_NET_WLANCOMM_ID, 0u, NULL, false);
    uint32_t count = 0u;
    if (R_SUCCEEDED(rc) && networks != NULL) {
        for (size_t i = 0u; i < total && count < max_rooms; ++i) {
            memset(&out_rooms[count], 0, sizeof(out_rooms[count]));
            out_rooms[count].network = networks[i].network;
            out_rooms[count].cur_players = networks[i].network.total_nodes;
            out_rooms[count].max_players = networks[i].network.max_nodes;
            /* Convert UTF-16LE host username to printable ASCII. */
            char name_buf[24];
            size_t ni = 0u;
            for (size_t c = 0u; c < 10u && ni + 1u < sizeof(name_buf); ++c) {
                uint16_t ch = networks[i].nodes[0].username[c];
                if (ch == 0u) {
                    break;
                }
                name_buf[ni++] = (ch >= 32u && ch < 127u) ? (char)ch : '?';
            }
            name_buf[ni] = '\0';
            if (ni == 0u) {
                memcpy(name_buf, "3DS HOST", 9u);
            }
            memcpy(out_rooms[count].host_name, name_buf, sizeof(out_rooms[count].host_name));
            count++;
        }
    }
    free(networks);
    free(scan_buf);
    udsExit();
    if (out_count != NULL) {
        *out_count = count;
    }
    return 1;
}

int sc_uds_connect_room(ScUdsContext *ctx, const udsNetworkStruct *network,
                        const char *username, const char *passphrase) {
    if (ctx == NULL || network == NULL || passphrase == NULL) {
        return 0;
    }
    memset(ctx, 0, sizeof(*ctx));
    if (R_FAILED(udsInit(SC_UDS_SHAREDMEM_SIZE, username))) {
        return 0;
    }
    ctx->initialized = 1u;
    ctx->is_host = 0u;
    ctx->network = *network;
    Result rc = udsConnectNetwork(&ctx->network, passphrase, strlen(passphrase) + 1u,
                                  &ctx->bind_ctx, UDS_BROADCAST_NETWORKNODEID,
                                  UDSCONTYPE_Client, SC_NET_DATA_CHANNEL, SC_UDS_RECV_BUF_SIZE);
    if (R_FAILED(rc)) {
        sc_uds_fini(ctx);
        return 0;
    }
    udsConnectionStatus st;
    memset(&st, 0, sizeof(st));
    ctx->local_node_id = R_SUCCEEDED(udsGetConnectionStatus(&st)) ? st.cur_NetworkNodeID : 0u;
    ctx->connected = 1u;
    return 1;
}

int sc_uds_host_peer_count(ScUdsContext *ctx) {
    if (ctx == NULL || !ctx->connected) {
        return 0;
    }
    udsConnectionStatus st;
    memset(&st, 0, sizeof(st));
    if (R_FAILED(udsGetConnectionStatus(&st))) {
        return 1;
    }
    return (int)st.total_nodes;
}

int sc_uds_send_raw(ScUdsContext *ctx, const void *buf, size_t len) {
    return uds_send_cb(ctx, buf, len);
}

int sc_uds_recv_raw(ScUdsContext *ctx, void *buf, size_t max_len, size_t *out_len) {
    return uds_recv_cb(ctx, buf, max_len, out_len);
}

int sc_uds_init_host(ScUdsContext *ctx, const char *username, const char *passphrase) {
    if (ctx == NULL || passphrase == NULL) {
        return 0;
    }
    memset(ctx, 0, sizeof(*ctx));
    if (R_FAILED(udsInit(SC_UDS_SHAREDMEM_SIZE, username))) {
        return 0;
    }
    ctx->initialized = 1u;
    ctx->is_host = 1u;

    udsGenerateDefaultNetworkStruct(&ctx->network, SC_NET_WLANCOMM_ID, 0u, 2u);
    Result rc = udsCreateNetwork(&ctx->network, passphrase, strlen(passphrase) + 1u,
                                 &ctx->bind_ctx, SC_NET_DATA_CHANNEL, SC_UDS_RECV_BUF_SIZE);
    if (R_FAILED(rc)) {
        sc_uds_fini(ctx);
        return 0;
    }
    ctx->local_node_id = UDS_HOST_NETWORKNODEID;
    ctx->connected = 1u;
    return 1;
}

int sc_uds_init_client(ScUdsContext *ctx, const char *username, const char *passphrase) {
    if (ctx == NULL || passphrase == NULL) {
        return 0;
    }
    memset(ctx, 0, sizeof(*ctx));
    if (R_FAILED(udsInit(SC_UDS_SHAREDMEM_SIZE, username))) {
        return 0;
    }
    ctx->initialized = 1u;
    ctx->is_host = 0u;

    const size_t scan_buf_sz = 0x4000u;
    void *scan_buf = malloc(scan_buf_sz);
    if (scan_buf == NULL) {
        sc_uds_fini(ctx);
        return 0;
    }
    udsNetworkScanInfo *networks = NULL;
    size_t total = 0u;
    Result rc = udsScanBeacons(scan_buf, scan_buf_sz, &networks, &total,
                               SC_NET_WLANCOMM_ID, 0u, NULL, false);
    if (R_FAILED(rc) || total == 0u || networks == NULL) {
        free(networks);
        free(scan_buf);
        sc_uds_fini(ctx);
        return 0;
    }

    ctx->network = networks[0].network;
    free(networks);
    free(scan_buf);

    rc = udsConnectNetwork(&ctx->network, passphrase, strlen(passphrase) + 1u,
                           &ctx->bind_ctx, UDS_BROADCAST_NETWORKNODEID,
                           UDSCONTYPE_Client, SC_NET_DATA_CHANNEL, SC_UDS_RECV_BUF_SIZE);
    if (R_FAILED(rc)) {
        sc_uds_fini(ctx);
        return 0;
    }
    udsConnectionStatus st;
    memset(&st, 0, sizeof(st));
    ctx->local_node_id = R_SUCCEEDED(udsGetConnectionStatus(&st)) ? st.cur_NetworkNodeID : 0u;
    ctx->connected = 1u;
    return 1;
}

void sc_uds_fini(ScUdsContext *ctx) {
    if (ctx == NULL) {
        return;
    }
    if (ctx->connected) {
        udsUnbind(&ctx->bind_ctx);
        if (ctx->is_host) {
            udsDestroyNetwork();
        } else {
            udsDisconnectNetwork();
        }
        ctx->connected = 0u;
    }
    if (ctx->initialized) {
        udsExit();
        ctx->initialized = 0u;
    }
}

ScNetTransport sc_uds_as_transport(ScUdsContext *ctx) {
    ScNetTransport t = { uds_send_cb, uds_recv_cb, ctx };
    return t;
}

#else /* Host POSIX UDP loopback backend */

static int udp_send_cb(void *vctx, const void *buf, size_t len) {
    ScUdpLoopback *udp = (ScUdpLoopback *)vctx;
    if (udp == NULL || !udp->bound || udp->peer_port == 0u) {
        return 0;
    }
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(udp->peer_port);
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    ssize_t n = sendto(udp->sock_fd, buf, len, 0, (const struct sockaddr *)&dst, sizeof(dst));
    return n == (ssize_t)len ? 1 : 0;
}

static int udp_recv_cb(void *vctx, void *buf, size_t max_len, size_t *out_len) {
    ScUdpLoopback *udp = (ScUdpLoopback *)vctx;
    if (udp == NULL || !udp->bound || out_len == NULL) {
        return 0;
    }
    ssize_t n = recvfrom(udp->sock_fd, buf, max_len, 0, NULL, NULL);
    if (n <= 0) {
        return 0;
    }
    *out_len = (size_t)n;
    return 1;
}

int sc_udp_loopback_open(ScUdpLoopback *udp, uint16_t bind_port) {
    if (udp == NULL) {
        return 0;
    }
    memset(udp, 0, sizeof(*udp));
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return 0;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        close(fd);
        return 0;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(bind_port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (bind(fd, (const struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return 0;
    }

    socklen_t alen = sizeof(addr);
    if (getsockname(fd, (struct sockaddr *)&addr, &alen) < 0) {
        close(fd);
        return 0;
    }

    udp->sock_fd = fd;
    udp->local_port = ntohs(addr.sin_port);
    udp->bound = 1u;
    return 1;
}

void sc_udp_loopback_set_peer(ScUdpLoopback *udp, uint16_t peer_port) {
    if (udp != NULL) {
        udp->peer_port = peer_port;
    }
}

void sc_udp_loopback_close(ScUdpLoopback *udp) {
    if (udp == NULL) {
        return;
    }
    if (udp->bound) {
        close(udp->sock_fd);
    }
    memset(udp, 0, sizeof(*udp));
}

ScNetTransport sc_udp_as_transport(ScUdpLoopback *udp) {
    ScNetTransport t = { udp_send_cb, udp_recv_cb, udp };
    return t;
}

#endif /* __3DS__ */
