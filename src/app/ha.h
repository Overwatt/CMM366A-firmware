/* ha.h — Home Assistant over MQTT: the node id, the topics, one retained discovery config per
 * entity (from the hsc941 table) plus "Controller link" and the "CMM relay" switch, and what to
 * publish when: after each connect and each `online` from Home Assistant, the relay's state
 * first (while its control is on), then every config, then the controller link, then the state
 * (on change, and at least every 60 s). One message per call. Pure C. */
#ifndef HA_H
#define HA_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hsc941.h"
#include "mqtt.h"
#include "poll.h"
#include "relay.h"

#define HA_ENTITIES    (HSC_COUNT + 2)   /* the hsc941 table's, "Controller link" and "CMM relay" */
#define HA_LINK        HSC_COUNT         /* "Controller link" */
#define HA_RELAY       (HSC_COUNT + 1)   /* "CMM relay": its config while relay_control is on, an
                                            empty one (which removes it) while off */
#define HA_NODE_MAX    16                /* "cmm366a_" + 6 hex digits + NUL */
#define HA_PREFIX_MAX  33                /* config's CFG_PREFIX_MAX + 1 */
#define HA_CONFIG_MAX  640               /* the longest config is about 440 bytes */
#define HA_STATE_MS    60000

typedef struct {
    char     node[HA_NODE_MAX];
    char     base[8 + HA_NODE_MAX];      /* "cmm366a/<node>" */
    char     prefix[HA_PREFIX_MAX];
    uint16_t next;                       /* the next config to send; HA_ENTITIES: all sent */
    bool     link_due;                   /* send the controller link (after a connect) */
    bool     link_sent, link_online;     /* what was last sent for it */
    bool     relay_due;                  /* send the relay's state (after a connect) */
    bool     relay_sent, relay_sent_on;  /* what was last sent for it */
    bool     relay_control;              /* as ha_tick last saw it: the switch is announced */
    bool     state_due;
    hsc_snapshot_t last;                 /* the last state sent */
    uint32_t t_state;
} ha_t;

/* "cmm366a_" + the low 24 bits of FNV-1a 32 over the chip's 12 UID bytes, in hex. */
void   ha_node_id(const uint8_t uid[12], char out[HA_NODE_MAX]);
void   ha_init(ha_t *h, const char *node, const char *prefix);
/* "cmm366a/<node>/<leaf>". Each returns the length, 0 if cap is too small. */
size_t ha_topic(const ha_t *h, const char *leaf, char *out, size_t cap);
/* "<prefix>/sensor|binary_sensor|switch/<node>/<key>/config"; i in 0..HA_ENTITIES-1. */
size_t ha_config_topic(const ha_t *h, int i, char *out, size_t cap);
/* Entity i's discovery config (JSON, NUL-terminated). */
size_t ha_config(const ha_t *h, int i, char *out, size_t cap);
/* Call every pass: publishes at most one message through m. r: the relay (its state goes out
 * while its control is on). */
void   ha_tick(ha_t *h, mqtt_t *m, const poll_t *p, const relay_t *r, uint32_t now);
/* Discovery's progress, for display: configs sent and the entities Home Assistant gets (111,
 * or 112 with the relay's switch). */
void   ha_progress(const ha_t *h, unsigned *sent, unsigned *total);

#endif
