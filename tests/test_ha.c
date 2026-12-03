/* tests/test_ha.c — Home Assistant discovery and state: the node id, topics, every config, and
 * what goes out when (through a real mqtt session on a fake connection). */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ha.h"
#include "json_check.h"

static const uint8_t UID[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};

static void test_node(void)
{
    char n[HA_NODE_MAX];
    ha_node_id(UID, n);
    assert(!strcmp(n, "cmm366a_509959"));                    /* FNV-1a 0x4a509959 */
    uint8_t u[12]; memcpy(u, UID, 12); u[11] ^= 1;
    char m[HA_NODE_MAX]; ha_node_id(u, m);
    assert(strlen(m) == 14 && strcmp(n, m));
}

static void test_topics(void)
{
    ha_t h; char t[MQTT_TOPIC_MAX];
    ha_init(&h, "cmm366a_509959", "homeassistant");
    assert(ha_topic(&h, "state", t, sizeof t) && !strcmp(t, "cmm366a/cmm366a_509959/state"));
    assert(ha_topic(&h, "state", t, 10) == 0);
    assert(ha_config_topic(&h, 0, t, sizeof t) && !strcmp(t, "homeassistant/sensor/cmm366a_509959/gen_voltage_a/config"));
    int coil = -1;
    for (int i = 0; i < HSC_COUNT && coil < 0; i++) if (hsc_entities[i].type == HSC_COIL) coil = i;
    assert(ha_config_topic(&h, coil, t, sizeof t) && !strcmp(t, "homeassistant/binary_sensor/cmm366a_509959/common_alarm/config"));
    assert(ha_config_topic(&h, HSC_COUNT, t, sizeof t) && !strcmp(t, "homeassistant/binary_sensor/cmm366a_509959/controller_link/config"));
    assert(ha_config_topic(&h, HA_RELAY, t, sizeof t) && !strcmp(t, "homeassistant/switch/cmm366a_509959/relay/config"));
    assert(ha_config_topic(&h, HA_INPUT1, t, sizeof t) && !strcmp(t, "homeassistant/binary_sensor/cmm366a_509959/input1/config"));
    assert(ha_config_topic(&h, HA_INPUT2, t, sizeof t) && !strcmp(t, "homeassistant/binary_sensor/cmm366a_509959/input2/config"));
    assert(ha_config_topic(&h, HA_ENTITIES, t, sizeof t) == 0);
    ha_init(&h, "cmm366a_509959", "abcdefghijklmnopqrstuvwxyz012345");   /* the longest prefix */
    for (int i = 0; i < HA_ENTITIES; i++) assert(ha_config_topic(&h, i, t, sizeof t));
    ha_init(&h, "cmm366a_509959", "ha/test");
    assert(ha_config_topic(&h, 0, t, sizeof t) && !strcmp(t, "ha/test/sensor/cmm366a_509959/gen_voltage_a/config"));
}

static void test_configs(void)
{
    ha_t h; static char c[HA_ENTITIES][HA_CONFIG_MAX];
    ha_init(&h, "cmm366a_509959", "homeassistant");
    size_t longest = 0;
    for (int i = 0; i < HA_ENTITIES; i++) {
        size_t n = ha_config(&h, i, c[i], HA_CONFIG_MAX);
        assert(n > 0 && n < HA_CONFIG_MAX && n == strlen(c[i]) && json_ok(c[i], n));
        if (n > longest) longest = n;
        char u[80];
        snprintf(u, sizeof u, "\"uniq_id\":\"cmm366a_509959_%s\"",
                 i < HSC_COUNT ? hsc_entities[i].key : i == HA_LINK ? "controller_link" : i == HA_RELAY ? "relay" : i == HA_INPUT1 ? "input1" : "input2");
        assert(strstr(c[i], u));
        for (int k = 0; k < i; k++) {                       /* unique ids all different */
            const char *a = strstr(c[i], "\"uniq_id\":"), *b = strstr(c[k], "\"uniq_id\":");
            assert(strncmp(a, b, strcspn(a, ",")) || strcspn(a, ",") != strcspn(b, ","));
        }
        if (i >= HSC_COUNT) continue;
        const hsc_entity_t *e = &hsc_entities[i];
        assert(!!strstr(c[i], "\"en\":false") == !(e->flags & HSC_CORE));
        assert(!!strstr(c[i], "\"ent_cat\":\"diagnostic\"") == !!(e->flags & HSC_DIAG));
        assert(!!strstr(c[i], "\"pl_on\":\"ON\",\"pl_off\":\"OFF\"") == (e->type == HSC_COIL));
        assert(strstr(c[i], "\"avty\":[{\"t\":\"~/status\"},{\"t\":\"~/controller\"}],\"avty_mode\":\"all\""));
    }
    printf("longest config %zu bytes; ", longest);
    assert(!strcmp(c[0],
        "{\"~\":\"cmm366a/cmm366a_509959\",\"name\":\"Voltage phase A\",\"uniq_id\":\"cmm366a_509959_gen_voltage_a\","
        "\"stat_t\":\"~/state\",\"val_tpl\":\"{{value_json.gen_voltage_a}}\",\"unit_of_meas\":\"V\",\"dev_cla\":\"voltage\","
        "\"stat_cla\":\"measurement\",\"avty\":[{\"t\":\"~/status\"},{\"t\":\"~/controller\"}],\"avty_mode\":\"all\","
        "\"dev\":{\"ids\":[\"cmm366a_509959\"],\"name\":\"Generator\",\"mf\":\"SmartGen\",\"mdl\":\"HSC941\"}}"));
    assert(!strcmp(c[HSC_COUNT],
        "{\"~\":\"cmm366a/cmm366a_509959\",\"name\":\"Controller link\",\"uniq_id\":\"cmm366a_509959_controller_link\","
        "\"stat_t\":\"~/controller\",\"pl_on\":\"online\",\"pl_off\":\"offline\",\"dev_cla\":\"connectivity\","
        "\"avty_t\":\"~/status\",\"dev\":{\"ids\":[\"cmm366a_509959\"],\"name\":\"Generator\",\"mf\":\"SmartGen\",\"mdl\":\"HSC941\"}}"));
    assert(!strcmp(c[HA_RELAY],
        "{\"~\":\"cmm366a/cmm366a_509959\",\"name\":\"CMM relay\",\"uniq_id\":\"cmm366a_509959_relay\","
        "\"cmd_t\":\"~/relay/set\",\"stat_t\":\"~/relay\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\",\"avty_t\":\"~/status\","
        "\"dev\":{\"ids\":[\"cmm366a_509959\"],\"name\":\"Generator\",\"mf\":\"SmartGen\",\"mdl\":\"HSC941\"}}"));
    assert(!strcmp(c[HA_INPUT1],
        "{\"~\":\"cmm366a/cmm366a_509959\",\"name\":\"CMM input 1\",\"uniq_id\":\"cmm366a_509959_input1\","
        "\"stat_t\":\"~/input1\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\",\"avty_t\":\"~/status\","
        "\"dev\":{\"ids\":[\"cmm366a_509959\"],\"name\":\"Generator\",\"mf\":\"SmartGen\",\"mdl\":\"HSC941\"}}"));
    assert(strstr(c[HA_INPUT2], "\"name\":\"CMM input 2\",\"uniq_id\":\"cmm366a_509959_input2\",\"stat_t\":\"~/input2\""));
    assert(!strstr(c[HA_INPUT1], "dev_cla") && !strstr(c[HA_INPUT1], "cmd_t"));
    assert(strstr(c[11], "\"unit_of_meas\":\"\xCE\xA9\""));    /* water_temp_resistance: Ohm in UTF-8 */
    char small[100];
    assert(ha_config(&h, 0, small, sizeof small) == 0);
}

/* ---- what goes out when: a real session, a fake connection ---- */
static uint8_t out[1 << 20]; static size_t outn;
static bool f_open(void *ctx, const char *host, uint16_t port) { (void)ctx; (void)host; (void)port; return true; }
static size_t f_send(void *ctx, const uint8_t *d, size_t n) { (void)ctx; assert(outn + n <= sizeof out); memcpy(out + outn, d, n); outn += n; return n; }
static void f_close(void *ctx) { (void)ctx; }
static const mqtt_io_t io = { f_open, f_send, f_close, NULL };

/* The PUBLISH packets in out (others skipped), then out emptied. */
static struct { int n; char topic[400][MQTT_TOPIC_MAX]; char payload[400][HSC_JSON_MAX + 1]; bool retain[400]; } Q;
static void collect(void)
{
    memset(&Q, 0, sizeof Q);
    size_t at = 0;
    while (at < outn) {
        uint8_t first = out[at];
        uint32_t len = 0, mult = 1; size_t k = at + 1;
        do { len += (out[k] & 0x7F) * mult; mult *= 128; } while (out[k++] & 0x80);
        if (first >> 4 == MQTT_PUBLISH) {
            size_t tl = (size_t)out[k] << 8 | out[k + 1];
            assert(Q.n < 400 && tl < MQTT_TOPIC_MAX && len - 2 - tl <= HSC_JSON_MAX);
            memcpy(Q.topic[Q.n], out + k + 2, tl);
            memcpy(Q.payload[Q.n], out + k + 2 + tl, len - 2 - tl);
            Q.retain[Q.n++] = first & 1;
        }
        at = k + len;
    }
    assert(at == outn);
    outn = 0;
}

static mqtt_t m; static ha_t h; static poll_t p; static relay_t rl; static inputs_t inp; static uint32_t now = 0xFFFFFF00u;
/* Passes of the main loop; the fake broker answers every PINGREQ. */
static void tick(int passes)
{
    for (int i = 0; i < passes; i++) {
        now++;
        ha_tick(&h, &m, &p, &rl, &inp, now);
        mqtt_poll(&m, now, true);
        if (m.ping_out) mqtt_rx(&m, (const uint8_t *)"\xD0\x00", 2, now);
    }
}
/* Passes with the contacts as given, sampled before each, as main does. */
static void tick_with(const bool c[INPUTS], int passes)
{
    for (int i = 0; i < passes; i++) { inputs_sample(&inp, c, now + 1); tick(1); }
}
static void connect(void)
{
    mqtt_poll(&m, ++now, true);
    mqtt_opened(&m, now);
    mqtt_poll(&m, ++now, true);
    mqtt_rx(&m, (const uint8_t *)"\x20\x02\x00\x00", 4, now);
}

static void test_flow(void)
{
    memset(&inp, 0, sizeof inp);
    mqtt_init(&m, &io);
    mqtt_configure(&m, "broker.example", 1883, "", "", "cmm366a_509959", "cmm366a/cmm366a_509959/status", "homeassistant/status", "", now);
    ha_init(&h, "cmm366a_509959", "homeassistant");
    memset(&p, 0, sizeof p);
    p.on = true;
    tick(10);                                                 /* not connected: nothing */
    connect();
    tick(400);
    collect();
    /* online, then every config (retained; the relay's and the inputs' empty: off), nothing else yet: the controller isn't known */
    assert(Q.n == 1 + HA_ENTITIES);
    assert(!strcmp(Q.topic[0], "cmm366a/cmm366a_509959/status") && !strcmp(Q.payload[0], "online") && Q.retain[0]);
    for (int i = 0; i < HA_ENTITIES; i++) {
        char t[MQTT_TOPIC_MAX];
        ha_config_topic(&h, i, t, sizeof t);
        assert(!strcmp(Q.topic[1 + i], t) && Q.retain[1 + i]);
        if (i == HA_RELAY || i == HA_INPUT1 || i == HA_INPUT2) assert(Q.payload[1 + i][0] == 0);   /* removes it, if ever announced */
        else assert(json_ok(Q.payload[1 + i], strlen(Q.payload[1 + i])));
    }
    assert(h.next == HA_ENTITIES);
    unsigned sent, total;
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 1 && total == HSC_COUNT + 1);      /* 111: no switch, no inputs */
    /* the first good poll: controller online, then the state */
    p.have = true; p.online = true; p.snap.regs[0] = 231;
    tick(5);
    collect();
    assert(Q.n == 2 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/controller") && !strcmp(Q.payload[0], "online") && Q.retain[0]);
    assert(!strcmp(Q.topic[1], "cmm366a/cmm366a_509959/state") && Q.retain[1]);
    assert(!strncmp(Q.payload[1], "{\"gen_voltage_a\":231,", 21) && json_ok(Q.payload[1], strlen(Q.payload[1])));
    /* unchanged: nothing until 60 s; changed: at once */
    tick(1000); collect(); assert(Q.n == 0);
    p.snap.regs[0] = 232;
    tick(2); collect(); assert(Q.n == 1 && !strncmp(Q.payload[0], "{\"gen_voltage_a\":232,", 21));
    tick(HA_STATE_MS - 2); collect(); assert(Q.n == 0);
    tick(1); collect(); assert(Q.n == 1 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/state"));
    /* controller offline (3 failures): offline, no state while offline */
    p.online = false; p.fails = 3;
    p.snap.regs[0] = 240;
    tick(HA_STATE_MS + 5); collect();
    assert(Q.n == 1 && !strcmp(Q.payload[0], "offline"));
    /* back: online, then the state at once */
    p.online = true; p.fails = 0;
    tick(3); collect();
    assert(Q.n == 2 && !strcmp(Q.payload[0], "online") && !strncmp(Q.payload[1], "{\"gen_voltage_a\":240,", 21));
    /* Home Assistant restarts: every config again, then the link and the state */
    static const uint8_t birth[] = "\x30\x1C\x00\x14" "homeassistant/status" "online";
    mqtt_rx(&m, birth, sizeof birth - 1, now);
    tick(400); collect();
    assert(Q.n == HA_ENTITIES + 2);
    assert(!strcmp(Q.payload[HA_ENTITIES], "online") && !strncmp(Q.payload[HA_ENTITIES + 1], "{\"gen_voltage_a\":", 17));
    /* a reconnect: the same again */
    mqtt_closed(&m, MQTT_WHY_CLOSED, now);
    tick(MQTT_BACKOFF_MS + 1);
    mqtt_opened(&m, now); tick(1);
    mqtt_rx(&m, (const uint8_t *)"\x20\x02\x00\x00", 4, now);
    tick(400); collect();
    assert(Q.n == 1 + HA_ENTITIES + 2);
    /* polling off: no controller, no state */
    p.on = false; p.snap.regs[0] = 250;
    tick(HA_STATE_MS + 5); collect(); assert(Q.n == 0);
}

static void test_relay_flow(void)
{
    memset(&rl, 0, sizeof rl);
    memset(&inp, 0, sizeof inp);
    relay_control(&rl, true);
    mqtt_init(&m, &io);
    mqtt_configure(&m, "broker.example", 1883, "", "", "cmm366a_509959", "cmm366a/cmm366a_509959/status",
                   "homeassistant/status", "cmm366a/cmm366a_509959/relay/set", now);
    ha_init(&h, "cmm366a_509959", "homeassistant");
    memset(&p, 0, sizeof p);
    p.on = true;
    outn = 0;
    connect();
    tick(400);
    collect();
    /* online, the relay's state first, then every config with the switch's; the controller isn't known */
    assert(Q.n == 1 + 1 + HA_ENTITIES);
    char t[MQTT_TOPIC_MAX];
    assert(!strcmp(Q.topic[1], "cmm366a/cmm366a_509959/relay") && !strcmp(Q.payload[1], "OFF") && Q.retain[1]);
    ha_config_topic(&h, HA_RELAY, t, sizeof t);
    assert(!strcmp(Q.topic[2 + HA_RELAY], t) && Q.retain[2 + HA_RELAY] && strstr(Q.payload[2 + HA_RELAY], "\"name\":\"CMM relay\""));
    unsigned sent, total;
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 2 && total == HSC_COUNT + 2);     /* 112: with the switch */
    /* a change: at once; none: nothing */
    relay_set(&rl, true);
    tick(3); collect();
    assert(Q.n == 1 && !strcmp(Q.payload[0], "ON") && Q.retain[0]);
    tick(1000); collect(); assert(Q.n == 0);
    /* Home Assistant restarts: the state first, then every config */
    static const uint8_t birth[] = "\x30\x1C\x00\x14" "homeassistant/status" "online";
    mqtt_rx(&m, birth, sizeof birth - 1, now);
    tick(400); collect();
    assert(Q.n == HA_ENTITIES + 1 && !strcmp(Q.payload[0], "ON"));
    /* the controller comes online: its link and state; the relay's isn't sent again */
    p.have = true; p.online = true; p.snap.regs[0] = 231;
    tick(5); collect();
    assert(Q.n == 2 && !strcmp(Q.payload[0], "online") && !strncmp(Q.payload[1], "{\"gen_voltage_a\":231,", 21));
    /* control off (main reconnects MQTT then; here only ha sees it): no relay state any more */
    relay_control(&rl, false);
    tick(1000); collect(); assert(Q.n == 0);
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 1 && total == HSC_COUNT + 1);
}

static void test_inputs_flow(void)
{
    static const uint8_t birth[] = "\x30\x1C\x00\x14" "homeassistant/status" "online";
    static const bool bothopen[INPUTS] = {false, false}, closed1[INPUTS] = {true, false};
    char t1[MQTT_TOPIC_MAX], t2[MQTT_TOPIC_MAX];
    memset(&rl, 0, sizeof rl);
    memset(&inp, 0, sizeof inp);
    inputs_sample(&inp, bothopen, now);                       /* the first sample: both open */
    inputs_use(&inp, 0, INPUT_CLOSED);                        /* input 1 on, active while closed */
    mqtt_init(&m, &io);
    mqtt_configure(&m, "broker.example", 1883, "", "", "cmm366a_509959", "cmm366a/cmm366a_509959/status",
                   "homeassistant/status", "", now);
    ha_init(&h, "cmm366a_509959", "homeassistant");
    ha_config_topic(&h, HA_INPUT1, t1, sizeof t1);
    ha_config_topic(&h, HA_INPUT2, t2, sizeof t2);
    memset(&p, 0, sizeof p);
    p.on = true;
    outn = 0;
    connect();
    tick_with(bothopen, 400);
    collect();
    /* online, input 1's state first, then every config: input 1's, input 2's empty, the relay's empty */
    assert(Q.n == 1 + 1 + HA_ENTITIES);
    assert(!strcmp(Q.topic[1], "cmm366a/cmm366a_509959/input1") && !strcmp(Q.payload[1], "OFF") && Q.retain[1]);
    assert(!strcmp(Q.topic[2 + HA_INPUT1], t1) && Q.retain[2 + HA_INPUT1] && strstr(Q.payload[2 + HA_INPUT1], "\"name\":\"CMM input 1\""));
    assert(!strcmp(Q.topic[2 + HA_INPUT2], t2) && Q.retain[2 + HA_INPUT2] && Q.payload[2 + HA_INPUT2][0] == 0);
    assert(Q.payload[2 + HA_RELAY][0] == 0);
    unsigned sent, total;
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 2 && total == HSC_COUNT + 2);  /* 112: the controller's 111 and input 1 */
    /* the contact closes: nothing until it has held 100 ms, then ON once */
    tick_with(closed1, INPUT_DEBOUNCE_MS); collect(); assert(Q.n == 0);
    tick_with(closed1, 1); collect();
    assert(Q.n == 1 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/input1") && !strcmp(Q.payload[0], "ON") && Q.retain[0]);
    tick_with(closed1, 1000); collect(); assert(Q.n == 0);
    /* active when open instead (no reconnect): the state at once, then the config again */
    inputs_use(&inp, 0, INPUT_OPEN);
    tick_with(closed1, 3); collect();
    assert(Q.n == 2 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/input1") && !strcmp(Q.payload[0], "OFF"));
    assert(!strcmp(Q.topic[1], t1) && Q.retain[1] && strstr(Q.payload[1], "\"name\":\"CMM input 1\""));
    /* input 2 on (no reconnect): its state, then its config */
    inputs_use(&inp, 1, INPUT_CLOSED);
    tick_with(closed1, 3); collect();
    assert(Q.n == 2 && !strcmp(Q.topic[0], "cmm366a/cmm366a_509959/input2") && !strcmp(Q.payload[0], "OFF") && Q.retain[0]);
    assert(!strcmp(Q.topic[1], t2) && Q.retain[1] && strstr(Q.payload[1], "\"name\":\"CMM input 2\""));
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 3 && total == HSC_COUNT + 3);
    /* Home Assistant restarts: both states first, then every config */
    mqtt_rx(&m, birth, sizeof birth - 1, now);
    tick_with(closed1, 400); collect();
    assert(Q.n == 2 + HA_ENTITIES);
    assert(!strcmp(Q.topic[0], "cmm366a/cmm366a_509959/input1") && !strcmp(Q.topic[1], "cmm366a/cmm366a_509959/input2"));
    assert(strstr(Q.payload[2 + HA_INPUT2], "\"name\":\"CMM input 2\""));
    /* input 1 off: its config removed, no state any more, even when its contact changes */
    inputs_use(&inp, 0, INPUT_OFF);
    tick_with(closed1, 3); collect();
    assert(Q.n == 1 && !strcmp(Q.topic[0], t1) && Q.payload[0][0] == 0 && Q.retain[0]);
    tick_with(bothopen, 300); collect(); assert(Q.n == 0);
    ha_progress(&h, &sent, &total);
    assert(sent == HSC_COUNT + 2 && total == HSC_COUNT + 2);
}

int main(void)
{
    test_node(); test_topics(); test_configs(); test_flow(); test_relay_flow(); test_inputs_flow();
    puts("OK");
    return 0;
}
