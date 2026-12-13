/*
 * bagel_indicator：XIAO の 3 色 LED で、いまの接続先（PC）とモード（土台のレイヤー）を出す。左手（central）だけで動く。
 *
 *   - 接続先（Bluetooth のプロファイル）が変わったら、その PC の土台のレイヤーに切り替える（profile-layers）。
 *     電源を入れたときも、覚えている接続先に合わせて切り替える（ZMK は電源を入れると最初のレイヤーに戻るため）。
 *     同じ接続先のまま「つながった・切れた」だけのときは切り替えない（GAME のまま使えるように）。
 *   - LED は、接続先の色で点ける（profile-colors）。GAME など overlay-layers のレイヤーが有効で、
 *     今の接続先の土台より上にあるときは、その色にする（overlay-colors）。
 *     Lower・Raise などを押している間も色は変えない。
 *   - どこにもつながっていないときは点滅する。
 *   - 明るさは PWM で下げる（CONFIG_BAGEL_INDICATOR_BRIGHTNESS、%）。
 *   - 深く眠ったら消す。CONFIG_BAGEL_INDICATOR_OFF_WHEN_IDLE なら、しばらく押さないときも消す。
 *
 * 設定はキーマップ（config/bagel.keymap）の bagel_indicator、LED は boards/shields/bagel_indicator。
 */

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/led.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/logging/log.h>

#include <zmk/ble.h>
#include <zmk/endpoints.h>
#include <zmk/event_manager.h>
#include <zmk/events/activity_state_changed.h>
#include <zmk/events/ble_active_profile_changed.h>
#include <zmk/events/endpoint_changed.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/keymap.h>

LOG_MODULE_REGISTER(bagel_indicator, CONFIG_ZMK_LOG_LEVEL);

BUILD_ASSERT(DT_HAS_COMPAT_STATUS_OKAY(bagel_indicator),
             "キーマップに compatible = \"bagel,indicator\" のノードがない");
BUILD_ASSERT(DT_NODE_EXISTS(DT_NODELABEL(bagel_leds)),
             "bagel_leds がない（build.yaml の左手の shield に bagel_indicator を足す）");

#define IND_NODE DT_COMPAT_GET_ANY_STATUS_OKAY(bagel_indicator)

static const uint8_t profile_layers[] = DT_PROP(IND_NODE, profile_layers);
static const uint8_t profile_colors[] = DT_PROP(IND_NODE, profile_colors);
static const uint8_t overlay_layers[] = DT_PROP(IND_NODE, overlay_layers);
static const uint8_t overlay_colors[] = DT_PROP(IND_NODE, overlay_colors);
BUILD_ASSERT(ARRAY_SIZE(overlay_layers) == ARRAY_SIZE(overlay_colors),
             "overlay-layers と overlay-colors の数が合わない");

#define COLOR_WHITE 7

static const struct device *const leds = DEVICE_DT_GET(DT_NODELABEL(bagel_leds));

static bool ready;            // LED が使えるか（初期化が済んだか）
static int last_profile = -1; // 最後にレイヤーを合わせた接続先
static bool lit = true;       // false：眠っている・消している
static bool blink_on = true;  // 点滅中の、点いている側か
static int pending_profile = -1;

static void update_work_handler(struct k_work *work);
static void profile_work_handler(struct k_work *work);
// 起動の途中でイベントが来ても使えるよう、コンパイル時に用意しておく
static K_WORK_DELAYABLE_DEFINE(update_work, update_work_handler);
static K_WORK_DEFINE(profile_work, profile_work_handler);

// 今の色：接続先の色。overlay-layers のレイヤーが接続先の土台より上で有効なら、その色
static uint8_t current_color(void) {
    int profile = zmk_ble_active_profile_index();
    uint8_t color = profile < (int)ARRAY_SIZE(profile_colors) ? profile_colors[profile] : COLOR_WHITE;
    int floor = profile < (int)ARRAY_SIZE(profile_layers) ? profile_layers[profile] : -1;
    int best = -1;
    for (size_t i = 0; i < ARRAY_SIZE(overlay_layers); i++) {
        zmk_keymap_layer_id_t id = zmk_keymap_layer_index_to_id(overlay_layers[i]);
        if (id == ZMK_KEYMAP_LAYER_ID_INVAL || !zmk_keymap_layer_active(id)) {
            continue;
        }
        if ((int)overlay_layers[i] > floor && (int)overlay_layers[i] > best) {
            best = overlay_layers[i];
            color = overlay_colors[i];
        }
    }
    return color;
}

static void set_color(uint8_t color) {
    for (uint32_t ch = 0; ch < 3; ch++) {
        uint8_t level = (color & BIT(ch)) ? CONFIG_BAGEL_INDICATOR_BRIGHTNESS : 0;
        int err = led_set_brightness(leds, ch, level);
        if (err) {
            LOG_ERR("led_set_brightness(%d) failed: %d", ch, err);
        }
    }
}

static void update_work_handler(struct k_work *work) {
    if (!ready) {
        return;
    }
    if (!lit) {
        set_color(0);
        return;
    }
    if (zmk_endpoint_is_connected()) {
        blink_on = true;
        set_color(current_color());
        return;
    }
    // どこにもつながっていない：点滅させる
    set_color(blink_on ? current_color() : 0);
    blink_on = !blink_on;
    k_work_reschedule(&update_work, K_MSEC(CONFIG_BAGEL_INDICATOR_BLINK_MS));
}

static void request_update(void) { k_work_reschedule(&update_work, K_NO_WAIT); }

// 接続先に合わせて土台のレイヤーを切り替える（イベントの中から直接レイヤーを変えないよう、work で行う）
static void profile_work_handler(struct k_work *work) {
    int index = pending_profile;
    if (index < 0 || index == last_profile) {
        return;
    }
    last_profile = index;
    if (index >= (int)ARRAY_SIZE(profile_layers)) {
        LOG_INF("profile %d: no base layer assigned", index);
        request_update();
        return;
    }
    zmk_keymap_layer_id_t id = zmk_keymap_layer_index_to_id(profile_layers[index]);
    if (id == ZMK_KEYMAP_LAYER_ID_INVAL) {
        LOG_ERR("profile %d: layer %d does not exist", index, profile_layers[index]);
        return;
    }
    LOG_INF("profile %d -> base layer %d", index, profile_layers[index]);
    zmk_keymap_layer_to(id, false);
    request_update();
}

static void request_profile(int index) {
    pending_profile = index;
    k_work_submit(&profile_work);
}

static int bagel_indicator_listener(const zmk_event_t *eh) {
    const struct zmk_ble_active_profile_changed *profile = as_zmk_ble_active_profile_changed(eh);
    if (profile) {
        request_profile(profile->index);
        request_update(); // つながった・切れたで点滅が変わる
        return ZMK_EV_EVENT_BUBBLE;
    }

    const struct zmk_activity_state_changed *activity = as_zmk_activity_state_changed(eh);
    if (activity) {
        switch (activity->state) {
        case ZMK_ACTIVITY_ACTIVE:
            lit = true;
            break;
        case ZMK_ACTIVITY_IDLE:
            lit = !IS_ENABLED(CONFIG_BAGEL_INDICATOR_OFF_WHEN_IDLE);
            break;
        case ZMK_ACTIVITY_SLEEP:
            lit = false;
            break;
        }
        request_update();
        return ZMK_EV_EVENT_BUBBLE;
    }

    // レイヤーや USB / Bluetooth の切り替え
    request_update();
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(bagel_indicator, bagel_indicator_listener);
ZMK_SUBSCRIPTION(bagel_indicator, zmk_ble_active_profile_changed);
ZMK_SUBSCRIPTION(bagel_indicator, zmk_activity_state_changed);
ZMK_SUBSCRIPTION(bagel_indicator, zmk_layer_state_changed);
ZMK_SUBSCRIPTION(bagel_indicator, zmk_endpoint_changed);

// 電源を入れたとき：保存してある接続先を読み終わってから、その PC のレイヤーに合わせる
static int bagel_indicator_settings_commit(void) {
    request_profile(zmk_ble_active_profile_index());
    return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(bagel_indicator, "bagel_indicator", NULL, NULL,
                               bagel_indicator_settings_commit, NULL);

static int bagel_indicator_init(void) {
    if (!device_is_ready(leds)) {
        LOG_ERR("LED device not ready");
        return -ENODEV;
    }
    ready = true;
    request_update();
    return 0;
}

SYS_INIT(bagel_indicator_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
