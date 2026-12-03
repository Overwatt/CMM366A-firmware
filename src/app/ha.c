/* ha.c — see ha.h. Pure C; tests/test_ha.c. The configs use Home Assistant's abbreviated keys;
 * every text in them comes from the hsc941 table or the node id, none needs JSON escaping. */
#include "ha.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void ha_node_id(const uint8_t uid[12], char out[HA_NODE_MAX])
{
    uint32_t h = 0x811C9DC5u;
    for (int i = 0; i < 12; i++) { h ^= uid[i]; h *= 0x01000193u; }
    snprintf(out, HA_NODE_MAX, "cmm366a_%06lx", (unsigned long)(h & 0xFFFFFFu));
}

void ha_init(ha_t *h, const char *node, const char *prefix)
{
    memset(h, 0, sizeof *h);
    snprintf(h->node, sizeof h->node, "%s", node);
    snprintf(h->base, sizeof h->base, "cmm366a/%s", node);
    snprintf(h->prefix, sizeof h->prefix, "%s", prefix);
    h->next = HA_ENTITIES;                 /* nothing to send before a connect */
}

/* Append to out at *at; false once it no longer fits (with its NUL). */
__attribute__((format(printf, 4, 5)))
static bool add(char *out, size_t cap, size_t *at, const char *fmt, ...)
{
    if (*at >= cap) return false;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + *at, cap - *at, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - *at) { *at = cap; return false; }
    *at += (size_t)n;
    return true;
}

size_t ha_topic(const ha_t *h, const char *leaf, char *out, size_t cap)
{
    size_t at = 0;
    return add(out, cap, &at, "%s/%s", h->base, leaf) ? at : 0;
}

size_t ha_config_topic(const ha_t *h, int i, char *out, size_t cap)
{
    if (i < 0 || i >= HA_ENTITIES) return 0;
    const char *kind, *key;
    if (i == HA_RELAY) { kind = "switch"; key = "relay"; }
    else if (i == HA_LINK) { kind = "binary_sensor"; key = "controller_link"; }
    else { kind = hsc_entities[i].type == HSC_COIL ? "binary_sensor" : "sensor"; key = hsc_entities[i].key; }
    size_t at = 0;
    return add(out, cap, &at, "%s/%s/%s/%s/config", h->prefix, kind, h->node, key) ? at : 0;
}

size_t ha_config(const ha_t *h, int i, char *out, size_t cap)
{
    if (i < 0 || i >= HA_ENTITIES) return 0;
    size_t at = 0;
    bool ok;
    if (i == HA_RELAY) {                   /* CMM relay: a switch, available while the CMM is */
        ok = add(out, cap, &at, "{\"~\":\"%s\",\"name\":\"CMM relay\",\"uniq_id\":\"%s_relay\",\"cmd_t\":\"~/relay/set\","
                 "\"stat_t\":\"~/relay\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\",\"avty_t\":\"~/status\",", h->base, h->node);
    } else if (i == HA_LINK) {             /* Controller link: available while the CMM is */
        ok = add(out, cap, &at, "{\"~\":\"%s\",\"name\":\"Controller link\",\"uniq_id\":\"%s_controller_link\","
                 "\"stat_t\":\"~/controller\",\"pl_on\":\"online\",\"pl_off\":\"offline\",\"dev_cla\":\"connectivity\","
                 "\"avty_t\":\"~/status\",", h->base, h->node);
    } else {
        const hsc_entity_t *e = &hsc_entities[i];
        ok = add(out, cap, &at, "{\"~\":\"%s\",\"name\":\"%s\",\"uniq_id\":\"%s_%s\",\"stat_t\":\"~/state\","
                 "\"val_tpl\":\"{{value_json.%s}}\",", h->base, e->name, h->node, e->key, e->key);
        if (e->type == HSC_COIL) ok = ok && add(out, cap, &at, "\"pl_on\":\"ON\",\"pl_off\":\"OFF\",");
        if (e->unit) ok = ok && add(out, cap, &at, "\"unit_of_meas\":\"%s\",", e->unit);
        if (e->dev_cla) ok = ok && add(out, cap, &at, "\"dev_cla\":\"%s\",", e->dev_cla);
        if (e->stat_cla) ok = ok && add(out, cap, &at, "\"stat_cla\":\"%s\",", e->stat_cla);
        if (!(e->flags & HSC_CORE)) ok = ok && add(out, cap, &at, "\"en\":false,");
        if (e->flags & HSC_DIAG) ok = ok && add(out, cap, &at, "\"ent_cat\":\"diagnostic\",");
        ok = ok && add(out, cap, &at, "\"avty\":[{\"t\":\"~/status\"},{\"t\":\"~/controller\"}],\"avty_mode\":\"all\",");
    }
    ok = ok && add(out, cap, &at, "\"dev\":{\"ids\":[\"%s\"],\"name\":\"Generator\",\"mf\":\"SmartGen\",\"mdl\":\"HSC941\"}}", h->node);
    return ok ? at : 0;
}

void ha_tick(ha_t *h, mqtt_t *m, const poll_t *p, const relay_t *r, uint32_t now)
{
    bool connected = mqtt_take_connected(m), ha_online = mqtt_take_ha_online(m);   /* take both */
    h->relay_control = r->control;
    if (connected || ha_online) {          /* (re)send everything */
        h->next = 0;
        h->link_due = true;
        h->state_due = true;
        h->relay_due = true;
    }
    if (!mqtt_ready(m)) return;
    char topic[MQTT_TOPIC_MAX];
    size_t cap;
    uint8_t *b;
    if (r->control && (h->relay_due || !h->relay_sent || r->on != h->relay_sent_on)) {   /* before the controller's */
        const char *v = r->on ? "ON" : "OFF";
        if (ha_topic(h, "relay", topic, sizeof topic) && mqtt_publish(m, topic, v, strlen(v), true)) {
            h->relay_sent_on = r->on;
            h->relay_sent = true;
            h->relay_due = false;
        }
        return;
    }
    if (h->next < HA_ENTITIES) {           /* discovery, one config a call */
        if (ha_config_topic(h, h->next, topic, sizeof topic)) {
            if (h->next == HA_RELAY && !r->control) mqtt_publish(m, topic, "", 0, true);   /* removes the switch */
            else if ((b = mqtt_payload_begin(m, topic, &cap))) {
                size_t n = ha_config(h, h->next, (char *)b, cap);
                if (n) mqtt_payload_end(m, topic, n, true);
            }
        }
        h->next++;
        return;
    }
    bool known = p->on && (p->online || p->fails >= POLL_OFFLINE_AFTER);    /* ruling 2 */
    if (known && (h->link_due || !h->link_sent || p->online != h->link_online)) {
        const char *v = p->online ? "online" : "offline";
        if (ha_topic(h, "controller", topic, sizeof topic) && mqtt_publish(m, topic, v, strlen(v), true)) {
            if (p->online) h->state_due = true;          /* the values, at once */
            h->link_online = p->online;
            h->link_sent = true;
            h->link_due = false;
        }
        return;
    }
    if (!p->on || !p->have || !p->online || !h->link_sent || !h->link_online) return;
    if (!h->state_due && !memcmp(&h->last, &p->snap, sizeof h->last) && now - h->t_state < HA_STATE_MS) return;
    if (!ha_topic(h, "state", topic, sizeof topic) || !(b = mqtt_payload_begin(m, topic, &cap))) return;
    size_t n = hsc_state_json(&p->snap, (char *)b, cap);
    if (n && mqtt_payload_end(m, topic, n, true)) {
        h->last = p->snap;
        h->t_state = now;
        h->state_due = false;
    }
}

void ha_progress(const ha_t *h, unsigned *sent, unsigned *total)
{
    *total = h->relay_control ? HA_ENTITIES : HA_ENTITIES - 1;
    *sent = h->next < *total ? h->next : *total;
}
