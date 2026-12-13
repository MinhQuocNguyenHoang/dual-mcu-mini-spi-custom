#ifndef RING_BUFFER_H
#define RING_BUFFER_H
#include <stdint.h>
#include <stddef.h>
typedef struct
{
    uint8_t *buffer;
    uint16_t size;
    volatile uint16_t head;
    volatile uint16_t tail;
}RING_BUFFER;
uint8_t ring_buffer_init(RING_BUFFER *rb, uint8_t *storage, uint16_t size);
uint8_t ring_buffer_is_empty(const RING_BUFFER *rb);
uint8_t ring_buffer_is_full(const RING_BUFFER *rb);
uint8_t ring_buffer_push(RING_BUFFER *rb, uint8_t data);
uint8_t ring_buffer_pop(RING_BUFFER *rb, uint8_t *data);
#endif /* RING_BUFFER_H */