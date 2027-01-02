#pragma once

#include <stddef.h>
#include <stdint.h>

// Each frame starts with a fresh newline so reconnecting mid-frame is harmless.
enum { MAX_DATAGRAM = 1440, MAX_LINE = MAX_DATAGRAM * 2 + 32 };

static inline void encode_hex(char *out, const uint8_t *in, size_t size)
{
    const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < size; ++i) {
        *out++ = digits[in[i] >> 4];
        *out++ = digits[in[i] & 15];
    }
    *out = 0;
}

static inline int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static inline size_t decode_hex(uint8_t *out, size_t capacity, const char *text)
{
    size_t size = 0;
    while (*text) {
        int high = hex_digit(*text++);
        int low = hex_digit(*text++);
        if (high < 0 || low < 0 || size == capacity) return 0;
        out[size++] = (uint8_t)((high << 4) | low);
    }
    return size;
}

typedef struct {
    char data[MAX_LINE];
    size_t size;
} LineBuffer;

static inline int line_ready(LineBuffer *line, char next)
{
    if (next == '\n') {
        size_t size = line->size;
        line->size = 0;
        if (size == 0 || size >= MAX_LINE) return 0;
        line->data[size] = 0;
        return 1;
    }
    if (next < 32 || next > 126) line->size = MAX_LINE;
    if (line->size < MAX_LINE) line->data[line->size++] = next;
    return 0;
}
