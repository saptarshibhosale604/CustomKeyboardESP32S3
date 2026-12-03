#include "hid_transport.h"
#include "hid_report_desc.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_hid_common.h"
#include "esp_hidd.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#include "esp_gatt_defs.h"

#ifdef HID_USAGE_CONSUMER_CONTROL
#undef HID_USAGE_CONSUMER_CONTROL
#endif

#include "tusb.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include <string.h>

// Exported by ESP-IDF's esp_hid component; kept explicit because some IDF
// releases gate the declaration in esp_hidd_gatts.h behind a legacy Kconfig symbol.
extern void esp_hidd_gatts_event_handler(esp_gatts_cb_event_t event,
                                         esp_gatt_if_t gatts_if,
                                         esp_ble_gatts_cb_param_t *param);

static const char *TAG = "hid_transport";

static const uint8_t k_report_id[] = {
    [HID_CH_KEYBOARD] = HID_REPORT_ID_KEYBOARD,
    [HID_CH_MOUSE]    = HID_REPORT_ID_MOUSE,
    [HID_CH_MEDIA]    = HID_REPORT_ID_MEDIA,
};
static const uint8_t k_report_len[] = {
    [HID_CH_KEYBOARD] = 8,
    [HID_CH_MOUSE]    = 5,
    [HID_CH_MEDIA]    = 2,
};

static esp_hidd_dev_t *s_ble_hid_dev;
static QueueHandle_t s_ble_tx_queue;
static bool s_ble_adv_data_ready;
static bool s_ble_hid_started;

typedef struct {
    uint8_t report_id;
    uint8_t len;
    uint8_t data[8];
} ble_tx_report_t;

static esp_hid_raw_report_map_t s_ble_report_maps[] = {
    { .data = hid_report_descriptor, .len = HID_REPORT_DESCRIPTOR_LEN },
};

static const esp_hid_device_config_t s_ble_hid_config = {
    .vendor_id = 0x303A,
    .product_id = 0x4004,
    .version = 0x0100,
    .device_name = "CustomKeyboard",
    .manufacturer_name = "CustomKeyboard",
    .serial_number = "CKB-ESP32S3",
    .report_maps = s_ble_report_maps,
    .report_maps_len = 1,
};

static esp_ble_adv_data_t s_adv_data = {
    .set_scan_rsp = false,
    .include_name = true,
    .include_txpower = false,         // legacy (BLE 4.2) advertising is capped at 31 bytes total;
    .min_interval = 0,                 // dropping TX power + the preferred-connection-interval field
    .max_interval = 0,                 // (0 = none advertised) brings this under the limit. The
                                        // central still negotiates its own connection interval
                                        // without this hint.
    .appearance = ESP_HID_APPEARANCE_KEYBOARD,
    .manufacturer_len = 0,
    .p_manufacturer_data = NULL,
    .service_data_len = 0,
    .p_service_data = NULL,
    // esp_ble_adv_data_t.service_uuid_len/p_service_uuid is validated by Bluedroid as a list of
    // 128-bit UUIDs (length must be a multiple of 16); it cannot carry the HID service's 16-bit
    // UUID (0x1812) and passing 2 here makes esp_ble_gap_config_adv_data() fail ESP_ERR_INVALID_ARG.
    // The HID service is still fully discoverable via GATT service discovery once connected.
    .service_uuid_len = 0,
    .p_service_uuid = NULL,
    .flag = ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT,
};

static esp_ble_adv_params_t s_adv_params = {
    .adv_int_min = 0x20,
    .adv_int_max = 0x30,
    .adv_type = ADV_TYPE_IND,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .channel_map = ADV_CHNL_ALL,
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};

static void ble_start_advertising_if_ready(void)
{
    if (s_ble_adv_data_ready && s_ble_hid_started) {
        esp_err_t err = esp_ble_gap_start_advertising(&s_adv_params);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "BLE advertising start failed: %s", esp_err_to_name(err));
        }
    }
}

static void ble_gap_event_cb(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_GAP_BLE_ADV_DATA_SET_COMPLETE_EVT:
        s_ble_adv_data_ready = true;
        ble_start_advertising_if_ready();
        break;
    case ESP_GAP_BLE_SEC_REQ_EVT:
        ESP_LOGI(TAG, "BLE security request; accepting pairing");
        esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr, true);
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT:
        if (param->ble_security.auth_cmpl.success) {
            ESP_LOGI(TAG, "BLE pairing/bonding completed");
        } else {
            ESP_LOGW(TAG, "BLE pairing failed: 0x%02X", param->ble_security.auth_cmpl.fail_reason);
        }
        break;
    default:
        break;
    }
}

static void ble_hid_event_cb(void *handler_args, esp_event_base_t base, int32_t id, void *event_data)
{
    (void)handler_args;
    (void)base;
    esp_hidd_event_data_t *event = (esp_hidd_event_data_t *)event_data;
    (void)event;
    switch ((esp_hidd_event_t)id) {
    case ESP_HIDD_START_EVENT:
        ESP_LOGI(TAG, "BLE HID service started; advertising as CustomKeyboard");
        s_ble_hid_started = true;
        ble_start_advertising_if_ready();
        break;
    case ESP_HIDD_CONNECT_EVENT:
        ESP_LOGI(TAG, "BLE HID host connected");
        break;
    case ESP_HIDD_DISCONNECT_EVENT:
        ESP_LOGI(TAG, "BLE HID host disconnected; clearing queued reports and restarting advertising");
        if (s_ble_tx_queue) xQueueReset(s_ble_tx_queue);
        esp_ble_gap_start_advertising(&s_adv_params);
        break;
    case ESP_HIDD_PROTOCOL_MODE_EVENT:
        ESP_LOGI(TAG, "BLE HID protocol mode: %s", event->protocol_mode.protocol_mode ? "report" : "boot");
        break;
    case ESP_HIDD_OUTPUT_EVENT:
        // Host LED state (Caps/Num/Scroll Lock); retained for a future LED implementation.
        ESP_LOGD(TAG, "BLE HID output report id=%u len=%u", event->output.report_id, event->output.length);
        break;
    default:
        break;
    }
}

static void ble_tx_task(void *arg)
{
    (void)arg;
    ble_tx_report_t item;
    for (;;) {
        if (xQueueReceive(s_ble_tx_queue, &item, portMAX_DELAY) != pdTRUE) continue;
        if (!s_ble_hid_dev || !esp_hidd_dev_connected(s_ble_hid_dev)) continue;

        // esp_hidd_dev_input_set waits for the GATT send confirmation in the
        // Bluedroid implementation. Keep that wait off the matrix/engine task.
        esp_err_t err = esp_hidd_dev_input_set(s_ble_hid_dev, 0, item.report_id, item.data, item.len);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "BLE report %u send failed: %s", item.report_id, esp_err_to_name(err));
        }
    }
}

bool hid_transport_init_ble(void)
{
    esp_err_t err;
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();

    err = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Classic BT memory release failed: %s", esp_err_to_name(err));
        return false;
    }
    err = esp_bt_controller_init(&bt_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "BT controller init failed: %s", esp_err_to_name(err));
        return false;
    }
    err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "BT controller enable failed: %s", esp_err_to_name(err));
        return false;
    }
    err = esp_bluedroid_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Bluedroid init failed: %s", esp_err_to_name(err));
        return false;
    }
    err = esp_bluedroid_enable();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Bluedroid enable failed: %s", esp_err_to_name(err));
        return false;
    }
    ESP_ERROR_CHECK(esp_ble_gap_register_callback(ble_gap_event_cb));
    ESP_ERROR_CHECK(esp_ble_gatts_register_callback(esp_hidd_gatts_event_handler));
    ESP_ERROR_CHECK(esp_ble_gap_set_device_name(s_ble_hid_config.device_name));

    // Just Works pairing with bonding: the keyboard has no display or input for a passkey.
    uint8_t auth_req = ESP_LE_AUTH_BOND;
    uint8_t iocap = ESP_IO_CAP_NONE;
    uint8_t key_size = 16;
    uint8_t init_key = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    uint8_t rsp_key = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth_req, sizeof(auth_req)));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &iocap, sizeof(iocap)));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &key_size, sizeof(key_size)));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &init_key, sizeof(init_key)));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &rsp_key, sizeof(rsp_key)));
    ESP_ERROR_CHECK(esp_ble_gap_config_adv_data(&s_adv_data));

    err = esp_hidd_dev_init(&s_ble_hid_config, ESP_HID_TRANSPORT_BLE, ble_hid_event_cb, &s_ble_hid_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "BLE HID device init failed: %s", esp_err_to_name(err));
        return false;
    }
    ESP_ERROR_CHECK(esp_hidd_dev_battery_set(s_ble_hid_dev, 100));
    s_ble_tx_queue = xQueueCreate(128, sizeof(ble_tx_report_t));
    if (!s_ble_tx_queue) {
        ESP_LOGE(TAG, "BLE TX queue creation failed");
        return false;
    }
    if (xTaskCreate(ble_tx_task, "ble_hid_tx", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "BLE TX task creation failed");
        vQueueDelete(s_ble_tx_queue);
        s_ble_tx_queue = NULL;
        return false;
    }
    ESP_LOGI(TAG, "BLE HID transport initialised; waiting for host pairing");
    return true;
}

hid_send_result_t hid_try_send(hid_channel_t ch, const uint8_t *report, uint8_t len)
{
    if (ch > HID_CH_MEDIA || report == NULL || len != k_report_len[ch]) {
        return HID_SEND_ERROR;
    }
    if (s_ble_hid_dev != NULL) {
        if (!esp_hidd_dev_connected(s_ble_hid_dev)) return HID_SEND_NOT_MOUNTED;
        if (!s_ble_tx_queue) return HID_SEND_ERROR;
        ble_tx_report_t item = { .report_id = k_report_id[ch], .len = len };
        memcpy(item.data, report, len);
        return xQueueSend(s_ble_tx_queue, &item, 0) == pdTRUE ? HID_SEND_OK : HID_SEND_BUSY;
    }
    if (!tud_mounted()) {
        return HID_SEND_NOT_MOUNTED;
    }
    if (!tud_hid_ready()) {
        return HID_SEND_BUSY;
    }
    return tud_hid_report(k_report_id[ch], report, len) ? HID_SEND_OK : HID_SEND_BUSY;
}

bool hid_send(hid_channel_t ch, const uint8_t *report, uint8_t len, uint32_t timeout_ms)
{
    TickType_t start = xTaskGetTickCount();
    for (;;) {
        hid_send_result_t result = hid_try_send(ch, report, len);
        if (result == HID_SEND_OK) return true;
        if (result == HID_SEND_NOT_MOUNTED || result == HID_SEND_ERROR) return false;
        if ((xTaskGetTickCount() - start) >= pdMS_TO_TICKS(timeout_ms)) return false;
        vTaskDelay(1);
    }
}

bool hid_keyboard_tap(uint8_t modifiers, uint8_t keycode)
{
    uint8_t down[8] = { modifiers, 0, keycode, 0, 0, 0, 0, 0 };
    uint8_t up[8] = { 0 };
    if (!hid_send(HID_CH_KEYBOARD, down, sizeof down, 50)) return false;
    vTaskDelay(pdMS_TO_TICKS(20));
    return hid_send(HID_CH_KEYBOARD, up, sizeof up, 50);
}
