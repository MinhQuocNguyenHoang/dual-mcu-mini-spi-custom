#include <stddef.h>
#include "bsp_oled.h"
#include "bsp_i2c_bus.h"
#include "spi_proto.h"
#define OLED_WIDTH  (128)
#define OLED_HEIGHT (64)
#define OLED_PAGES  (8)
static uint8_t s_oled_present = 0;
/* Font 5x7 cho các ký tự cần dùng: ' ', '-', ':', '0'..'9', 'A'..'Z', 's' */
static const uint8_t font5x7[][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* 0: ' ' */
    {0x08, 0x08, 0x08, 0x08, 0x08}, /* 1: '-' */
    {0x00, 0x36, 0x36, 0x00, 0x00}, /* 2: ':' */
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, /* 3: '0' */
    {0x00, 0x42, 0x7F, 0x40, 0x00}, /* 4: '1' */
    {0x42, 0x61, 0x51, 0x49, 0x46}, /* 5: '2' */
    {0x21, 0x41, 0x45, 0x4B, 0x31}, /* 6: '3' */
    {0x18, 0x14, 0x12, 0x7F, 0x10}, /* 7: '4' */
    {0x27, 0x45, 0x45, 0x45, 0x39}, /* 8: '5' */
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, /* 9: '6' */
    {0x01, 0x71, 0x09, 0x05, 0x03}, /* 10: '7' */
    {0x36, 0x49, 0x49, 0x49, 0x36}, /* 11: '8' */
    {0x06, 0x49, 0x49, 0x29, 0x1E}, /* 12: '9' */
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, /* 13: 'A' */
    {0x7F, 0x49, 0x49, 0x49, 0x36}, /* 14: 'B' */
    {0x3E, 0x41, 0x41, 0x41, 0x22}, /* 15: 'C' */
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, /* 16: 'D' */
    {0x7F, 0x49, 0x49, 0x49, 0x41}, /* 17: 'E' */
    {0x7F, 0x09, 0x09, 0x09, 0x01}, /* 18: 'F' */
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, /* 19: 'G' */
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, /* 20: 'H' */
    {0x00, 0x41, 0x7F, 0x41, 0x00}, /* 21: 'I' */
    {0x20, 0x40, 0x41, 0x3F, 0x01}, /* 22: 'J' */
    {0x7F, 0x08, 0x14, 0x22, 0x41}, /* 23: 'K' */
    {0x7F, 0x40, 0x40, 0x40, 0x40}, /* 24: 'L' */
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, /* 25: 'M' */
    {0x7F, 0x04, 0x08, 0x10, 0x7F}, /* 26: 'N' */
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, /* 27: 'O' */
    {0x7F, 0x09, 0x09, 0x09, 0x06}, /* 28: 'P' */
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, /* 29: 'Q' */
    {0x7F, 0x09, 0x19, 0x29, 0x46}, /* 30: 'R' */
    {0x46, 0x49, 0x49, 0x49, 0x31}, /* 31: 'S' */
    {0x01, 0x01, 0x7F, 0x01, 0x01}, /* 32: 'T' */
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, /* 33: 'U' */
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, /* 34: 'V' */
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, /* 35: 'W' */
    {0x63, 0x14, 0x08, 0x14, 0x63}, /* 36: 'X' */
    {0x07, 0x08, 0x70, 0x08, 0x07}, /* 37: 'Y' */
    {0x61, 0x51, 0x49, 0x45, 0x43}, /* 38: 'Z' */
    {0x48, 0x54, 0x54, 0x54, 0x20}  /* 39: 's' */
};
static uint8_t glyph_index(char c)
{
    if (c == '-')
    {
        return 1;
    }
    if (c == ':')
    {
        return 2;
    }
    if (c == 's')
    {
        return 39;
    }
    if ((c >= '0') && (c <= '9'))
    {
        return (uint8_t)(3 + (c - '0'));
    }
    if ((c >= 'A') && (c <= 'Z'))
    {
        return (uint8_t)(13 + (c - 'A'));
    }
    if ((c >= 'a') && (c <= 'z'))
    {
        return (uint8_t)(13 + (c - 'a'));
    }
    return 0;
}
static uint8_t oled_write_cmd(uint8_t cmd)
{
    uint8_t pkt[2];
    pkt[0] = 0x00; /* Control byte: Co=0, D/C#=0 (Command) */
    pkt[1] = cmd;
    return bsp_i2c_write(OLED_SSD1306_I2C_ADDR, pkt, 2);
}
static void oled_set_cursor(uint8_t page, uint8_t col)
{
    (void)oled_write_cmd((uint8_t)(0xB0 | (page & 0x07)));
    (void)oled_write_cmd((uint8_t)(0x00 | (col & 0x0F)));
    (void)oled_write_cmd((uint8_t)(0x10 | ((col >> 4) & 0x0F)));
}
static void oled_draw_line_text(uint8_t page, const char *str)
{
    uint8_t pkt[1 + OLED_WIDTH];
    uint8_t pos = 1;
    uint8_t idx = 0;

    pkt[0] = 0x40; /* Control byte: Co=0, D/C#=1 (Data stream) */
    while ((str[idx] != '\0') && ((pos + 6) <= (1 + OLED_WIDTH)))
    {
        uint8_t g = glyph_index(str[idx]);
        uint8_t col;
        for (col = 0; col < 5; col++)
        {
            pkt[pos++] = font5x7[g][col];
        }
        pkt[pos++] = 0x00;
        idx++;
    }
    while (pos < (1 + OLED_WIDTH))
    {
        pkt[pos++] = 0x00;
    }
    oled_set_cursor(page, 0);
    (void)bsp_i2c_write(OLED_SSD1306_I2C_ADDR, pkt, sizeof(pkt));
}
static void oled_clear_all(void)
{
    uint8_t page;
    for (page = 0; page < OLED_PAGES; page++)
    {
        oled_draw_line_text(page, "");
    }
}
static void u8_to_time_str(uint8_t val, char *buf)
{
    if (val >= 100)
    {
        buf[0] = (char)('0' + (val / 100));
        buf[1] = (char)('0' + ((val / 10) % 10));
        buf[2] = (char)('0' + (val % 10));
    }
    else if (val >= 10)
    {
        buf[0] = ' ';
        buf[1] = (char)('0' + (val / 10));
        buf[2] = (char)('0' + (val % 10));
    }
    else
    {
        buf[0] = ' ';
        buf[1] = ' ';
        buf[2] = (char)('0' + val);
    }
    buf[3] = ' ';
    buf[4] = 's';
}
static const char *state_label(uint8_t st)
{
    switch (st)
    {
    case LAUNDRY_ST_IDLE:
        return "IDLE   ";
    case LAUNDRY_ST_BOOKED:
        return "BOOKED ";
    case LAUNDRY_ST_WASHING:
        return "WASHING";
    case LAUNDRY_ST_DONE:
        return "DONE   ";
    default:
        return "UNKNOWN";
    }
}
void bsp_oled_init(void)
{
    static const uint8_t init_cmds[] = {
        0xAE,       /* Display OFF */
        0x20, 0x02, /* Page Addressing Mode */
        0xB0,       /* Page 0 */
        0xC8,       /* COM Output Scan Direction remapped */
        0x00,       /* Low column */
        0x10,       /* High column */
        0x40,       /* Start line 0 */
        0x81, 0xCF, /* Contrast */
        0xA1,       /* Segment re-map */
        0xA6,       /* Normal display */
        0xA8, 0x3F, /* Multiplex ratio 1/64 */
        0xA4,       /* Output follows RAM */
        0xD3, 0x00, /* Display offset 0 */
        0xD5, 0x80, /* Display clock divide */
        0xD9, 0xF1, /* Pre-charge period */
        0xDA, 0x12, /* COM pins hardware config */
        0xDB, 0x40, /* VCOMH deselect level */
        0x8D, 0x14, /* Charge pump enable */
        0xAF        /* Display ON */
    };
    uint8_t i;
    bsp_i2c_init();
    if ((oled_write_cmd(init_cmds[0]) == 0) || (oled_write_cmd(0xA4) == 0))
    {
        s_oled_present = 0;
        return;
    }
    s_oled_present = 1;
    for (i = 1; i < (uint8_t)sizeof(init_cmds); i++)
    {
        (void)oled_write_cmd(init_cmds[i]);
    }
    hal_oled_show_splash();
}
uint8_t bsp_oled_is_present(void)
{
    return s_oled_present;
}
void hal_oled_show_splash(void)
{
    if (s_oled_present == 0)
    {
        return;
    }
    oled_clear_all();
    oled_draw_line_text(0, "SMART LAUNDRY");
    oled_draw_line_text(2, "MCU2 STM32F103");
    oled_draw_line_text(4, "READY...");
}
void hal_oled_render_laundry(const hal_oled_view_t *view)
{
    char    line[22];
    uint8_t i;
    if ((s_oled_present == 0) || (view == NULL))
    {
        return;
    }
    /* Page 0: Tiêu đề gọn */
    oled_draw_line_text(0, "LAUNDRY STATUS");
    /* Page 2, 4, 6: Trạng thái 3 máy M1..M3 */
    for (i = 0; i < 3; i++)
    {
        const char *st_str = state_label(view->state[i]);
        uint8_t     k;
        /* Format: "M1: BOOKED   30 s" */
        line[0] = 'M';
        line[1] = (char)('1' + i);
        line[2] = ':';
        line[3] = ' ';
        for (k = 0; k < 7; k++)
        {
            line[4 + k] = st_str[k];
        }
        line[11] = ' ';

        if ((view->state[i] == LAUNDRY_ST_BOOKED) ||
            (view->state[i] == LAUNDRY_ST_WASHING))
        {
            u8_to_time_str(view->rem_sec[i], &line[12]);
            line[17] = '\0';
        }
        else
        {
            line[12] = ' ';
            line[13] = '-';
            line[14] = '-';
            line[15] = '-';
            line[16] = '\0';
        }
        oled_draw_line_text((uint8_t)(2 + (i * 2)), line);
    }
}