#ifndef SC_UDS_H
#define SC_UDS_H

#include <stddef.h>
#include <stdint.h>

/*
 * Local wireless multiplayer transport (3DS nwm:UDS) + deterministic 30 Hz
 * lockstep input layer (12 B/frame, 8-entry ring matching BT3 chr+0x8C0,
 * configurable 2-4 frame delay, per-frame state checksum desync detection).
 *
 * On Linux hosts (#ifndef __3DS__), provides a non-blocking POSIX UDP loopback
 * transport so 5,400-frame latency/loss soak tests run in CI under ASan+UBSan.
 */

#define SC_NET_WLANCOMM_ID      0x53433031u /* "SC01" SparkingComet UDS comm ID */
#define SC_NET_DATA_CHANNEL     1u
#define SC_NET_BT3_RING_SIZE    8u          /* BT3 native 8-entry input ring chr+0x8C0 */
#define SC_NET_RING_SIZE        16u         /* Power-of-2 transport window (> 2 * SC_NET_DELAY_MAX) */
#define SC_NET_RING_MASK        (SC_NET_RING_SIZE - 1u)
#define SC_NET_DELAY_MIN        2u
#define SC_NET_DELAY_MAX        4u
#define SC_NET_DEFAULT_DELAY    3u
#define SC_NET_STICK_CENTER     0x7Fu
#define SC_NET_HANDSHAKE_MAGIC  0x48534353u /* "SCSH" */
#define SC_NET_READY_MAGIC      0x52445353u /* "SSDR" */
#define SC_NET_PROTOCOL_VER     2u
#define SC_UDS_MAX_ROOMS        4u
#define SC_UDS_PASSPHRASE       "SC_BT3_LOCAL"

/* Fixed 12-byte wire packet per 30 Hz battle frame (natural 4-byte alignment, no packed). */
typedef struct ScNetInputPacket {
    uint16_t buttons;    /* Raw PS2 16-bit digital button mask */
    uint8_t stick_x;     /* 0..255, 0x7F center */
    uint8_t stick_y;     /* 0..255, 0x7F center */
    uint32_t frame_seq;  /* Monotonic 30 Hz frame counter */
    uint32_t state_hash; /* Per-frame deterministic combat state checksum */
} ScNetInputPacket;

_Static_assert(sizeof(ScNetInputPacket) == 12u, "ScNetInputPacket must be exactly 12 bytes");
_Static_assert(offsetof(ScNetInputPacket, frame_seq) == 4u, "frame_seq must be 4-byte aligned");
_Static_assert(offsetof(ScNetInputPacket, state_hash) == 8u, "state_hash must be 4-byte aligned");

/* Fixed 20-byte lobby handshake packet (seed + stage/fighter/costume/bgm + lockstep delay). */
typedef struct ScNetHandshake {
    uint32_t magic;
    uint32_t rng_seed;
    uint16_t stage_id;
    uint16_t chara[2];
    uint8_t costume[2];
    uint8_t bgm_id;
    uint8_t frame_delay; /* 2..4 */
    uint8_t protocol_ver;
    uint8_t _pad;
} ScNetHandshake;

_Static_assert(sizeof(ScNetHandshake) == 20u, "ScNetHandshake must be exactly 20 bytes");

/* Fixed 16-byte client-ready packet (size != 12B ScNetInputPacket so stale lobby pkts never collide). */
typedef struct ScNetClientReady {
    uint32_t magic;
    uint16_t chara_p2;
    uint8_t costume_p2;
    uint8_t ready; /* 0 = joined lobby, 1 = fighter picked & ready */
    uint8_t protocol_ver;
    uint8_t _pad[7];
} ScNetClientReady;

_Static_assert(sizeof(ScNetClientReady) == 16u, "ScNetClientReady must be exactly 16 bytes");

typedef struct ScNetSlot {
    ScNetInputPacket pkt;
    uint8_t valid;
    uint8_t _pad[3];
} ScNetSlot;

typedef struct ScNetTransport {
    int (*send_fn)(void *ctx, const void *buf, size_t len);
    int (*recv_fn)(void *ctx, void *buf, size_t max_len, size_t *out_len);
    void *ctx;
} ScNetTransport;

typedef struct ScLockstepPeer {
    uint32_t next_exec_frame;    /* Next frame waiting for both local + remote inputs */
    uint32_t next_submit_frame;  /* Next local frame to schedule (starts at frame_delay) */
    uint32_t frame_delay;        /* 2..4 frames */
    uint32_t last_local_hash;
    uint8_t is_host;
    uint8_t desync_detected;
    uint8_t _pad[2];
    uint32_t desync_frame;
    uint32_t desync_local_hash;
    uint32_t desync_remote_hash;
    uint32_t packets_sent;
    uint32_t packets_retransmitted;
    uint32_t packets_received;
    ScNetSlot local_ring[SC_NET_RING_SIZE];
    ScNetSlot remote_ring[SC_NET_RING_SIZE];
    uint32_t hash_history_frame[SC_NET_RING_SIZE];
    uint32_t hash_history_val[SC_NET_RING_SIZE];
    uint8_t hash_history_valid[SC_NET_RING_SIZE];
    ScNetTransport transport;
} ScLockstepPeer;

/* Initialize a lockstep peer with configurable delay (clamped to 2..4) and prefilled neutral lead-in frames. */
void sc_lockstep_init(ScLockstepPeer *peer, int is_host, uint32_t frame_delay, ScNetTransport transport);

/* Submit current local input (scheduled at next_submit_frame) and send over transport. */
int sc_lockstep_submit_local(ScLockstepPeer *peer, uint16_t buttons,
                             uint8_t stick_x, uint8_t stick_y, uint32_t last_state_hash);

/* Poll transport for incoming remote packets, updating remote ring & checking state_hash. */
int sc_lockstep_poll_remote(ScLockstepPeer *peer);

/* Retransmit recent unconsumed local frames so packet loss never stalls lockstep. */
int sc_lockstep_retransmit_pending(ScLockstepPeer *peer);

/*
 * Try to consume both local and remote inputs for `next_exec_frame`.
 * Returns 1 when both inputs are present (and advances next_exec_frame), 0 while waiting.
 */
int sc_lockstep_try_consume(ScLockstepPeer *peer,
                            ScNetInputPacket *out_local,
                            ScNetInputPacket *out_remote);

/* Record the deterministic post-step state checksum for `executed_frame` (verified against peer). */
void sc_lockstep_record_hash(ScLockstepPeer *peer, uint32_t executed_frame, uint32_t state_hash);

/* Little-endian wire serialization helpers (safe on any alignment). */
void sc_net_pack_input(const ScNetInputPacket *pkt, uint8_t out_buf[12]);
int sc_net_unpack_input(const uint8_t *buf, size_t len, ScNetInputPacket *out_pkt);
void sc_net_pack_handshake(const ScNetHandshake *hs, uint8_t out_buf[20]);
int sc_net_unpack_handshake(const uint8_t *buf, size_t len, ScNetHandshake *out_hs);
void sc_net_pack_ready(const ScNetClientReady *rd, uint8_t out_buf[16]);
int sc_net_unpack_ready(const uint8_t *buf, size_t len, ScNetClientReady *out_rd);
uint32_t sc_net_hash_state(uint32_t frame, int32_t hp0, int32_t hp1, int32_t ki0, int32_t ki1,
                           int32_t x0, int32_t z0, int32_t x1, int32_t z1);

#ifdef __3DS__
#include <3ds.h>

typedef struct ScUdsRoomInfo {
    udsNetworkStruct network;
    char host_name[24];
    uint8_t cur_players;
    uint8_t max_players;
    uint8_t _pad[2];
} ScUdsRoomInfo;

typedef struct ScUdsContext {
    udsBindContext bind_ctx;
    udsNetworkStruct network;
    uint16_t local_node_id;
    uint16_t peer_node_id;
    uint8_t is_host;
    uint8_t initialized;
    uint8_t connected;
    uint8_t _pad;
} ScUdsContext;

/* Initialize nwm:UDS, scan/host/join an ad-hoc 2-player SparkingComet lobby, and bind data channel. */
int sc_uds_scan_rooms(ScUdsRoomInfo *out_rooms, uint32_t max_rooms, uint32_t *out_count);
int sc_uds_init_host(ScUdsContext *ctx, const char *username, const char *passphrase);
int sc_uds_connect_room(ScUdsContext *ctx, const udsNetworkStruct *network,
                        const char *username, const char *passphrase);
int sc_uds_init_client(ScUdsContext *ctx, const char *username, const char *passphrase);
int sc_uds_host_peer_count(ScUdsContext *ctx);
int sc_uds_send_raw(ScUdsContext *ctx, const void *buf, size_t len);
int sc_uds_recv_raw(ScUdsContext *ctx, void *buf, size_t max_len, size_t *out_len);
void sc_uds_fini(ScUdsContext *ctx);
ScNetTransport sc_uds_as_transport(ScUdsContext *ctx);
#else
/* Host POSIX UDP loopback transport (127.0.0.1, non-blocking) for Linux soak tests. */
typedef struct ScUdpLoopback {
    int sock_fd;
    uint16_t local_port;
    uint16_t peer_port;
    uint8_t bound;
    uint8_t _pad[3];
} ScUdpLoopback;

int sc_udp_loopback_open(ScUdpLoopback *udp, uint16_t bind_port);
void sc_udp_loopback_set_peer(ScUdpLoopback *udp, uint16_t peer_port);
void sc_udp_loopback_close(ScUdpLoopback *udp);
ScNetTransport sc_udp_as_transport(ScUdpLoopback *udp);
#endif

#endif /* SC_UDS_H */
