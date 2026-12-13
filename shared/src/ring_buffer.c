#include "ring_buffer.h"
uint8_t ring_buffer_init(RING_BUFFER *rb, uint8_t *storage, uint16_t size)
{
    /*Kiểm tra tham số đầu vào có hợp lệ không*/
    if ((rb == NULL) || (storage == NULL) || (size < 2) || ((size & (size - 1)) != 0))
    {
        return 0; 
    }
    /*Gán địa chỉ storage vào ring buffer*/
    rb->buffer = storage;
    /*Lưu kích thước*/
    rb->size = size;
    /*Khởi tạo head và tail*/
    rb->head = 0;
    rb->tail = 0;
    return 1;
}
uint8_t ring_buffer_is_empty(const RING_BUFFER *rb)
{
    /*Kiểm tra *rb có hợp lệ không*/
    if (rb == NULL)
    {
        return 1; 
    }
    /*Kiểm tra xem head và tail có trùng nhau không*/
    if (rb->head == rb->tail)
    {
        return 1; 
    }
    return 0;
}
uint8_t ring_buffer_is_full(const RING_BUFFER *rb)
{
    /*Kiểm tra *rb có hợp lệ không*/
    if (rb == NULL)
    {
        return 0;
    }
    /*Tính head kế tiếp*/
    uint16_t next_head = (rb->head + 1) & (rb->size - 1);
    /*So sánh next_head với tail*/
    if (next_head == rb->tail) /*buffer đầy*/
    {
        return 1;
    }
    return 0; /*buffer chưa đầy và đang có dữ liệu*/
}
uint8_t ring_buffer_push(RING_BUFFER *rb, uint8_t data)
{
    /*Kiểm tra *rb có hợp lệ không*/
    if (rb == NULL)
    {
        return 0;
    }
    /*Kiểm tra buffer có đầy hay chưa*/
    if (ring_buffer_is_full(rb))
    {
        return 0; 
    }
    /*Ghi data vào vị trí head*/
    rb->buffer[rb->head] = data;
    /*Cập nhật head kế tiếp*/
    rb->head = (rb->head + 1) & (rb->size - 1);
    return 1; /*ghi thành công*/
}
uint8_t ring_buffer_pop(RING_BUFFER *rb, uint8_t *data)
{
    /*Kiểm tra *rb và *data có hợp lệ không*/
    if ((rb == NULL) || (data == NULL))
    {
        return 0; 
    }
    /*Kiểm tra buffer có rỗng hay không*/
    if (ring_buffer_is_empty(rb))
    {
        return 0; 
    }
    /*Đọc dữ liệu tại vị trí tail*/
    *data = rb->buffer[rb->tail];
    /*Cập nhật tail kế tiếp*/
    rb->tail = (rb->tail + 1) & (rb->size - 1);
    return 1; /*đọc thành công*/
}