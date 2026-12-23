// =====================================================================
//  LightBleedViewer.ino -- LightBleed 通用模型查看器（ESP32-S3 + ST7735）
//
//  这是与模型无关的固定工程：换模型只需重新运行 tools/obj2r3.py 选择 OBJ，
//  由它覆盖本文件夹里的 model_data.h，本文件不用改任何一行。
//
//  接线：ST7735 SCLK=4 MOSI=5 CS=15 DC=7 RST=6
//        摇杆 X=1 Y=2（左右转身 / 上下俯仰）
//        ADC 按键=8（低电平前进 / 高电平后退）
//  串口：115200，发送 s 打印机位与帧率，p 截屏导出（见 sendScreenshot）
//
//  数据头约定：model_data.h 内定义 namespace <模型名> 与别名 namespace model，
//  本文件只引用 model::，所以任何 obj2r3.py 生成的数据头都能直接替换。
// =====================================================================
#include <Arduino.h>
#include "gfx.h"
#include "panel.h"

#if defined(__has_include)
#  if !__has_include("model_data.h")
#    error "model_data.h not found in this sketch folder: run tools/obj2r3.py first and pick a model"
#  endif
#endif
#include "model_data.h"

#define JOY_X_PIN       1
#define JOY_Y_PIN       2
#define JOY_SW_PIN      3
#define KEYPAD_ADC_PIN  8

static ST7735DMA lcd;
static uint8_t  g_cur = 0;
static uint16_t g_fps = 0;
static uint32_t g_fpsMark = 0, g_fpsFrames = 0;
static float g_eyeX, g_eyeY, g_eyeZ, g_yaw, g_pitch;
static bool     g_shotReq = false;
static uint32_t g_shotId  = 0;

static float axisNorm(int raw) {
    float v = ((float)raw - 2048.0f) * (1.0f / 2048.0f);
    const float dz = 0.28f;
    if (v > dz)       v = (v - dz) / (1.0f - dz);
    else if (v < -dz) v = (v + dz) / (1.0f - dz);
    else return 0.0f;
    return v * v * v;
}

static int8_t readMove() {
    int v = 0;
    for (int i = 0; i < 3; i++) { v += analogRead(KEYPAD_ADC_PIN); delayMicroseconds(150); }
    v /= 3;
    if (v <= 150)  return 1;    // 低电平：前进
    if (v >= 3500) return 0;    // 高电平：后退
    return -1;
}

static void tickFps() {
    g_fpsFrames++;
    uint32_t now = millis();
    if (now - g_fpsMark >= 500) {
        g_fps = (uint16_t)((uint32_t)g_fpsFrames * 1000u / (now - g_fpsMark));
        g_fpsFrames = 0;
        g_fpsMark = now;
    }
}

// 截屏导出（串口 `p` 触发，阻塞发送）：20 字节头 + SCR_W*SCR_H 像素。
// 头：magic "LBS1" | u16 w | u16 h | u8 fmt(0=RGB565 高字节在前) | 3B 保留 |
//     u32 帧号 | u32 数据长度。像素为帧缓冲原样字节序（ST7735 高字节在前）。
static void sendScreenshot(const uint16_t* fb) {
    const uint32_t len = (uint32_t)r3::SCR_PIX * 2u;
    const uint32_t id  = ++g_shotId;
    const uint8_t h[20] = {
        'L', 'B', 'S', '1',
        (uint8_t)r3::SCR_W, (uint8_t)(r3::SCR_W >> 8),
        (uint8_t)r3::SCR_H, (uint8_t)(r3::SCR_H >> 8),
        0, 0, 0, 0,
        (uint8_t)id,  (uint8_t)(id >> 8),  (uint8_t)(id >> 16),  (uint8_t)(id >> 24),
        (uint8_t)len, (uint8_t)(len >> 8), (uint8_t)(len >> 16), (uint8_t)(len >> 24),
    };
    Serial.write(h, sizeof(h));
    Serial.write((const uint8_t*)fb, len);
    Serial.flush();
}

void setup() {
    Serial.begin(115200);
    setCpuFrequencyMhz(240);
    pinMode(JOY_SW_PIN, INPUT_PULLUP);
    analogReadResolution(12);
    analogSetAttenuation(ADC_11db);
    if (!lcd.begin(1)) {
        Serial.println(F("LCD init failed"));
        while (true) delay(1000);
    }
    r3::g_fb  = panel::fb[0];
    r3::g_zb  = panel::zb;
    r3::g_mid = panel::mid;
    r3::initEngine();

    r3::g_flags = (uint16_t)(r3::R3F_LIGHT | r3::R3F_GOURAUD | r3::R3F_FOG);
    r3::g_farZ     = model::FAR_Z;
    r3::g_tinyFarZ = model::TINY_FAR;
    r3::g_fogNear  = model::FOG_NEAR;
    r3::g_fogFar   = model::FOG_FAR;
    r3::g_fogR = model::FOG_R; r3::g_fogG = model::FOG_G; r3::g_fogB = model::FOG_B;
    r3::g_sunDir.x = model::SUN_DIR_X; r3::g_sunDir.y = model::SUN_DIR_Y; r3::g_sunDir.z = model::SUN_DIR_Z;
    r3::g_sunCol.x = model::SUN_R; r3::g_sunCol.y = model::SUN_G; r3::g_sunCol.z = model::SUN_B;
    r3::g_skyCol.x = model::SKY_A_R; r3::g_skyCol.y = model::SKY_A_G; r3::g_skyCol.z = model::SKY_A_B;
    r3::g_gndCol.x = model::GND_R; r3::g_gndCol.y = model::GND_G; r3::g_gndCol.z = model::GND_B;
    r3::g_rimCol.x = model::RIM_R; r3::g_rimCol.y = model::RIM_G; r3::g_rimCol.z = model::RIM_B;
    r3::g_litOutdoor = true;
    r3::g_lightCount = 0;
    r3::g_cullClsTbl = model::g_cullCls;
    r3::g_cullClsN   = (int)(sizeof(model::g_cullCls) / sizeof(model::g_cullCls[0]));
    r3::g_cardTblOk  = false;
    r3::g_occOn      = false;
    r3::buildFogLut();

    g_eyeX = model::HERO_X; g_eyeY = model::EYE_H; g_eyeZ = model::HERO_Z;
    g_yaw  = model::HERO_YAW; g_pitch = model::HERO_PITCH;
    g_fpsMark = millis();
    Serial.printf("viewer ready: %d meshes / %d tris\n", (int)model::MESH_COUNT, (int)model::MESH_TRIS);
}

void loop() {
    static uint32_t lastUs = 0;
    uint32_t nowUs = micros();
    float dt = (lastUs == 0) ? 0.016f : (nowUs - lastUs) * 1e-6f;
    lastUs = nowUs;
    if (dt > 0.1f) dt = 0.1f;

    // 摇杆：左右转身、上下俯仰
    static float fx = 0.0f, fy = 0.0f;
    fx += (axisNorm(analogRead(JOY_X_PIN)) - fx) * 0.28f;
    fy += (axisNorm(analogRead(JOY_Y_PIN)) - fy) * 0.28f;
    g_yaw -= fx * 0.55f * dt;
    if (g_yaw > 6.2831853f) g_yaw -= 6.2831853f;
    if (g_yaw < 0.0f)       g_yaw += 6.2831853f;
    g_pitch -= fy * 0.38f * dt;
    if (g_pitch > 1.0f)  g_pitch = 1.0f;
    if (g_pitch < -1.0f) g_pitch = -1.0f;

    // ADC 按键：沿视线方向前进 / 后退（含俯仰）
    const int8_t key = readMove();
    if (key >= 0) {
        const float step = (key == 1 ? 1.0f : -1.0f) * 1.45f * dt;
        const float cp = cosf(g_pitch);
        g_eyeX += sinf(g_yaw) * cp * step;
        g_eyeY += sinf(g_pitch) * step;
        g_eyeZ += cosf(g_yaw) * cp * step;
        // 高度软限制，避免低头前进穿入地面或抬头飞出场景
        if (g_eyeY < 0.30f) g_eyeY = 0.30f;
        if (g_eyeY > 8.0f)  g_eyeY = 8.0f;
    }

    if (Serial.available()) {
        int c = Serial.read();
        if (c == 's' || c == 'S') {
            Serial.printf("viewer: fps=%u tris=%u/%u eye=(%.2f, %.2f, %.2f) yaw=%.2f pitch=%.2f\n",
                          (unsigned)g_fps, (unsigned)r3::g_statTri, (unsigned)r3::g_statInView,
                          g_eyeX, g_eyeY, g_eyeZ, g_yaw, g_pitch);
        } else if (c == 'p' || c == 'P') {
            g_shotReq = true;
        }
    }

    uint16_t* back = panel::fb[g_cur];
    r3::g_fb = back;
    r3::beginFrameRGB((int)model::SKY_R0, (int)model::SKY_G0, (int)model::SKY_B0,
                      (int)model::SKY_R1, (int)model::SKY_G1, (int)model::SKY_B1);
    r3::setCameraEye(g_eyeX, g_eyeY, g_eyeZ, g_yaw, g_pitch, model::FOV_Y);
    r3::drawScene(model::g_mesh, model::MESH_OPAQUE, model::MESH_COUNT);

    char buf[24];
    r3::fillRect(0, 0, 78, 20, R3_RGB(16, 16, 18));
    snprintf(buf, sizeof(buf), "FPS %u", (unsigned)g_fps);
    r3::drawText(3, 3, buf, R3_RGB(240, 232, 200));
    snprintf(buf, sizeof(buf), "T%u/%u", (unsigned)r3::g_statTri, (unsigned)r3::g_statInView);
    r3::drawText(3, 11, buf, R3_RGB(150, 200, 170));

    tickFps();
    lcd.wait();
    lcd.push(back, r3::SCR_PIX);
    g_cur ^= 1;

    if (g_shotReq) {
        g_shotReq = false;
        lcd.wait();                 // 等 DMA 读完 back 后再从该缓冲取图
        sendScreenshot(back);
    }
}