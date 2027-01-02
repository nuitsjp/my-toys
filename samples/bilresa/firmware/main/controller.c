#include "controller.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_openthread_lock.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "psa/crypto.h"
#include "../../wire.h"

extern void bilresa_controller(void);

typedef struct {
    uint16_t length;
    uint8_t bytes[MAX_DATAGRAM];
} Datagram;

static TaskHandle_t task;
static QueueHandle_t incoming;
static SemaphoreHandle_t enrolled;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static const char *phase = "boot";
static char target[34];
static uint8_t public_key[65];
static uint8_t *enrollment;
static size_t enrollment_capacity;
static size_t enrollment_length;
static uint32_t detail, reports, history, events, retries, last_error;
static int64_t live_since_ms, last_report_ms;
static uint16_t product;
static uint8_t requested_group, active_group;

static void run(void *unused)
{
    task = xTaskGetCurrentTaskHandle();
    bilresa_controller();
    // Keep diagnostics available even on invalid provisioning data.
    vTaskSuspend(NULL);
}

void controller_start(void)
{
    ESP_ERROR_CHECK(psa_crypto_init() == PSA_SUCCESS ? ESP_OK : ESP_FAIL);
    enrolled = xSemaphoreCreateBinary();
    incoming = xQueueCreate(4, sizeof(Datagram));
    ESP_ERROR_CHECK(enrolled && incoming ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(run, "matter", 65536, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}

void matter_enter(void) { portENTER_CRITICAL(&lock); }
void matter_leave(void) { portEXIT_CRITICAL(&lock); }
void matter_notify(void) { xTaskNotifyGive(task); }
void matter_wait(uint32_t micros)
{
    const uint32_t tick_us = 1000000 / configTICK_RATE_HZ;
    ulTaskNotifyTake(pdTRUE, (micros + tick_us - 1) / tick_us);
}

bool matter_random(uint8_t *out, size_t length)
{
    return psa_generate_random(out, length) == PSA_SUCCESS;
}

size_t matter_load(const char *key, uint8_t *buf, size_t capacity)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open("bilresa", NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return 0;
    if (err != ESP_OK) return SIZE_MAX;
    err = nvs_get_blob(handle, key, buf, &capacity);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return 0;
    return err == ESP_OK ? capacity : SIZE_MAX;
}

// The controller task waits here only on the first installation. The USB
// command writes to the supplied buffer once and transfers ownership back.
size_t matter_enroll(const uint8_t *key, uint8_t *buf, size_t capacity)
{
    esp_openthread_lock_acquire(portMAX_DELAY);
    memcpy(public_key, key, sizeof(public_key));
    enrollment = buf;
    enrollment_capacity = capacity;
    phase = "empty";
    esp_openthread_lock_release();
    xSemaphoreTake(enrolled, portMAX_DELAY);
    return enrollment_length;
}

bool matter_save(const char *key, const uint8_t *buf, size_t length)
{
    nvs_handle_t handle;
    if (nvs_open("bilresa", NVS_READWRITE, &handle) != ESP_OK) return false;
    esp_err_t err = length ? nvs_set_blob(handle, key, buf, length) : nvs_erase_key(handle, key);
    if (!length && err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err == ESP_OK;
}

void matter_target(uint64_t fabric, uint64_t node)
{
    esp_openthread_lock_acquire(portMAX_DELAY);
    snprintf(target, sizeof(target), "%016" PRIx64 "-%016" PRIx64, fabric, node);
    esp_openthread_lock_release();
}

const char *controller_service(void) { return target[0] ? target : NULL; }
bool controller_setup_allowed(void) { return enrollment != NULL; }

void controller_packet(const uint8_t *payload, size_t length)
{
    static Datagram packet;
    packet.length = length;
    memcpy(packet.bytes, payload, length);
    if (xQueueSend(incoming, &packet, 0) == pdTRUE) matter_notify();
}

bool matter_pending(void) { return uxQueueMessagesWaiting(incoming) != 0; }

size_t matter_receive(uint8_t *buf, size_t capacity)
{
    Datagram packet;
    if (xQueueReceive(incoming, &packet, 0) != pdTRUE || packet.length > capacity) return 0;
    memcpy(buf, packet.bytes, packet.length);
    return packet.length;
}

uint8_t matter_group(void)
{
    esp_openthread_lock_acquire(portMAX_DELAY);
    uint8_t group = requested_group;
    esp_openthread_lock_release();
    return group;
}

void matter_state(const char *name, uint32_t code)
{
    esp_openthread_lock_acquire(portMAX_DELAY);
    phase = name;
    detail = code;
    live_since_ms = strcmp(name, "live") == 0 ? esp_timer_get_time() / 1000 : 0;
    if (strcmp(name, "subscribe") == 0) active_group = (uint8_t)code;
    if (strcmp(name, "retry") == 0) {
        ++retries;
        last_error = code;
        xQueueReset(incoming);
    }
    esp_openthread_lock_release();
}

void matter_report(uint16_t product_id, uint32_t old_events)
{
    esp_openthread_lock_acquire(portMAX_DELAY);
    ++reports;
    last_report_ms = esp_timer_get_time() / 1000;
    history += old_events;
    if (product_id) product = product_id;
    esp_openthread_lock_release();
}

void matter_event(uint16_t endpoint, uint32_t event, uint64_t number, uint8_t count)
{
    static const char *names[] = {"switchLatched", "initialPress", "longPress", "shortRelease",
                                  "longRelease", "multiPressOngoing", "multiPressComplete"};
    if (event >= sizeof(names) / sizeof(names[0])) return;
    char line[96];
    snprintf(line, sizeof(line), "\nEVENT %u %s %" PRIu64 " %u\n", endpoint, names[event], number, count);
    esp_openthread_lock_acquire(portMAX_DELAY);
    ++events;
    if (active_group == requested_group) controller_write(line);
    esp_openthread_lock_release();
}

void controller_status(char *buf, size_t capacity)
{
    // Reflect a pending group change even before the async task wakes up.
    bool changing = active_group != requested_group && strcmp(phase, "live") == 0;
    snprintf(buf, capacity, "%s %u %" PRIu32 " %u %" PRIu32 " %" PRIu32 " %" PRIu32
             " %" PRIu32 " %" PRIu32 " %u %u %" PRIi64 " %" PRIi64,
             changing ? "subscribe" : phase, changing ? requested_group : active_group,
             changing ? requested_group : detail, product, reports, history, events, retries, last_error,
             task ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0,
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),
             changing ? 0 : live_since_ms, last_report_ms);
}

bool controller_command(const char *line)
{
    if (enrollment && strcmp(line, "KEY") == 0) {
        char reply[140] = "\nKEY ";
        encode_hex(reply + 5, public_key, sizeof(public_key));
        strcat(reply, "\n");
        controller_write(reply);
    } else if (enrollment && strncmp(line, "SETUP ", 6) == 0) {
        enrollment_length = decode_hex(enrollment, enrollment_capacity, line + 6);
        if (enrollment_length >= 46) {
            enrollment = NULL;
            phase = "installing";
            xSemaphoreGive(enrolled);
        }
    } else if (target[0] && strncmp(line, "GROUP ", 6) == 0 && line[6] >= '0' && line[6] <= '3' && !line[7]) {
        requested_group = line[6] - '0';
    } else {
        return false;
    }
    return true;
}
