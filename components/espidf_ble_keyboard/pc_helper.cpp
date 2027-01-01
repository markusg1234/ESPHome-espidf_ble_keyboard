// The PC Helper (docs/pc_helper.bat): what HID can't tell the keyboard — where
// the cursor really is, the monitor layout, the volume, the app in front, the CPU
// load and the free memory — sent from the PC in signed UDP datagrams
// (pc_helper_msg.h has their rules).
// Built only when the YAML has a `pc_helper:` block (USE_BLE_KB_PC_HELPER).
//
// Every reading belongs to one host slot, the one the helper says it runs on,
// and is used only while that slot is the active host and the helper has been
// heard within the last 10 s; a pc_cpu or pc_mem_free sensor follows its own
// slot, active or not. Nothing here waits on the PC: with no helper,
// or a stale one, every feature behaves exactly as it does without this file.
#include "espidf_ble_keyboard.h"

#ifdef USE_BLE_KB_PC_HELPER

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include "lwip/sockets.h"
#include "esp_idf_version.h"
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
#include "psa/crypto.h"
#else
#include "mbedtls/md.h"
#endif

#include <cmath>
#include <cstdlib>

namespace esphome {
namespace espidf_ble_keyboard {

static const char *const TAG = "espidf_ble_keyboard.pc";
static const uint32_t PC_HELPER_STALE_MS = 10000;
// A learned goto scale is written at most this often: with pointer acceleration
// left on, every goto measures a slightly different one.
static const uint32_t PC_HELPER_SCALE_SAVE_MS = 60000;

// Heard within the last 10 s. A time a moment ahead of `now` counts: `| 1`, which keeps
// one from being 0, puts it a millisecond on every other time.
static inline bool heard_lately(uint32_t heard_ms, uint32_t now) {
    return now - heard_ms + 1000 < PC_HELPER_STALE_MS + 1000;
}

void EspidfBleKeyboard::pc_helper_setup_() {
    pc_helper_mutex_ = xSemaphoreCreateMutex();
    const int fd = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) {
        ESP_LOGW(TAG, "No socket for the PC Helper");
        return;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(pc_helper_port_);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (lwip_bind(fd, (sockaddr *) &addr, sizeof(addr)) != 0) {
        ESP_LOGW(TAG, "PC Helper: UDP port %u is taken", (unsigned) pc_helper_port_);
        lwip_close(fd);
        return;
    }
    lwip_fcntl(fd, F_SETFL, lwip_fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    pc_helper_fd_ = fd;
    ESP_LOGI(TAG, "Listening for the PC Helper on UDP %u", (unsigned) pc_helper_port_);
}

// HMAC-SHA256 of a datagram under the helper's key. The mbedTLS in ESP-IDF 6
// keeps mbedtls_md_hmac() private, so there it goes through PSA, as ESPHome's
// own hmac_sha256 does.
static bool pc_hmac_sha256(const std::string &key, const void *data, size_t len, uint8_t out[32]) {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    mbedtls_svc_key_id_t id = MBEDTLS_SVC_KEY_ID_INIT;
    psa_status_t st = psa_import_key(&attr, (const uint8_t *) key.data(), key.size(), &id);
    size_t n = 0;
    if (st == PSA_SUCCESS) {
        st = psa_mac_compute(id, PSA_ALG_HMAC(PSA_ALG_SHA_256), (const uint8_t *) data, len, out, 32, &n);
        psa_destroy_key(id);
    }
    if (st == PSA_SUCCESS && n == 32) return true;
    static bool warned = false;  // once: every datagram after it would say the same
    if (!warned) {
        warned = true;
        ESP_LOGW(TAG, "PC Helper: PSA refused the HMAC (%d), so nothing it sends is accepted", (int) st);
    }
    return false;
#else
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    return md != nullptr && mbedtls_md_hmac(md, (const unsigned char *) key.data(), key.size(),
                                            (const unsigned char *) data, len, out) == 0;
#endif
}

// Constant time, so a guessed signature learns nothing from how long the answer took.
static bool same16(const uint8_t *a, const uint8_t *b) {
    uint8_t d = 0;
    for (int i = 0; i < 16; i++) d |= (uint8_t) (a[i] ^ b[i]);
    return d == 0;
}

// One datagram, with the mutex held.
void EspidfBleKeyboard::pc_helper_take_(const char *buf, size_t len, const sockaddr_in &from) {
    size_t signed_len = 0;
    uint8_t mac[16], want[32];
    if (!pc_helper_split(buf, len, signed_len, mac)) return;
    if (!pc_hmac_sha256(pc_helper_key_, buf, signed_len, want)) return;
    if (!same16(want, mac)) {
        const uint32_t now = millis();
        if (pc_helper_bad_logged_ms_ == 0 || now - pc_helper_bad_logged_ms_ > 30000) {
            pc_helper_bad_logged_ms_ = now | 1;
            char ip[16];
            inet_ntoa_r(from.sin_addr, ip, sizeof(ip));
            ESP_LOGW(TAG, "PC Helper at %s signs with another key", ip);
        }
        return;
    }
    PcHelperMsg m;
    if (!pc_helper_parse(buf, signed_len, m)) return;

    const uint32_t now = millis();
    // Counters only rise, per slot, for as long as the keyboard runs: a recorded
    // datagram can't be played back once its PC has sent anything newer, however
    // long that PC then goes quiet. A PC whose clock was put back is turned away
    // until its clock passes the old counter, or the keyboard restarts.
    if (m.counter <= pc_helper_last_n_[m.slot]) {
        if (pc_helper_bad_logged_ms_ == 0 || now - pc_helper_bad_logged_ms_ > 30000) {
            pc_helper_bad_logged_ms_ = now | 1;
            ESP_LOGW(TAG, "PC Helper for slot %u sent an old counter: a replayed datagram, or its PC's clock went back",
                     (unsigned) m.slot);
        }
        return;
    }
    pc_helper_last_n_[m.slot] = m.counter;
    PcHelper *c = nullptr;
    for (auto &e : pc_helpers_) {
        if (e.slot == (int8_t) m.slot) c = &e;
    }
    if (c == nullptr) {
        // A free entry, else the one heard from longest ago.
        for (auto &e : pc_helpers_) {
            if (e.slot < 0) {
                c = &e;
                break;
            }
            if (c == nullptr || (int32_t) (e.heard_ms - c->heard_ms) < 0) c = &e;
        }
        *c = PcHelper();
        c->slot = (int8_t) m.slot;
    }
    const bool stale = !heard_lately(c->heard_ms, now);
    c->heard_ms = now | 1;
    c->ip = from.sin_addr.s_addr;
    c->port = from.sin_port;
    bool readings = stale;
    if (m.has_cursor) {
        c->cx = m.cx;
        c->cy = m.cy;
        c->has_cursor = true;
        c->cursor_ms = now | 1;
        // A helper that sends q= also answers marks (pc_helper_settled_).
        if (m.has_quiet) c->answers = true;
        if (m.mark != 0) {
            c->mark = m.mark;
            c->mark_quiet = m.quiet;
            c->mark_cx = m.cx;
            c->mark_cy = m.cy;
        }
    }
    if (m.has_monitors) {
        c->monitors = m.monitors;
        memcpy(c->mon, m.mon, sizeof(c->mon));
    }
    // Said in every full datagram, so a helper whose clicks go off says so too.
    if (m.has_monitors) c->presses = m.presses == 1;
    // So are the CPU load and free memory. After a quiet spell the old ones say
    // nothing, so they wait for the next full datagram.
    if (m.has_monitors || stale) {
        if (c->cpu != m.cpu || c->mem != m.mem) readings = true;
        c->cpu = m.cpu;
        c->mem = m.mem;
    }
    // The answer to the last pc_click, logged once.
    if (m.press != 0 && m.press == pc_press_seq_ && (int8_t) m.slot == pc_press_slot_ && pc_press_done_ != m.press) {
        pc_press_done_ = m.press;
        pc_helper_press_text(pc_press_text_, sizeof(pc_press_text_), m.did[0] ? m.did : "none", m.what);
        ESP_LOGI(TAG, "PC Helper on slot %u: %s at (%d,%d)", (unsigned) m.slot, pc_press_text_, (int) pc_press_x_,
                 (int) pc_press_y_);
    }
    if (m.volume >= 0 && m.volume != c->volume) {
        c->volume = m.volume;
        readings = true;
    }
    if (m.mute >= 0 && m.mute != c->mute) {
        c->mute = m.mute;
        readings = true;
    }
    if (m.has_app && strcmp(m.app, c->app) != 0) {
        memcpy(c->app, m.app, sizeof(c->app));
        readings = true;
    }
    if (readings && c->slot == (int8_t) active_slot_) pending_lcd_publish_.store(true);

    // Answered, so the helper's tray can say the address and key are right; at
    // most once a second, which is all the tray needs to stay green. An answer to
    // every reading was half the helper's Wi-Fi traffic, and a host switch, when
    // Bluetooth takes most of the shared radio, is when that traffic piles up.
    if (c->acked_ms == 0 || now - c->acked_ms >= 1000) {
        c->acked_ms = now | 1;
        char ack[32];
        const int k = snprintf(ack, sizeof(ack), "ok %llu", (unsigned long long) m.counter);
        lwip_sendto(pc_helper_fd_, ack, k, 0, (const sockaddr *) &from, sizeof(from));
    }
}

// From the loop every pass, and from a goto's wait on whichever task runs it. One
// at a time: the other caller simply skips its turn.
void EspidfBleKeyboard::pc_helper_poll_() {
    if (pc_helper_fd_ < 0 || pc_helper_mutex_ == nullptr) return;
    if (xSemaphoreTake(pc_helper_mutex_, 0) != pdTRUE) return;
    char buf[400];
    for (int i = 0; i < 8; i++) {
        sockaddr_in from{};
        socklen_t flen = sizeof(from);
        const int n = lwip_recvfrom(pc_helper_fd_, buf, sizeof(buf), 0, (sockaddr *) &from, &flen);
        if (n <= 0) break;
        pc_helper_take_(buf, (size_t) n, from);
    }
    // The active host's readings leave the panels when its helper goes quiet.
    bool fresh = false;
    for (const auto &e : pc_helpers_) {
        if (e.slot == (int8_t) active_slot_ && heard_lately(e.heard_ms, millis())) fresh = true;
    }
    if (fresh != pc_helper_was_fresh_) {
        pc_helper_was_fresh_ = fresh;
        pending_lcd_publish_.store(true);
    }
    xSemaphoreGive(pc_helper_mutex_);
}

bool EspidfBleKeyboard::pc_helper_fresh_(uint8_t slot, PcHelper &out) const {
    if (pc_helper_mutex_ == nullptr || xSemaphoreTake(pc_helper_mutex_, pdMS_TO_TICKS(50)) != pdTRUE) return false;
    bool found = false;
    for (const auto &e : pc_helpers_) {
        if (e.slot == (int8_t) slot && heard_lately(e.heard_ms, millis())) {
            out = e;
            found = true;
        }
    }
    xSemaphoreGive(pc_helper_mutex_);
    return found;
}

void EspidfBleKeyboard::pc_helper_lcd_values_(std::vector<std::pair<std::string, std::string>> &out) const {
    PcHelper c;
    if (!pc_helper_fresh_(active_slot_, c)) return;
    if (c.volume >= 0) out.emplace_back("pc_volume", std::to_string((int) c.volume) + "%");
    if (c.mute >= 0) out.emplace_back("pc_mute", c.mute ? "on" : "off");
    if (c.app[0]) out.emplace_back("pc_app", c.app);
    if (c.cpu >= 0) out.emplace_back("pc_cpu", std::to_string((int) c.cpu) + "%");
    if (c.mem >= 0) out.emplace_back("pc_mem_free", std::to_string((int) c.mem) + "%");
}

#ifdef USE_BLE_KB_PC_SENSORS
void EspidfBleKeyboard::add_pc_sensor(uint8_t slot, bool mem, sensor::Sensor *s) {
    if (s != nullptr && slot < MAX_HOST_SLOTS) pc_sensors_.push_back({slot, mem, -1, s});
}

// The pc_cpu and pc_mem_free sensors: each PC's readings whichever host is active, and
// unknown once its helper has gone quiet. Apart from pc_helper_poll_, which a goto's wait
// also runs on another task: states are published from the loop alone.
void EspidfBleKeyboard::pc_helper_sensors_() {
    const uint32_t now = millis();
    if (now - pc_sensors_ms_ < 1000 || pc_helper_mutex_ == nullptr) return;
    if (xSemaphoreTake(pc_helper_mutex_, 0) != pdTRUE) return;  // in use: the next pass will do
    pc_sensors_ms_ = now;
    int8_t cpu[MAX_HOST_SLOTS], mem[MAX_HOST_SLOTS];
    memset(cpu, -1, sizeof(cpu));
    memset(mem, -1, sizeof(mem));
    for (const auto &e : pc_helpers_) {
        if (e.slot < 0 || !heard_lately(e.heard_ms, now)) continue;
        cpu[e.slot] = e.cpu;
        mem[e.slot] = e.mem;
    }
    xSemaphoreGive(pc_helper_mutex_);
    for (auto &p : pc_sensors_) {
        const int8_t v = p.mem ? mem[p.slot] : cpu[p.slot];
        if (p.shown == v) continue;
        p.shown = v;
        p.sensor->publish_state(v < 0 ? NAN : (float) v);
    }
}
#endif

// pc_mute, and pc_app=<name>[,<name>…], for if: and once:. False, so the caller
// carries on with its own sources, for any other key or before there is a reading.
bool EspidfBleKeyboard::pc_helper_bool_(const std::string &key, bool &out) const {
    const bool mute = key == "pc_mute";
    const bool app = key.compare(0, 7, "pc_app=") == 0;
    if (!mute && !app) return false;
    PcHelper c;
    if (!pc_helper_fresh_(active_slot_, c)) return false;
    if (mute) {
        if (c.mute < 0) return false;
        out = c.mute == 1;
        return true;
    }
    if (!c.app[0]) return false;
    out = pc_helper_app_matches(c.app, key.c_str() + 7);
    return true;
}

// One straight run of (cx, cy) mouse counts, kept to its line (pc_helper_run_at). With
// the helper to say where it ended, reports go out as fast as the link takes them rather
// than the corner route's 8 ms apart.
void EspidfBleKeyboard::pc_helper_leg_(int32_t cx, int32_t cy) {
    const int32_t steps = pc_helper_run_steps(cx, cy);
    int32_t done_x = 0, done_y = 0;
    for (int32_t i = 1; i <= steps; i++) {
        const int32_t ux = pc_helper_run_at(cx, steps, i), uy = pc_helper_run_at(cy, steps, i);
        send_mouse_report_(held_mouse_buttons_, (int8_t) (ux - done_x), (int8_t) (uy - done_y), 0);
        done_x = ux;
        done_y = uy;
        wait_tx_room_(2);
    }
}

// From where `c` saw the cursor toward (x, y), on a way that keeps to the PC's monitors
// (goto_way). The first run of a goto is the whole way, or nothing (false) when there is
// none. A later one is the way up to its first turn, or straight there without one, in
// `most` counts if that isn't 0.
// Out of line, so the way is off the stack while the caller waits for the helper.
__attribute__((noinline)) bool EspidfBleKeyboard::pc_helper_run_(const PcHelper &c, int32_t x, int32_t y,
                                                                 const PcHelperPace &pace, bool first, bool direct,
                                                                 int32_t most, PcHelperRun &run) {
    GotoPoint way[GOTO_MAX_POINTS];
    uint8_t k = goto_way(c.mon, c.monitors, {c.cx, c.cy}, {x, y}, direct, way);
    run = {{c.cx, c.cy}, {0, 0}, 0};
    if (!first) {
        if (k == 0) way[k++] = {x, y};
        const int on = goto_screen_at(c.mon, c.monitors, c.cx, c.cy);
        // A point no count brings it nearer to is one it has reached.
        for (uint8_t i = 0; i < k && run.sent[0] == 0 && run.sent[1] == 0; i++) {
            const int32_t e[2] = {way[i].x - c.cx, way[i].y - c.cy};
            const GotoPoint r = goto_room(c.mon, c.monitors, way[i], e[0], e[1]);
            const int32_t room[2] = {r.x, r.y};
            pace.counts(e, room, goto_screen_at(c.mon, c.monitors, way[i].x, way[i].y) != on, run.sent);
        }
        run.all = goto_max(goto_abs(run.sent[0]), goto_abs(run.sent[1]));
        if (most != 0 && run.all > most) {
            for (int32_t &n : run.sent) n = (int32_t) ((int64_t) n * most / run.all);
            run.all = most;
        }
        ESP_LOGD(TAG, "Goto at (%d,%d), off by %d,%d; sending %d,%d", (int) c.cx, (int) c.cy, (int) (x - c.cx),
                 (int) (y - c.cy), (int) run.sent[0], (int) run.sent[1]);
        pc_helper_leg_(run.sent[0], run.sent[1]);
        return true;
    }
    if (k == 0) return false;
    ESP_LOGI(TAG, "Straight to (%d,%d) from the cursor at (%d,%d), in %u run%s", (int) x, (int) y, (int) c.cx,
             (int) c.cy, (unsigned) k, k == 1 ? "" : "s");
    // Counted from where it began, so the legs' roundings don't add up.
    int32_t at[2] = {0, 0}, length[2] = {0, 0};
    const bool steady = pace.steady();
    for (uint8_t i = 0; i < k; i++) {
        const int32_t e[2] = {way[i].x - c.cx, way[i].y - c.cy};
        int32_t leg[2];
        for (int a = 0; a < 2; a++) leg[a] = (int32_t) lroundf((float) e[a] * pace.far[a]) - at[a];
        if (!steady) {
            const GotoPoint r = goto_room(c.mon, c.monitors, way[i], leg[0], leg[1]);
            for (int a = 0; a < 2; a++) {
                const int32_t px = (int32_t) ((float) std::abs(leg[a]) / pace.far[a]);
                const int32_t safe = pace.whole(px, a ? r.y : r.x, pace.far[a], true);
                leg[a] = goto_within(leg[a], -safe, safe);
            }
        }
        pc_helper_leg_(leg[0], leg[1]);
        for (int a = 0; a < 2; a++) {
            length[a] += std::abs(leg[a]);
            at[a] += leg[a];
        }
        run.all += goto_max(goto_abs(leg[0]), goto_abs(leg[1]));
    }
    for (int a = 0; a < 2; a++) run.sent[a] = length[a] == std::abs(at[a]) ? at[a] : 0;
    // The corner route's nudge, so Windows draws the cursor where it stopped.
    send_mouse_report_(held_mouse_buttons_, 1, 0, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    send_mouse_report_(held_mouse_buttons_, -1, 0, 0);
    return true;
}

// "m <mark>" to the helper, which answers with the cursor read then, k=<mark>.
void EspidfBleKeyboard::pc_helper_ask_(const PcHelper &c, uint32_t mark) {
    if (pc_helper_fd_ < 0 || c.port == 0) return;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = c.port;
    to.sin_addr.s_addr = c.ip;
    char msg[16];
    const int k = snprintf(msg, sizeof(msg), "m %u", (unsigned) mark);
    if (xSemaphoreTake(pc_helper_mutex_, pdMS_TO_TICKS(50)) != pdTRUE) return;
    lwip_sendto(pc_helper_fd_, msg, k, 0, (const sockaddr *) &to, sizeof(to));
    xSemaphoreGive(pc_helper_mutex_);
}

// Waits until the cursor has landed, then reads where it is. `rest` is false when it was
// still moving after 600 ms, with a hand on the mouse. False when the helper went quiet
// meanwhile. On (x, y), where it was sent, it has landed: no need to see it stay there.
bool EspidfBleKeyboard::pc_helper_settled_(uint8_t slot, PcHelper &c, int32_t x, int32_t y, bool &rest) {
    rest = true;
    if (!pc_helper_fresh_(slot, c) || !c.has_cursor) return false;
    // Every report has reached the host once the stack holds none for this link.
    for (uint32_t waited = 0; waited < 150 && is_connected_ && tx_room_max_ != 0 && tx_room_() < tx_room_max_;
         waited += 2)
        sleep_ms_(2);
    if (c.answers) {
        // Then ask the PC: its answer is a reading taken after the moves landed,
        // and says how long the cursor had been still. One still moving is asked
        // again, and one lost on the way is asked again after 100 ms.
        const uint32_t start = millis();
        uint32_t mark = 0, asked = 0;
        while (millis() - start <= 600) {
            if (mark == 0 || millis() - asked >= 100) {
                if (++pc_helper_mark_ == 0) ++pc_helper_mark_;
                mark = pc_helper_mark_;
                pc_helper_ask_(c, mark);
                asked = millis();
            }
            sleep_ms_(3);
            pc_helper_poll_();
            if (!pc_helper_fresh_(slot, c) || !c.has_cursor) return false;
            if (c.mark == mark) {
                if (c.mark_quiet >= 10 || (std::abs(x - c.mark_cx) <= 1 && std::abs(y - c.mark_cy) <= 1)) {
                    c.cx = c.mark_cx;
                    c.cy = c.mark_cy;
                    return true;
                }
                mark = 0;
                sleep_ms_(15);
            }
        }
        rest = false;
        return true;  // no still answer in time: the latest reading will do
    }
    // An older pc_helper.bat, which only sends changes: the moves had 150 ms to
    // arrive and it has reported no movement for 120 ms.
    const uint32_t start = millis();
    while (true) {
        sleep_ms_(30);
        pc_helper_poll_();
        if (!pc_helper_fresh_(slot, c) || !c.has_cursor) return false;
        const uint32_t now = millis();
        if (now - start >= 150 && (int32_t) (now - c.cursor_ms) >= 120) return true;
        if (now - start > 600) {
            rest = false;
            return true;
        }
    }
}

// The cursor to (x, y): each run sets out from where the helper saw the last one end, at
// the pace that one showed (PcHelperPace), so it gets there whatever the PC's pointer
// speed. `moved` looks before the first, for a cursor something has just moved. False,
// with nothing sent, when the helper isn't heard or knows no way there.
bool EspidfBleKeyboard::pc_helper_move_(int32_t x, int32_t y, bool moved) {
    const uint8_t slot = active_slot_;
    PcHelper c;
    if (!pc_helper_fresh_(slot, c) || !c.has_cursor) return false;
    PcHelperPace pace(goto_scale_x_, goto_scale_y_);
    if (pc_helper_near_slot_ == (int8_t) slot) memcpy(pace.near, pc_helper_near_, sizeof(pace.near));
    PcHelperRun run{};
    const uint32_t start = millis();
    uint32_t since = start;
    // stood: runs in a row that moved nothing; held: ones that went well short of where they should
    uint8_t runs = 0, stood = 0, held = 0, moving = 0;
    int32_t most = 0;
    while (true) {
        if (runs > 0 || moved) {
            bool rest;
            if (!pc_helper_settled_(slot, c, x, y, rest)) return true;
            if (runs > 0 && rest && pc_helper_measure(c.mon, c.monitors, run, c.cx, c.cy, pace)) held++;
            // A pixel off is there, but not on the monitor beside the target's.
            if (std::abs(x - c.cx) <= 1 && std::abs(y - c.cy) <= 1 &&
                goto_screen_at(c.mon, c.monitors, c.cx, c.cy) == goto_screen_at(c.mon, c.monitors, x, y))
                break;
            stood = runs > 0 && c.cx == run.from[0] && c.cy == run.from[1] ? stood + 1 : 0;
            if (!rest) moving++;
            if (stood == 3 || held == 2 || moving == 2 || runs == 12 || millis() - since > 5000) break;
            if (!is_connected_ || active_slot_ != slot || stopping_()) return true;
        }
        // One that stood still, for more than a few counts, is stopped by something at that
        // spot: the middle of where the monitors meet may let it by.
        const bool stopped = stood != 0 && run.all > 4;
        // Up to twice as long as the longest so far. A pointer slower than thought still gets
        // there, and a game that keeps the cursor in its window isn't sent spinning.
        if (runs != 0) most = goto_max(most, goto_max(2 * run.all, 500));
        if (!pc_helper_run_(c, x, y, pace, runs == 0 && !moved, !stopped, most, run)) return false;
        if ((runs > 0 || moved) && run.sent[0] == 0 && run.sent[1] == 0) break;  // as near as counts get it
        // The time is for putting it right: on a slow link the first run may take that long.
        if (runs++ == 0) since = millis();
    }
    if (active_slot_ != slot) return true;
    // Worth keeping even when it ran out of time, but not what a hand or a game did.
    if (moving == 0 && held < 2) pc_helper_learn_(pace);
    if (std::abs(x - c.cx) > 3 || std::abs(y - c.cy) > 3) {
        ESP_LOGW(TAG, "Goto stopped at (%d,%d) on the way to (%d,%d), after %u runs in %u ms at %.3f,%.3f counts a pixel%s",
                 (int) c.cx, (int) c.cy, (int) x, (int) y, (unsigned) runs, (unsigned) (millis() - start), pace.far[0],
                 pace.far[1], moving ? "; something else was moving it" : held == 2 ? "; something holds it there" : "");
    } else if (runs > 1) {
        ESP_LOGD(TAG, "Goto landed on (%d,%d) after %u runs", (int) c.cx, (int) c.cy, (unsigned) runs);
    }
    return true;
}

// The pace a goto measured on its way is the host's goto scale from then on, so the next
// one gets there in one run. What its shorter runs came to is kept until a restart.
void EspidfBleKeyboard::pc_helper_learn_(const PcHelperPace &pace) {
    if (pc_helper_near_slot_ != (int8_t) active_slot_) memset(pc_helper_near_, 0, sizeof(pc_helper_near_));
    pc_helper_near_slot_ = (int8_t) active_slot_;
    for (int i = 0; i < 2; i++) {
        if (pace.near[i].px > 2) pc_helper_near_[i] = pace.near[i];
    }
    if (pace.over[0] < 200 && pace.over[1] < 200) return;  // too short a way to tell
    float *const scale[2] = {&goto_scale_x_, &goto_scale_y_};
    bool changed = false;
    for (int a = 0; a < 2; a++) {
        const float k = std::fmin(20.0f, pace.far[a]);
        // An axis it hardly went along only when it is well out.
        if (std::fabs(k / *scale[a] - 1.0f) <= (pace.over[a] >= 200 ? 0.002f : 0.05f)) continue;
        *scale[a] = k;
        changed = true;
    }
    if (!changed) return;
    ESP_LOGD(TAG, "Goto scale now %.4f,%.4f", goto_scale_x_, goto_scale_y_);
    const uint32_t now = millis();
    if (pc_helper_scale_saved_ms_ == 0 || now - pc_helper_scale_saved_ms_ >= PC_HELPER_SCALE_SAVE_MS) {
        pc_helper_scale_saved_ms_ = now | 1;
        save_goto_scale_for_host();
    }
}

// mouse_goto with the cursor's real place known: straight there from it rather
// than by the desktop's corner. False leaves the goto to the corner route: no
// helper heard, or no way that stays on the monitors.
bool EspidfBleKeyboard::pc_helper_goto_(int32_t x, int32_t y) { return pc_helper_move_(x, y, false); }

// The tail of the corner route, once its own steps are sent.
void EspidfBleKeyboard::pc_helper_finish_goto_(int32_t x, int32_t y) { pc_helper_move_(x, y, true); }

// mouse_abs_save: the real cursor, when the active host's helper knows it.
bool EspidfBleKeyboard::pc_helper_save_cursor_() {
    PcHelper c;
    if (!pc_helper_fresh_(active_slot_, c) || !c.has_cursor) return false;
    saved_pc_x_ = c.cx;
    saved_pc_y_ = c.cy;
    saved_pc_slot_ = (int8_t) active_slot_;
    // The device's own save too, for a restore after the helper has gone.
    saved_abs_x_ = cur_abs_x_;
    saved_abs_y_ = cur_abs_y_;
    has_saved_abs_ = true;
    return true;
}

// mouse_abs_restore: straight from where the cursor is to where it was saved,
// with no trip to the corner, even without a way there.
bool EspidfBleKeyboard::pc_helper_restore_cursor_() {
    if (saved_pc_slot_ != (int8_t) active_slot_) return false;
    return pc_helper_move_(saved_pc_x_, saved_pc_y_, false) || pc_helper_move_(saved_pc_x_, saved_pc_y_, true);
}

// pc_click:<x>:<y>[:look][:<slot>][:<app>] — the PC's helper posts a click to the
// window at that spot, as window messages: the window on top there, or the named
// app's even when another covers it. No mouse report, so the cursor
// stays where it is, and no host needs to be active, as the click goes over the
// LAN. The helper is the given slot's, else the active host's, else the only one
// heard. Waits up to 3 s for its answer, so the steps after it follow the click.
void EspidfBleKeyboard::run_pc_click_(const std::string &args) {
    int32_t x = 0, y = 0;
    bool look = false;
    int want = -1;
    char app[PC_HELPER_APP_LEN + 1];
    if (!pc_helper_press_args(args.c_str(), x, y, look, want, app, sizeof(app))) {
        ESP_LOGW(TAG, "pc_click:%s: pc_click:<x>:<y>, then look, a host slot or an app's name if you like",
                 args.c_str());
        return;
    }
    if (pc_helper_fd_ < 0 || pc_helper_mutex_ == nullptr) {
        ESP_LOGW(TAG, "pc_click: the PC Helper's UDP port is not open; see the log at boot");
        return;
    }
    if (xSemaphoreTake(pc_helper_mutex_, pdMS_TO_TICKS(100)) != pdTRUE) {
        ESP_LOGW(TAG, "pc_click: the PC Helpers are busy; not clicked");
        return;
    }
    const uint32_t now = millis();
    int pick = -1, heard = 0, only = -1;
    for (int i = 0; i < MAX_PC_HELPERS; i++) {
        const PcHelper &e = pc_helpers_[i];
        if (e.slot < 0 || !heard_lately(e.heard_ms, now)) continue;
        heard++;
        only = i;
        if (e.slot == (want >= 0 ? want : (int) active_slot_)) pick = i;
    }
    if (pick < 0 && want < 0 && heard == 1) pick = only;
    bool off = false, sent = false;
    uint8_t slot = 0;
    uint32_t press = 0;
    if (pick >= 0 && !pc_helpers_[pick].presses) {
        off = true;
        slot = (uint8_t) pc_helpers_[pick].slot;
    } else if (pick >= 0) {
        const PcHelper &c = pc_helpers_[pick];
        slot = (uint8_t) c.slot;
        if (++pc_press_seq_ == 0) ++pc_press_seq_;
        press = pc_press_seq_;
        pc_press_slot_ = c.slot;
        pc_press_x_ = x;
        pc_press_y_ = y;
        // Signed as the helper's datagrams are, and echoing its latest counter:
        // a recorded click is turned away once the helper has sent anything newer.
        char msg[160];
        size_t len = pc_helper_press_body(msg, sizeof(msg) - 40, pc_helper_last_n_[slot], press, x, y, look, app);
        uint8_t mac[32];
        if (len != 0 && pc_hmac_sha256(pc_helper_key_, msg, len, mac)) {
            static const char HEX[] = "0123456789abcdef";
            memcpy(msg + len, ";h=", 3);
            len += 3;
            for (int i = 0; i < 16; i++) {
                msg[len++] = HEX[mac[i] >> 4];
                msg[len++] = HEX[mac[i] & 15];
            }
            sockaddr_in to{};
            to.sin_family = AF_INET;
            to.sin_port = c.port;
            to.sin_addr.s_addr = c.ip;
            sent = lwip_sendto(pc_helper_fd_, msg, len, 0, (const sockaddr *) &to, sizeof(to)) == (int) len;
        }
    }
    xSemaphoreGive(pc_helper_mutex_);
    if (pick < 0) {
        if (want >= 0)
            ESP_LOGW(TAG, "pc_click: no PC Helper heard for host slot %d in the last 10 s", want);
        else if (heard == 0)
            ESP_LOGW(TAG, "pc_click: no PC Helper heard in the last 10 s");
        else
            ESP_LOGW(TAG, "pc_click: %d PC Helpers heard, none for the active host; add the slot, pc_click:%d:%d:<slot>",
                     heard, (int) x, (int) y);
        return;
    }
    if (off) {
        ESP_LOGW(TAG, "pc_click: the PC Helper on slot %u doesn't take clicks; set $Clicks = $true in its "
                      "pc_helper.bat (one from this version on)", (unsigned) slot);
        return;
    }
    if (!sent) {
        ESP_LOGW(TAG, "pc_click: could not send the click to the PC Helper on slot %u", (unsigned) slot);
        return;
    }
    const uint32_t start = millis();
    while (millis() - start < 3000) {
        sleep_ms_(10);
        if (stopping_()) return;   // stop: reached the chain waiting here
        pc_helper_poll_();
        bool done = false;
        if (xSemaphoreTake(pc_helper_mutex_, pdMS_TO_TICKS(20)) == pdTRUE) {
            done = pc_press_done_ == press;
            xSemaphoreGive(pc_helper_mutex_);
        }
        if (done) return;
    }
    ESP_LOGW(TAG, "pc_click: no answer from the PC Helper on slot %u within 3 s", (unsigned) slot);
}

// /pc: every helper heard since boot, for the page. Built from the table under
// the lock rather than from a copy: this runs on the web task, whose stack has
// no room for four of them.
void EspidfBleKeyboard::append_pc_helper_json(std::string &json) {
    if (pc_helper_mutex_ == nullptr || xSemaphoreTake(pc_helper_mutex_, pdMS_TO_TICKS(100)) != pdTRUE) {
        json += "{\"port\":0,\"items\":[]}";
        return;
    }
    const uint32_t now = millis();
    json += "{\"port\":";
    json += std::to_string(pc_helper_fd_ >= 0 ? pc_helper_port_ : 0);
    json += ",\"active\":";
    json += std::to_string(active_slot_);
    json += ",\"items\":[";
    bool first = true;
    for (const auto &c : pc_helpers_) {
        if (c.slot < 0) continue;
        if (!first) json += ",";
        first = false;
        char ip[16];
        in_addr a;
        a.s_addr = c.ip;
        inet_ntoa_r(a, ip, sizeof(ip));
        json += "{\"slot\":" + std::to_string(c.slot) +
                ",\"age\":" + std::to_string(goto_max((int32_t) (now - c.heard_ms), 0)) +
                ",\"fresh\":" + (heard_lately(c.heard_ms, now) ? "true" : "false") + ",\"ip\":\"" + ip + "\"";
        if (c.has_cursor) json += ",\"cursor\":[" + std::to_string(c.cx) + "," + std::to_string(c.cy) + "]";
        json += ",\"monitors\":[";
        for (uint8_t i = 0; i < c.monitors; i++) {
            const auto &m = c.mon[i];
            if (i) json += ",";
            json += "[" + std::to_string(m.x) + "," + std::to_string(m.y) + "," + std::to_string(m.w) + "," +
                    std::to_string(m.h) + "," + (m.primary ? "1" : "0") + "]";
        }
        json += "]";
        if (c.volume >= 0) json += ",\"volume\":" + std::to_string(c.volume);
        if (c.mute >= 0) json += c.mute ? ",\"mute\":true" : ",\"mute\":false";
        if (c.cpu >= 0) json += ",\"cpu\":" + std::to_string(c.cpu);
        if (c.mem >= 0) json += ",\"mem\":" + std::to_string(c.mem);
        json += ",\"app\":\"";
        json += c.app;  // a-z, 0-9, . _ - by the time it is stored
        json += "\"";
        json += c.presses ? ",\"presses\":true" : ",\"presses\":false";
        if (c.slot == pc_press_slot_ && pc_press_text_[0]) {
            // Words and the what= characters only: nothing a JSON string must escape.
            json += ",\"press\":\"";
            json += pc_press_text_;
            json += "\",\"press_at\":[" + std::to_string(pc_press_x_) + "," + std::to_string(pc_press_y_) + "]";
        }
        json += "}";
    }
    xSemaphoreGive(pc_helper_mutex_);
    json += "]}";
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome

#endif  // USE_BLE_KB_PC_HELPER

#ifndef USE_BLE_KB_PC_HELPER
#include "esphome/core/log.h"

namespace esphome {
namespace espidf_ble_keyboard {

// Without pc_helper: the step still ends here, so it is never typed into a host.
void EspidfBleKeyboard::run_pc_click_(const std::string &args) {
    ESP_LOGW("espidf_ble_keyboard.pc", "pc_click:%s needs pc_helper: in the YAML", args.c_str());
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome
#endif  // !USE_BLE_KB_PC_HELPER
