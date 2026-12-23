#include <stddef.h>
#include "bsp_oled.h"
#include "bsp_i2c_bus.h"
#include "hal_time.h"
#include "spi_proto.h"
#define OLED_WIDTH  (128)
#define OLED_HEIGHT (64)
#define OLED_PAGES  (8)
static uint8_t  s_oled_present = 0;
static uint8_t  s_oled_fb[OLED_PAGES][OLED_WIDTH];
static uint8_t  s_oled_prev_fb[OLED_PAGES][OLED_WIDTH];
static uint8_t  s_oled_fb_synced = 0;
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
    s_oled_fb_synced = 0;
    oled_clear_all();
    oled_draw_line_text(0, "SMART LAUNDRY");
    oled_draw_line_text(2, "NHOM 9 - STM32");
    oled_draw_line_text(4, "READY...");
}

/* --- Ham ve do hoa 128x64 (so nguyen, khong float) cho 2 may giat + NHOM 9 --- */
static void fb_clear(void)
{
    uint8_t p;
    uint8_t x;
    for (p = 0; p < OLED_PAGES; p++)
    {
        for (x = 0; x < OLED_WIDTH; x++)
        {
            s_oled_fb[p][x] = 0x00;
        }
    }
}

static void fb_set_pixel(int16_t x, int16_t y, uint8_t on)
{
    uint8_t mask;
    if ((x < 0) || (x >= OLED_WIDTH) || (y < 0) || (y >= OLED_HEIGHT))
    {
        return;
    }
    mask = (uint8_t)(1U << (y & 7));
    if (on != 0)
    {
        s_oled_fb[y >> 3][x] |= mask;
    }
    else
    {
        s_oled_fb[y >> 3][x] &= (uint8_t)(~mask);
    }
}

static void fb_hline(int16_t x, int16_t y, int16_t len, uint8_t on)
{
    int16_t i;
    for (i = 0; i < len; i++)
    {
        fb_set_pixel((int16_t)(x + i), y, on);
    }
}

static void fb_vline(int16_t x, int16_t y, int16_t len, uint8_t on)
{
    int16_t i;
    for (i = 0; i < len; i++)
    {
        fb_set_pixel(x, (int16_t)(y + i), on);
    }
}

static void fb_rect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t on)
{
    fb_hline(x, y, w, on);
    fb_hline(x, (int16_t)(y + h - 1), w, on);
    fb_vline(x, y, h, on);
    fb_vline((int16_t)(x + w - 1), y, h, on);
}

static void fb_fill_rect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t on)
{
    int16_t yy;
    for (yy = y; yy < (y + h); yy++)
    {
        fb_hline(x, yy, w, on);
    }
}

static void fb_circle(int16_t cx, int16_t cy, int16_t r)
{
    int16_t x   = r;
    int16_t y   = 0;
    int16_t err = (int16_t)(1 - r);
    while (x >= y)
    {
        fb_set_pixel((int16_t)(cx + x), (int16_t)(cy + y), 1);
        fb_set_pixel((int16_t)(cx + y), (int16_t)(cy + x), 1);
        fb_set_pixel((int16_t)(cx - y), (int16_t)(cy + x), 1);
        fb_set_pixel((int16_t)(cx - x), (int16_t)(cy + y), 1);
        fb_set_pixel((int16_t)(cx - x), (int16_t)(cy - y), 1);
        fb_set_pixel((int16_t)(cx - y), (int16_t)(cy - x), 1);
        fb_set_pixel((int16_t)(cx + y), (int16_t)(cy - x), 1);
        fb_set_pixel((int16_t)(cx + x), (int16_t)(cy - y), 1);
        y++;
        if (err < 0)
        {
            err = (int16_t)(err + 2 * y + 1);
        }
        else
        {
            x--;
            err = (int16_t)(err + 2 * (y - x + 1));
        }
    }
}

static void fb_draw_text(int16_t x, int16_t y, const char *str, uint8_t on)
{
    uint8_t idx = 0;
    while (str[idx] != '\0')
    {
        uint8_t g = glyph_index(str[idx]);
        uint8_t c;
        uint8_t b;
        for (c = 0; c < 5; c++)
        {
            uint8_t bits = font5x7[g][c];
            for (b = 0; b < 7; b++)
            {
                if ((bits & (uint8_t)(1U << b)) != 0)
                {
                    fb_set_pixel((int16_t)(x + (int16_t)(idx * 6) + c), (int16_t)(y + b), on);
                }
            }
        }
        idx++;
    }
}

static uint8_t append_u8_sec(char *buf, uint8_t pos, uint8_t val)
{
    if (val >= 100)
    {
        buf[pos++] = (char)('0' + (val / 100));
        buf[pos++] = (char)('0' + ((val / 10) % 10));
        buf[pos++] = (char)('0' + (val % 10));
    }
    else if (val >= 10)
    {
        buf[pos++] = (char)('0' + (val / 10));
        buf[pos++] = (char)('0' + (val % 10));
    }
    else
    {
        buf[pos++] = (char)('0' + val);
    }
    buf[pos++] = 's';
    buf[pos]   = '\0';
    return pos;
}

static void fb_draw_washer(int16_t panel_x, uint8_t id, uint8_t state, uint8_t rem_sec, uint8_t anim)
{
    char    label[12];
    char    tag[3];
    uint8_t len = 0;
    int16_t tx;
    int16_t wx = (int16_t)(panel_x + 20);
    int16_t wy = 20;
    int16_t ww = 36;
    int16_t wh = 39;
    int16_t cx = (int16_t)(wx + 18);
    int16_t cy = (int16_t)(wy + 24);
    uint8_t blink_on = (uint8_t)(((anim & 2U) == 0U) ? 1U : 0U);

    /* Nhan trang thai day du, de doc (FREE / BOOK 30s / WASH 15s / DONE) o y = 11..17 */
    if (state == LAUNDRY_ST_IDLE)
    {
        label[len++] = 'F'; label[len++] = 'R'; label[len++] = 'E'; label[len++] = 'E';
        label[len]   = '\0';
    }
    else if (state == LAUNDRY_ST_BOOKED)
    {
        label[len++] = 'B'; label[len++] = 'O'; label[len++] = 'O'; label[len++] = 'K';
        label[len++] = ' ';
        len = append_u8_sec(label, len, rem_sec);
    }
    else if (state == LAUNDRY_ST_WASHING)
    {
        label[len++] = 'W'; label[len++] = 'A'; label[len++] = 'S'; label[len++] = 'H';
        label[len++] = ' ';
        len = append_u8_sec(label, len, rem_sec);
    }
    else
    {
        label[len++] = 'D'; label[len++] = 'O'; label[len++] = 'N'; label[len++] = 'E';
        label[len]   = '\0';
    }
    tx = (int16_t)(panel_x + (62 - (int16_t)(len * 6)) / 2);
    fb_draw_text(tx, 11, label, 1);

    /* The nho [M1] / [M2] dat gon ben trai than may giat */
    tag[0] = 'M';
    tag[1] = (char)('0' + id);
    tag[2] = '\0';
    fb_rect((int16_t)(panel_x + 2), 22, 15, 11, 1);
    fb_draw_text((int16_t)(panel_x + 4), 24, tag, 1);

    /* Vo may giat cua ngang bo goc (36x39 px) + 2 chan de */
    fb_hline((int16_t)(wx + 2), wy, (int16_t)(ww - 4), 1);
    fb_hline((int16_t)(wx + 2), (int16_t)(wy + wh - 1), (int16_t)(ww - 4), 1);
    fb_vline(wx, (int16_t)(wy + 2), (int16_t)(wh - 4), 1);
    fb_vline((int16_t)(wx + ww - 1), (int16_t)(wy + 2), (int16_t)(wh - 4), 1);
    fb_set_pixel((int16_t)(wx + 1), (int16_t)(wy + 1), 1);
    fb_set_pixel((int16_t)(wx + ww - 2), (int16_t)(wy + 1), 1);
    fb_set_pixel((int16_t)(wx + 1), (int16_t)(wy + wh - 2), 1);
    fb_set_pixel((int16_t)(wx + ww - 2), (int16_t)(wy + wh - 2), 1);

    fb_fill_rect((int16_t)(wx + 4), (int16_t)(wy + wh), 5, 2, 1);
    fb_fill_rect((int16_t)(wx + ww - 9), (int16_t)(wy + wh), 5, 2, 1);

    /* Bang dieu khien tren: khay bot giat + 2 den bao + num xoay */
    fb_hline((int16_t)(wx + 1), (int16_t)(wy + 9), (int16_t)(ww - 2), 1);
    fb_rect((int16_t)(wx + 4), (int16_t)(wy + 3), 10, 4, 1);
    fb_set_pixel((int16_t)(wx + 18), (int16_t)(wy + 4), 1);
    fb_set_pixel((int16_t)(wx + 18), (int16_t)(wy + 5), 1);
    fb_set_pixel((int16_t)(wx + 21), (int16_t)(wy + 4), 1);
    fb_set_pixel((int16_t)(wx + 21), (int16_t)(wy + 5), 1);
    fb_circle((int16_t)(wx + 29), (int16_t)(wy + 5), 2);

    /* Cua kinh tron 2 vien + tay nam cua */
    fb_circle(cx, cy, 11);
    fb_circle(cx, cy, 9);
    fb_vline((int16_t)(cx + 9), (int16_t)(cy - 2), 5, 1);
    fb_vline((int16_t)(cx + 10), (int16_t)(cy - 2), 5, 1);

    /* Hoat anh ben trong long giat theo trang thai */
    if (state == LAUNDRY_ST_IDLE)
    {
        /* Trong sach + anh phan chieu mat kinh */
        fb_set_pixel((int16_t)(cx - 5), (int16_t)(cy - 4), 1);
        fb_set_pixel((int16_t)(cx - 4), (int16_t)(cy - 5), 1);
        fb_set_pixel((int16_t)(cx - 3), (int16_t)(cy - 5), 1);
        fb_set_pixel((int16_t)(cx - 5), (int16_t)(cy - 3), 1);
    }
    else if (state == LAUNDRY_ST_BOOKED)
    {
        /* O khoa giu cho nhap nhay */
        if (blink_on != 0)
        {
            fb_hline((int16_t)(cx - 2), (int16_t)(cy - 5), 5, 1);
            fb_vline((int16_t)(cx - 2), (int16_t)(cy - 4), 3, 1);
            fb_vline((int16_t)(cx + 2), (int16_t)(cy - 4), 3, 1);
            fb_fill_rect((int16_t)(cx - 4), (int16_t)(cy - 1), 9, 6, 1);
            fb_set_pixel(cx, (int16_t)(cy + 1), 0);
            fb_set_pixel(cx, (int16_t)(cy + 2), 0);
            fb_set_pixel(cx, (int16_t)(cy + 3), 0);
        }
    }
    else if (state == LAUNDRY_ST_WASHING)
    {
        /* Hoat anh 4 frame song nuoc + bot xoay trong long giat */
        uint8_t f = (uint8_t)(anim & 3U);
        int16_t dx;
        int16_t yy;
        for (dx = -6; dx <= 6; dx++)
        {
            int16_t wave_y = (int16_t)(cy + 2 + ((((dx + (int16_t)(f * 2)) & 3) < 2) ? 0 : 1));
            for (yy = wave_y; yy <= (cy + 6); yy++)
            {
                int16_t dy = (int16_t)(yy - cy);
                if ((dx * dx + dy * dy) <= 49)
                {
                    fb_set_pixel((int16_t)(cx + dx), yy, 1);
                }
            }
        }
        if (f == 0)
        {
            fb_hline((int16_t)(cx - 4), (int16_t)(cy - 2), 4, 1);
            fb_set_pixel((int16_t)(cx + 3), (int16_t)(cy - 4), 1);
            fb_set_pixel((int16_t)(cx - 2), (int16_t)(cy - 5), 1);
        }
        else if (f == 1)
        {
            fb_vline(cx, (int16_t)(cy - 5), 4, 1);
            fb_set_pixel((int16_t)(cx + 4), (int16_t)(cy - 2), 1);
            fb_set_pixel((int16_t)(cx - 4), (int16_t)(cy - 3), 1);
        }
        else if (f == 2)
        {
            fb_hline((int16_t)(cx + 1), (int16_t)(cy - 2), 4, 1);
            fb_set_pixel((int16_t)(cx - 3), (int16_t)(cy - 4), 1);
            fb_set_pixel((int16_t)(cx + 2), (int16_t)(cy - 5), 1);
        }
        else
        {
            fb_set_pixel((int16_t)(cx - 3), (int16_t)(cy - 1), 1);
            fb_set_pixel((int16_t)(cx - 2), (int16_t)(cy - 2), 1);
            fb_set_pixel((int16_t)(cx - 1), (int16_t)(cy - 3), 1);
            fb_set_pixel((int16_t)(cx + 3), (int16_t)(cy - 4), 1);
            fb_set_pixel((int16_t)(cx + 1), (int16_t)(cy - 5), 1);
        }
    }
    else
    {
        /* Dau tich hoan thanh nhap nhay */
        if (blink_on != 0)
        {
            int16_t k;
            for (k = 0; k < 4; k++)
            {
                fb_set_pixel((int16_t)(cx - 5 + k), (int16_t)(cy + k), 1);
                fb_set_pixel((int16_t)(cx - 5 + k), (int16_t)(cy + k + 1), 1);
            }
            for (k = 0; k < 7; k++)
            {
                fb_set_pixel((int16_t)(cx - 2 + k), (int16_t)(cy + 3 - k), 1);
                fb_set_pixel((int16_t)(cx - 2 + k), (int16_t)(cy + 4 - k), 1);
            }
        }
    }
}

static void fb_flush_dirty_pages(void)
{
    uint8_t pkt[1 + OLED_WIDTH];
    uint8_t page;
    uint8_t x;

    pkt[0] = 0x40;
    for (page = 0; page < OLED_PAGES; page++)
    {
        uint8_t dirty = (s_oled_fb_synced == 0) ? 1U : 0U;
        for (x = 0; x < OLED_WIDTH; x++)
        {
            if (s_oled_fb[page][x] != s_oled_prev_fb[page][x])
            {
                dirty = 1U;
            }
            pkt[1 + x] = s_oled_fb[page][x];
        }
        if (dirty != 0)
        {
            oled_set_cursor(page, 0);
            (void)bsp_i2c_write(OLED_SSD1306_I2C_ADDR, pkt, sizeof(pkt));
            for (x = 0; x < OLED_WIDTH; x++)
            {
                s_oled_prev_fb[page][x] = s_oled_fb[page][x];
            }
        }
    }
    s_oled_fb_synced = 1;
}

static uint8_t append_u8_ms(char *buf, uint8_t pos, uint8_t val)
{
    if (val >= 100U)
    {
        buf[pos++] = (char)('0' + (val / 100U));
        buf[pos++] = (char)('0' + ((val / 10U) % 10U));
        buf[pos++] = (char)('0' + (val % 10U));
    }
    else if (val >= 10U)
    {
        buf[pos++] = (char)('0' + (val / 10U));
        buf[pos++] = (char)('0' + (val % 10U));
    }
    else
    {
        buf[pos++] = (char)('0' + val);
    }
    buf[pos++] = 'M';
    buf[pos++] = 'S';
    buf[pos]   = '\0';
    return pos;
}

void hal_oled_render_laundry(const hal_oled_view_t *view)
{
    uint8_t anim;
    char    hdr[24];
    uint8_t hlen = 0;
    int16_t hx;

    if ((s_oled_present == 0) || (view == NULL))
    {
        return;
    }

    /* Khoa pha truc tiep theo moc 250 ms de khong bao gio bi truot nhip voi main.c */
    anim = (uint8_t)((hal_time_get_ms() / 250U) & 3U);

    fb_clear();

    /* Thanh tieu de dao mau (nen trang, chu den): hien ro che do SLAVE_RDY khi dang test A/B */
    fb_fill_rect(0, 0, OLED_WIDTH, 9, 1);
    if ((view->spi_use_rdy != 0U) && (view->spi_busy_delay_ms == 0U))
    {
        fb_draw_text(4, 1, "LAUNDRY KTX - NHOM 9", 0);
    }
    else
    {
        if (view->spi_use_rdy != 0U)
        {
            const char *p = "RDY:ON  BUSY:";
            while (*p != '\0')
            {
                hdr[hlen++] = *p++;
            }
        }
        else
        {
            const char *p = "RDY:OFF BUSY:";
            while (*p != '\0')
            {
                hdr[hlen++] = *p++;
            }
        }
        hlen = append_u8_ms(hdr, hlen, view->spi_busy_delay_ms);
        hx   = (int16_t)((OLED_WIDTH - (int16_t)(hlen * 6U)) / 2);
        if (hx < 1)
        {
            hx = 1;
        }
        fb_draw_text(hx, 1, hdr, 0);
    }

    /* Vach ngan doc giua M1 va M2 */
    fb_vline(63, 9, 55, 1);

    fb_draw_washer(0,  1, view->state[0], view->rem_sec[0], anim);
    fb_draw_washer(65, 2, view->state[1], view->rem_sec[1], anim);

    fb_flush_dirty_pages();
}