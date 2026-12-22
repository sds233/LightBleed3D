// =====================================================================
//  panel.h -- 显示面板驱动与帧推送（平台层，工程中唯一直接访问 SPI 的文件）
//
//  对外接口：
//      bool begin(int rotation);            初始化 SPI 总线与面板
//      bool push(const uint16_t* fb, int n); 推送一帧 RGB565 数据
//      void wait();                         等待上一帧传输完成
//
//  fillRect() / fillScreen() 供开机自检与清屏使用，不属于常规渲染路径。
//
//  分辨率以 gfx.h 中的 r3::SCR_W / r3::SCR_H 为准，本文件不重复定义，
//  避免引擎与驱动使用不同的屏幕尺寸。
//
//  帧缓冲、深度缓冲与件 id 缓冲同样在本文件分配，其大小由分辨率决定。
// =====================================================================
#pragma once

#include <Arduino.h>
#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <string.h>

#ifndef R3_GFX_ALREADY
#include "gfx.h"
#endif

// ---------------- 引脚定义（ST7735S 使用 SPI2）
#define TFT_CS    ((gpio_num_t)15)
#define TFT_DC    ((gpio_num_t)7)
#define TFT_RST   ((gpio_num_t)6)
#define TFT_MOSI  5
#define TFT_SCLK  4

// 分辨率不在此处硬编码，引用引擎的编译期常量（见文件头）
#define TFT_LCD_W  r3::SCR_W
#define TFT_LCD_H  r3::SCR_H

// SPI 时钟。40 MHz 下整帧传输约 8.2 ms；若更换排线或模块后出现噪点，
// 可将 TFT_SPI_HZ 降至 20000000。
#ifndef TFT_SPI_HZ
#define TFT_SPI_HZ 40000000
#endif

// 1 = 同步推送（轮询，阻塞至传输完成）；0 = 异步 DMA（入队后立即返回）。
//
// 渲染一帧约需 14~27 ms，而 40 MHz 下整帧传输约 8.2 ms。同步推送会让 CPU
// 等待 SPI 完成，浪费约 24~31% 的帧时间。异步模式下 push() 将 3 个 16 KB
// 数据块入队后立即返回，使下一帧渲染与上一帧 DMA 传输重叠；wait() 在下次
// push() 之前调用，配合双缓冲避免画面撕裂。
#ifndef TFT_PUSH_SYNC
#define TFT_PUSH_SYNC 0
#endif

// 单块传输字节数，须不超过 32768（SPI_LL_DATA_MAX_BIT_LEN），取 16384。
// 40 KB 一帧分为 3 块，分块不降低传输吞吐。
#ifndef TFT_PUSH_CHUNK
#define TFT_PUSH_CHUNK 16384
#endif
#define TFT_PUSH_MAX_CHUNKS 4

#ifndef TFT_COL_OFS
#define TFT_COL_OFS 0
#endif
#ifndef TFT_ROW_OFS
#define TFT_ROW_OFS 0
#endif

// 颜色通道顺序：0 = 面板按 RGB 解析（默认，引擎输出 RGB565）；1 = BGR。
// 若出现红蓝互换，先确认本宏为 0；若仍异常，再尝试设为 1。
#ifndef TFT_BGR_ORDER
#define TFT_BGR_ORDER 0
#endif

// 1 = 反色。部分 1.8 英寸 ST7735S 模块需要开启 INVERTON 才不会发白。
#ifndef TFT_INVERT
#define TFT_INVERT 0
#endif

// 小数据发送缓冲：须位于内部 RAM（DMA 可用）且 4 字节对齐
static uint8_t s_st7735TxBuf[512] __attribute__((aligned(4)));

class ST7735DMA {
public:
    bool begin(uint8_t rotation = 1) {
        gpio_config_t io = {};
        io.mode = GPIO_MODE_OUTPUT;
        io.pin_bit_mask = (1ULL << (int)TFT_DC) | (1ULL << (int)TFT_RST);
        io.pull_up_en = GPIO_PULLUP_DISABLE;
        io.pull_down_en = GPIO_PULLDOWN_DISABLE;
        io.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&io);
        gpio_set_level(TFT_DC, 1);
        gpio_set_level(TFT_RST, 1);

        spi_bus_config_t bus = {};
        bus.mosi_io_num = TFT_MOSI;
        bus.miso_io_num = -1;
        bus.sclk_io_num = TFT_SCLK;
        bus.quadwp_io_num = -1;
        bus.quadhd_io_num = -1;
        // 按单块大小申请 DMA 描述符，不按整帧大小申请，以节省内部 RAM
        bus.max_transfer_sz = TFT_PUSH_CHUNK;
        esp_err_t e = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
        if (e != ESP_OK) {
            Serial.printf("spi_bus_initialize FAILED: %d\n", (int)e);
            return false;
        }

        spi_device_interface_config_t dev = {};
        dev.clock_speed_hz = TFT_SPI_HZ;
        dev.mode = 0;
        dev.spics_io_num = TFT_CS;
        dev.queue_size = TFT_PUSH_MAX_CHUNKS;
        dev.cs_ena_pretrans = 1;
        dev.cs_ena_posttrans = 1;
        e = spi_bus_add_device(SPI2_HOST, &dev, &dev_);
        if (e != ESP_OK) {
            Serial.printf("spi_bus_add_device FAILED: %d\n", (int)e);
            return false;
        }

        hardReset();
        initPanel();
        setRotation(rotation);
        return true;
    }

    void setRotation(uint8_t r) {
        uint8_t m;
        switch (r & 3) {
            case 0:  m = 0xC0; break;   // MX | MY
            case 1:  m = 0xA0; break;   // MY | MV（横屏）
            case 2:  m = 0x00; break;
            default: m = 0x60; break;
        }
        // MADCTL bit3 决定面板以 RGB 还是 BGR 解析 16 位像素数据。
        // 引擎输出 RGB565（高 5 位为红色），默认关闭该位；置 1 会导致红蓝互换。
        // 部分模块需要置 1 才能正常显示，此时将 TFT_BGR_ORDER 设为 1。
#if TFT_BGR_ORDER
        m |= 0x08;
#endif
        cmd(0x36);
        data1(&m, 1);
        rot_ = r & 3;
    }

    // 推送整帧。fb 须 4 字节对齐、位于内部 RAM，并已按面板字节序写入。
    bool push(const uint16_t* fb, int npix) {
#if !TFT_PUSH_SYNC
        // 防重入：上一帧异步 DMA 未完成前不得发送窗口/命令，也不得留下未释放的总线
        if (pending_) wait();
#endif
        if (npix <= 0) return true;
        if (!fb) return fail(-2);
        if (npix > 0x1FFFFFFF) return fail(-2);       // 防止 npix * 2 溢出
#if !TFT_PUSH_SYNC
        // 异步队列最多容纳 TFT_PUSH_MAX_CHUNKS 块，超限时直接报错，避免静默截断
        if (npix > (TFT_PUSH_CHUNK * TFT_PUSH_MAX_CHUNKS) / 2) return fail(-2);
#endif

        // 窗口只设置一次，之后连续写入像素数据，控制器自动递增地址并换行。
        setWindow(0, 0, TFT_LCD_W - 1, TFT_LCD_H - 1);
        cmd(0x2C);                       // RAMWR
        dc(1);                           // 以下全部是像素数据

        const uint8_t* p = (const uint8_t*)fb;
        int remain = npix * 2;

#if TFT_PUSH_SYNC
        while (remain > 0) {
            int n = (remain > TFT_PUSH_CHUNK) ? TFT_PUSH_CHUNK : remain;
            spi_transaction_t t = {};
            t.length = (size_t)n * 8;    // bits
            t.tx_buffer = p;
            esp_err_t e = spi_device_polling_transmit(dev_, &t);
            if (e != ESP_OK) return fail(e);
            p += n;
            remain -= n;
        }
        pending_ = false;
#else
        if (spi_device_acquire_bus(dev_, portMAX_DELAY) != ESP_OK) return fail(-1);
        int nc = 0;
        esp_err_t qerr = ESP_OK;
        while (remain > 0 && nc < TFT_PUSH_MAX_CHUNKS) {
            int n = (remain > TFT_PUSH_CHUNK) ? TFT_PUSH_CHUNK : remain;
            memset(&trans_[nc], 0, sizeof(spi_transaction_t));
            trans_[nc].length = (size_t)n * 8;
            trans_[nc].tx_buffer = p;
            esp_err_t e = spi_device_queue_trans(dev_, &trans_[nc], portMAX_DELAY);
            if (e != ESP_OK) { qerr = e; break; }
            p += n;
            remain -= n;
            nc++;
        }
        if (remain > 0 || qerr != ESP_OK) {
            // 入队失败时，已入队的块仍会发送完成：先回收这些事务再释放总线，并返回失败
            if (qerr == ESP_OK) qerr = ESP_ERR_INVALID_SIZE;
            for (int i = 0; i < nc; i++) {
                spi_transaction_t* r = nullptr;
                spi_device_get_trans_result(dev_, &r, portMAX_DELAY);
            }
            spi_device_release_bus(dev_);
            return fail((int)qerr);
        }
        pendingChunks_ = nc;
        pending_ = (nc > 0);
        if (!pending_) spi_device_release_bus(dev_);
#endif
        return true;
    }

    void wait() {
        if (!pending_) return;
        esp_err_t werr = ESP_OK;
        for (int i = 0; i < pendingChunks_; i++) {
            spi_transaction_t* r = nullptr;
            esp_err_t e = spi_device_get_trans_result(dev_, &r, portMAX_DELAY);
            if (e != ESP_OK && werr == ESP_OK) werr = e;
        }
        pendingChunks_ = 0;
        pending_ = false;
        spi_device_release_bus(dev_);
        if (werr != ESP_OK) fail((int)werr);
    }

    // 矩形填充。用于开机自检的进度标记：在串口不可用时，仍可通过屏幕
    // 判断启动进行到哪一步。
    void fillRect(int x, int y, int w, int h, uint16_t c) {
        if (w <= 0 || h <= 0) return;
        if (x < 0) { w += x; x = 0; }
        if (y < 0) { h += y; y = 0; }
        if (x + w > TFT_LCD_W) w = TFT_LCD_W - x;
        if (y + h > TFT_LCD_H) h = TFT_LCD_H - y;
        if (w <= 0 || h <= 0) return;
        if (w > TFT_LCD_W) w = TFT_LCD_W;

        if (pending_) wait();             // 轮询传输前先收完异步队列，避免争用总线
        static uint16_t s_line[TFT_LCD_W] __attribute__((aligned(4)));
        for (int i = 0; i < w; i++) s_line[i] = c;

        setWindow(x, y, x + w - 1, y + h - 1);
        cmd(0x2C);
        dc(1);
        for (int j = 0; j < h; j++) {
            spi_transaction_t t = {};
            t.length = (size_t)w * 16;
            t.tx_buffer = s_line;
            esp_err_t e = spi_device_polling_transmit(dev_, &t);
            if (e != ESP_OK) { fail((int)e); return; }
        }
    }

    void fillScreen(uint16_t c) { fillRect(0, 0, TFT_LCD_W, TFT_LCD_H, c); }

    int lastError() const { return err_; }

private:
    spi_device_handle_t dev_ = nullptr;
    spi_transaction_t   trans_[TFT_PUSH_MAX_CHUNKS];
    bool    pending_ = false;
    int     pendingChunks_ = 0;
    uint8_t rot_ = 1;
    int     err_ = 0;
    int     statErr_ = 0;

    bool fail(int e) {
        err_ = e;
        if (statErr_++ < 5) Serial.printf("push() err=%d\n", e);
        pending_ = false;
        pendingChunks_ = 0;
        return false;
    }

    inline void dc(int v) { gpio_set_level(TFT_DC, v); }

    void cmd(uint8_t c) {
        dc(0);
        spi_transaction_t t = {};
        t.flags = SPI_TRANS_USE_TXDATA;   // tx_data 仅有 4 字节，写入 1 字节是安全的
        t.length = 8;
        t.tx_data[0] = c;
        spi_device_polling_transmit(dev_, &t);
    }

    // 超过 4 字节的数据须使用 tx_buffer，否则会越界写入 spi_transaction_t
    void data1(const uint8_t* d, int n) {
        dc(1);
        if (n <= 4) {
            spi_transaction_t t = {};
            t.flags = SPI_TRANS_USE_TXDATA;
            t.length = 8 * n;
            memcpy(t.tx_data, d, n);
            spi_device_polling_transmit(dev_, &t);
            return;
        }
        if (n > (int)sizeof(s_st7735TxBuf)) n = sizeof(s_st7735TxBuf);
        memcpy(s_st7735TxBuf, d, n);
        spi_transaction_t t = {};
        t.length = 8 * n;
        t.tx_buffer = s_st7735TxBuf;
        spi_device_polling_transmit(dev_, &t);
    }

    void setWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
        x0 += TFT_COL_OFS; x1 += TFT_COL_OFS;
        y0 += TFT_ROW_OFS; y1 += TFT_ROW_OFS;
        uint8_t ca[4] = { (uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1 };
        uint8_t ra[4] = { (uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1 };
        cmd(0x2A); data1(ca, 4);
        cmd(0x2B); data1(ra, 4);
    }

    void hardReset() {
        gpio_set_level(TFT_RST, 1); delay(5);
        gpio_set_level(TFT_RST, 0); delay(20);
        gpio_set_level(TFT_RST, 1); delay(120);
    }

    // ST7735S "black tab" 初始化序列（与 Adafruit INITR_BLACKTAB 一致）
    void initPanel() {
        static const uint8_t frmctr1[] = { 0x01, 0x2C, 0x2D };
        static const uint8_t frmctr2[] = { 0x01, 0x2C, 0x2D };
        static const uint8_t frmctr3[] = { 0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D };
        static const uint8_t pwctr1[]  = { 0xA2, 0x02, 0x84 };
        static const uint8_t pwctr2[]  = { 0xC5 };
        static const uint8_t pwctr3[]  = { 0x0A, 0x00 };
        static const uint8_t pwctr4[]  = { 0x8A, 0x2A };
        static const uint8_t pwctr5[]  = { 0x8A, 0xEE };
        static const uint8_t vmctr1[]  = { 0x0E };
        static const uint8_t invctr[]  = { 0x07 };
        static const uint8_t madctl[]  = { 0xC8 };
        static const uint8_t colmod[]  = { 0x05 };   // 16bit/pixel
        static const uint8_t caset[]   = { 0x00, 0x00, 0x00, 0x7F };
        static const uint8_t raset[]   = { 0x00, 0x00, 0x00, 0x9F };
        static const uint8_t gmp[] = { 0x02, 0x1C, 0x07, 0x12, 0x37, 0x32, 0x29, 0x2D,
                                       0x29, 0x25, 0x2B, 0x39, 0x00, 0x01, 0x03, 0x10 };
        static const uint8_t gmn[] = { 0x03, 0x1D, 0x07, 0x06, 0x2E, 0x2C, 0x29, 0x2D,
                                       0x2E, 0x2E, 0x37, 0x3F, 0x00, 0x00, 0x02, 0x10 };

        cmd(0x01); delay(150);                       // SWRESET
        cmd(0x11); delay(120);                       // SLPOUT
        cmd(0xB1); data1(frmctr1, sizeof(frmctr1));
        cmd(0xB2); data1(frmctr2, sizeof(frmctr2));
        cmd(0xB3); data1(frmctr3, sizeof(frmctr3));
        cmd(0xB4); data1(invctr,  sizeof(invctr));
        cmd(0xC0); data1(pwctr1,  sizeof(pwctr1));
        cmd(0xC1); data1(pwctr2,  sizeof(pwctr2));
        cmd(0xC2); data1(pwctr3,  sizeof(pwctr3));
        cmd(0xC3); data1(pwctr4,  sizeof(pwctr4));
        cmd(0xC4); data1(pwctr5,  sizeof(pwctr5));
        cmd(0xC5); data1(vmctr1,  sizeof(vmctr1));
#if TFT_INVERT
        cmd(0x21);                                   // INVON
#else
        cmd(0x20);                                   // INVOFF
#endif
        cmd(0x36); data1(madctl,  sizeof(madctl));
        cmd(0x3A); data1(colmod,  sizeof(colmod));
        cmd(0x2A); data1(caset,   sizeof(caset));
        cmd(0x2B); data1(raset,   sizeof(raset));
        cmd(0xE0); data1(gmp, sizeof(gmp));
        cmd(0xE1); data1(gmn, sizeof(gmn));
        cmd(0x13); delay(10);                        // NORON
        cmd(0x29); delay(100);                       // DISPON
    }
};


// ---------------------------------------------------------------- 帧缓冲
// 双缓冲 2 × 40 KB（160×128×2）+ 深度缓冲 40 KB + 件 id 缓冲 40 KB。
// 全部 4 字节对齐以满足 DMA 要求；分辨率变化时数组尺寸自动调整。
namespace panel {

static uint16_t fb[2][r3::SCR_PIX] __attribute__((aligned(4)));
static uint16_t zb[r3::SCR_PIX]   __attribute__((aligned(4)));

// 描边用件 id：记录每个像素最后写入的网格编号。0 = 背景，网格从 1 开始递增。
// 使用 uint16_t 以覆盖 R3_MAX_ORDER 与半透明件，室内 400 件时不会回绕。
static uint16_t mid[r3::SCR_PIX]  __attribute__((aligned(4)));

}  // namespace panel
