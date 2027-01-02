#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Called by the USB and OpenThread callbacks with the OpenThread lock held.
void controller_start(void);
const char *controller_service(void);
void controller_packet(const uint8_t *payload, size_t length);
void controller_status(char *buf, size_t capacity);
bool controller_setup_allowed(void);
bool controller_command(const char *line);

// Entered by the controller task. The radio and USB code own the OT lock.
int matter_send(const uint8_t *address, uint16_t port, const uint8_t *payload, size_t length);
bool matter_confirm(const uint8_t *address, uint16_t port);
uint16_t matter_remote(uint8_t *address);
void controller_write(const char *event);
size_t matter_load(const char *key, uint8_t *buf, size_t capacity);
bool matter_save(const char *key, const uint8_t *buf, size_t length);
