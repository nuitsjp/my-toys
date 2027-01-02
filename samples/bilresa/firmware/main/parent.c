#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "driver/usb_serial_jtag.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_openthread.h"
#include "esp_openthread_lock.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_eventfd.h"
#include "nvs_flash.h"
#include <openthread/border_router.h>
#include <openthread/dataset_ftd.h>
#include <openthread/link.h>
#include <openthread/srp_server.h>
#include <openthread/thread_ftd.h>
#include <openthread/udp.h>

#include "../../wire.h"
#include "controller.h"

static otUdpSocket socket_ot;
static otNetifAddress endpoint;
static uint32_t boot_id;
static int64_t host_until;
static char tx[MAX_LINE];
static uint8_t packet[MAX_DATAGRAM];

// All OpenThread and transmit operations run under the same OpenThread lock.
// A sleeping or disconnected PC must never stop the parent's radio task.
static void write_usb(const char *line)
{
    usb_serial_jtag_write_bytes(line, strlen(line), 0);
}

void controller_write(const char *line)
{
    if (esp_timer_get_time() <= host_until) write_usb(line);
}

static void write_hex(const char *prefix, const uint8_t *bytes, size_t length)
{
    size_t n = strlen(prefix);
    memcpy(tx, prefix, n);
    encode_hex(tx + n, bytes, length);
    tx[n + 2 * length] = '\n';
    usb_serial_jtag_write_bytes(tx, n + 2 * length + 1, 0);
}

// Resolve the live registration, including address changes under the same name.
static const char *find_remote(otInstance *ot, otMessageInfo *dest)
{
    if (otSrpServerGetState(ot) != OT_SRP_SERVER_STATE_RUNNING) return NULL;
    for (const otSrpServerHost *h = otSrpServerGetNextHost(ot, NULL); h; h = otSrpServerGetNextHost(ot, h)) {
        if (otSrpServerHostIsDeleted(h)) continue;
        uint8_t count;
        const otIp6Address *ips = otSrpServerHostGetAddresses(h, &count);
        if (!count) continue;
        for (const otSrpServerService *s = otSrpServerHostGetNextService(h, NULL); s;
             s = otSrpServerHostGetNextService(h, s)) {
            if (otSrpServerServiceIsDeleted(s) ||
                !otSrpServerServiceMatchesServiceName(s, "_matter._tcp.default.service.arpa.")) continue;
            const char *label = otSrpServerServiceGetInstanceLabel(s);
            if (strlen(label) != 33 || label[16] != '-' ||
                strspn(label, "0123456789abcdefABCDEF-") != 33) continue;
            if (controller_service() && strcasecmp(controller_service(), label) != 0) continue;
            dest->mPeerAddr = ips[0];
            dest->mPeerPort = otSrpServerServiceGetPort(s);
            for (int j = 0; j < count; ++j) {
                if (memcmp(&ips[j], &endpoint.mAddress, 8) != 0) continue;
                dest->mPeerAddr = ips[j];
                dest->mSockAddr = endpoint.mAddress;
                break;
            }
            return label;
        }
    }
    return NULL;
}

// During startup SRP may still be registering an already known peer.
// The saved route is only a destination hint. CASE authenticates each boot.
typedef struct {
    char label[34];
    otIp6Address address;
    uint16_t port;
} Route;

static Route saved;
static bool renewing;

static bool child_has_address(otInstance *ot, uint16_t index, const otIp6Address *address)
{
    otChildIp6AddressIterator it = OT_CHILD_IP6_ADDRESS_ITERATOR_INIT;
    otIp6Address ip;
    while (otThreadGetChildNextIp6Address(ot, index, &it, &ip) == OT_ERROR_NONE) {
        if (otIp6IsAddressEqual(&ip, address)) return true;
    }
    return false;
}

static bool locate(otInstance *ot, otMessageInfo *dest, bool prepare)
{
    const char *target = controller_service();
    bool registered = find_remote(ot, dest) != NULL;
    if (!target) return registered; // BLE commissioning
    if (registered) {
        renewing = false;
    } else if (!renewing || !saved.port || memcmp(saved.label, target, sizeof(saved.label))) {
        return false;
    }

    for (int i = 0; i < otThreadGetMaxAllowedChildren(ot); ++i) {
        otChildInfo child;
        if (otThreadGetChildInfoByIndex(ot, i, &child) != OT_ERROR_NONE) continue;
        if (child.mIsStateRestoring) {
            // The first poll starts CASE preparation while Thread restores
            // the child. Transmit and receive never use this provisional path.
            if (!prepare || registered || !otLinkGetCounters(ot)->mRxDataPoll) continue;
        } else {
            if (registered) return true;
            if (!child_has_address(ot, i, &saved.address)) continue;
        }
        dest->mPeerAddr = saved.address;
        dest->mPeerPort = saved.port;
        dest->mSockAddr = endpoint.mAddress;
        return true;
    }
    return false;
}

// Called by the controller only after CASE authenticated this address.
bool matter_confirm(const uint8_t *address, uint16_t port)
{
    Route route = {.port = port};
    memcpy(route.address.mFields.m8, address, 16);
    memcpy(route.label, controller_service(), sizeof(route.label));
    if (memcmp(&route.address, &endpoint.mAddress, 8) || !memcmp(&route, &saved, sizeof(saved))) return true;
    if (!matter_save("route-v1", (const uint8_t *)&route, sizeof(route))) return false;
    esp_openthread_lock_acquire(portMAX_DELAY);
    saved = route;
    esp_openthread_lock_release();
    return true;
}

static void receive_udp(void *context, otMessage *message, const otMessageInfo *from)
{
    otMessageInfo dest = {0};
    if (!locate(context, &dest, false) ||
        from->mPeerPort != dest.mPeerPort || !otIp6IsAddressEqual(&from->mPeerAddr, &dest.mPeerAddr)) return;
    uint16_t offset = otMessageGetOffset(message);
    uint16_t n = otMessageGetLength(message) - offset;
    if (!n || n > sizeof(packet) || otMessageRead(message, offset, packet, n) != n) return;
    if (controller_service())
        controller_packet(packet, n);
    else if (controller_setup_allowed() && esp_timer_get_time() <= host_until)
        write_hex("\nUDP ", packet, n);
}

static bool send_udp(otInstance *ot, const otMessageInfo *dest, const uint8_t *payload, size_t n)
{
    if (!n || n > MAX_DATAGRAM) return false;
    otMessage *message = otUdpNewMessage(ot, NULL);
    if (!message) return false;
    if (otMessageAppend(message, payload, n) != OT_ERROR_NONE ||
        otUdpSend(ot, &socket_ot, message, dest) != OT_ERROR_NONE) {
        otMessageFree(message);
        return false;
    }
    return true;
}

// The controller task owns the address passed by rs-matter. Check it and
// enqueue the datagram under the same OT lock, even if SRP just changed.
int matter_send(const uint8_t *address, uint16_t port, const uint8_t *payload, size_t length)
{
    esp_openthread_lock_acquire(portMAX_DELAY);
    otInstance *ot = esp_openthread_get_instance();
    otMessageInfo dest = {0};
    int result = 0; // Still waiting for the parent's child table.
    if (locate(ot, &dest, false)) {
        bool same = dest.mPeerPort == port && !memcmp(dest.mPeerAddr.mFields.m8, address, 16);
        result = same && send_udp(ot, &dest, payload, length) ? 1 : -1;
    }
    esp_openthread_lock_release();
    return result;
}

uint16_t matter_remote(uint8_t *address)
{
    esp_openthread_lock_acquire(portMAX_DELAY);
    otMessageInfo dest = {0};
    bool found = locate(esp_openthread_get_instance(), &dest, true);
    if (found) memcpy(address, dest.mPeerAddr.mFields.m8, 16);
    esp_openthread_lock_release();
    return found ? dest.mPeerPort : 0;
}

static void start_thread(otInstance *ot)
{
    ESP_ERROR_CHECK(otIp6SetEnabled(ot, true));
    ESP_ERROR_CHECK(otSrpServerEnableFastStartMode(ot));
    ESP_ERROR_CHECK(otThreadSetEnabled(ot, true));
    // Isolated two-device experiment: no other router can restore our partition.
    ESP_ERROR_CHECK(otThreadBecomeLeader(ot));

    otBorderRouterConfig prefix = {0};
    ESP_ERROR_CHECK(otIp6PrefixFromString("fd4a:31ef:1983:55::/64", &prefix.mPrefix));
    prefix.mOnMesh = prefix.mStable = prefix.mSlaac = prefix.mPreferred = true;
    ESP_ERROR_CHECK(otBorderRouterAddOnMeshPrefix(ot, &prefix));
    ESP_ERROR_CHECK(otBorderRouterRegister(ot));
    ESP_ERROR_CHECK(otIp6AddressFromString("fd4a:31ef:1983:55::8", &endpoint.mAddress));
    endpoint.mPrefixLength = 64;
    endpoint.mValid = endpoint.mPreferred = true;
    ESP_ERROR_CHECK(otIp6AddUnicastAddress(ot, &endpoint));
    otSockAddr local = {.mPort = 53142};
    ESP_ERROR_CHECK(otUdpOpen(ot, &socket_ot, receive_udp, ot));
    ESP_ERROR_CHECK(otUdpBind(ot, &socket_ot, &local, OT_NETIF_THREAD_INTERNAL));
    renewing = matter_load("route-v1", (uint8_t *)&saved, sizeof(saved)) == sizeof(saved);
    controller_start();
}

static void report(otInstance *ot)
{
    int children = 0;
    uint32_t age = UINT32_MAX;
    for (int i = 0; i < otThreadGetMaxAllowedChildren(ot); ++i) {
        otChildInfo child;
        if (otThreadGetChildInfoByIndex(ot, i, &child) != OT_ERROR_NONE || child.mIsStateRestoring) continue;
        ++children;
        if (child.mAge < age) age = child.mAge;
    }
    otMessageInfo dest = {0};
    const char *service = find_remote(ot, &dest);
    char network[17] = "-";
    if (otDatasetIsCommissioned(ot)) encode_hex(network, otThreadGetExtendedPanId(ot)->m8, 8);
    int64_t now = esp_timer_get_time();
    host_until = now + 3000000;
    char status[180];
    controller_status(status, sizeof(status));
    snprintf(tx, sizeof(tx), "\nPARENT %" PRIi64 " %08" PRIx32 " %d %s %d %" PRIu32 " %d %s %s %s\n",
             now / 1000, boot_id, (int)esp_reset_reason(), otThreadDeviceRoleToString(otThreadGetDeviceRole(ot)),
             children, children ? age : 0, otSrpServerGetState(ot) == OT_SRP_SERVER_STATE_RUNNING,
             service ? service : "-", network, status);
    write_usb(tx);
}

static void command(otInstance *ot, const char *line)
{
    if (strcmp(line, "STATUS") == 0) {
        report(ot);
    } else if (otDatasetIsCommissioned(ot)) {
        if (controller_setup_allowed() && strncmp(line, "UDP ", 4) == 0) {
            otMessageInfo dest = {0};
            if (!find_remote(ot, &dest) || !send_udp(ot, &dest, packet, decode_hex(packet, sizeof(packet), line + 4)))
                write_usb("\nSEND_ERROR\n");
        } else {
            controller_command(line);
        }
    } else {
        otOperationalDatasetTlvs tlvs = {0};
        if (strcmp(line, "NEW") == 0) {
            // Only hand out an unused candidate. Windows must save it before INSTALL.
            otOperationalDataset candidate;
            if (otDatasetCreateNewNetwork(ot, &candidate) != OT_ERROR_NONE) return;
            otDatasetConvertToTlvs(&candidate, &tlvs);
            write_hex("\nNEW ", tlvs.mTlvs, tlvs.mLength);
            memset(tx, 0, sizeof(tx));
        } else if (strncmp(line, "INSTALL ", 8) == 0) {
            tlvs.mLength = decode_hex(tlvs.mTlvs, sizeof(tlvs.mTlvs), line + 8);
            if (!otDatasetIsValid(&tlvs, true) || otDatasetSetActiveTlvs(ot, &tlvs) != OT_ERROR_NONE) {
                write_usb("\nINSTALL_ERROR\n");
                return;
            }
            start_thread(ot);
            report(ot);
        }
    }
}

void app_main(void)
{
    esp_log_level_set("*", ESP_LOG_WARN);
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_vfs_eventfd_config_t events = {.max_fds = 3};
    ESP_ERROR_CHECK(esp_vfs_eventfd_register(&events));
    usb_serial_jtag_driver_config_t usb = {.rx_buffer_size = 16384, .tx_buffer_size = 16384};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    static esp_openthread_config_t config = {.platform_config = {
        .radio_config = {.radio_mode = RADIO_MODE_NATIVE},
        .host_config = {.host_connection_mode = HOST_CONNECTION_MODE_NONE},
        .port_config = {.storage_partition_name = "nvs", .netif_queue_size = 10, .task_queue_size = 10},
    }};
    ESP_ERROR_CHECK(esp_openthread_start(&config));
    esp_openthread_lock_acquire(portMAX_DELAY);
    otInstance *ot = esp_openthread_get_instance();
    boot_id = esp_random();
    if (otDatasetIsCommissioned(ot)) start_thread(ot);
    esp_openthread_lock_release();

    static LineBuffer line;
    uint8_t bytes[512];
    for (;;) {
        int n = usb_serial_jtag_read_bytes(bytes, sizeof(bytes), portMAX_DELAY);
        for (int i = 0; i < n; ++i) {
            if (!line_ready(&line, bytes[i])) continue;
            esp_openthread_lock_acquire(portMAX_DELAY);
            command(ot, line.data);
            esp_openthread_lock_release();
            memset(line.data, 0, sizeof(line.data));
        }
    }
}
