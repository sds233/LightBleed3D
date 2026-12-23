
// =====================================================================
//  gfx.h -- 3D 软件光栅渲染引擎（零硬件依赖）
//
//  本层不负责屏幕尺寸、像素发送方式或 DMA 调度，只负责把三角形绘制到
//  uint16_t RGB565 帧缓冲，并由深度缓冲决定遮挡关系。
//
//  渲染管线：
//    整件剔除（包围球 vs 视锥；天空盒跳过远裁剪）
//      -> 世界空间背面剔除（顶点变换前执行，节省 9 次乘加）
//      -> 不透明件按中心视图深度由近到远排序，天空盒置末（减少重复写入）
//      -> 视图变换 + 三角形级近/远平面剔除
//      -> 顶点着色（光照）或面着色
//      -> 近平面裁剪（Sutherland-Hodgman）
//      -> 透视投影（单次除法）+ 包围盒剔除
//      -> 扫描线光栅化 + 1/z 深度测试（可选 Gouraud 颜色插值）
//      -> 描边后处理（深度 + 件 id 边缘检测）
//
//  运行时可通过全局变量切换：平面着色 / 顶点插值、光照开关、雾开关与范围、
//  渲染距离、白模 / 线框 / 描边，详见 R3F_* 与 g_farZ / g_fogNear。
//
//  半透明：alpha < 255 的件在所有不透明件之后单独绘制一遍，由远到近，
//  参与深度测试但不写入深度。清单在烘焙时按 alpha 分组，第二遍只遍历尾部。
//
//  字库内置在本文件末尾（5x7 点阵，40 个字符，560 B），不依赖外部库。
// =====================================================================
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <esp_heap_caps.h>    // 仅用于将可选遮挡工作区分配到外部 PSRAM（见 occEnsure）
#endif

// 2D LOD 卡片资产：每件包含一张 16x16 1-bit 剪影、平均反照率、平均亮度与
// 真实包围球半径。数据为 const，存放于 flash，不占 RAM。
//
// 未提供 card_data.h 时（例如仅取用引擎源码），关闭 2D 卡片路径：CARD_COUNT
// 为 0，所有件始终按完整网格绘制。
#if defined(__has_include)
#  if __has_include("card_data.h")
#    include "card_data.h"
#  endif
#endif
#ifndef CARD_COUNT
#define CARD_N      16
#define CARD_DIRS   2
#define CARD_COUNT  0
static const uint16_t CARD_MASK[1][CARD_DIRS][CARD_N] = {{{0}}};
static const uint16_t CARD_RAD[1] = { 0 };
static const uint8_t  CARD_RGB[1][3] = {{0, 0, 0}};
static const uint16_t CARD_SH[1] = { 0 };
#endif

// 剔除优先级：每件 1 字节（0 结构 / 1 普通 / 2 小件），由离线工具烘焙。
//
// 仅按包围球半径判断会误剔结构件：墙体在资产中被拆分为窗下墙、窗上墙、窗框、
// 门框、窗台板等多件，半径约 0.8~1.1 m，按半径规则会在 8~20 m 被当作小件剔除，
// 导致远处墙面出现通向天空板的空洞。优先级以数据形式显式指定类别，避免按半径
// 推断语义。
//
// 未提供 cull_data.h 时（例如独立编译引擎），所有件退化为普通件，使用仅按半径
// 的规则，不引入第二套剔除路径。
#if defined(__has_include)
#  if __has_include("cull_data.h")
#    include "cull_data.h"
#  endif
#endif
#ifndef CULL_COUNT
#define CULL_COUNT  0
#define CULL_STRUCT 0
#define CULL_NORMAL 1
#define CULL_TINY   2
static const uint8_t CULL_CLS[1] = { 1 };
#endif

// ---------------------------------------------------------------- 字库
// 5x7 基准点阵，40 个字符：0-9、A-Z、.、-、:、空格
// 存储方式：每字符 7 行，每行一个 uint16，bit i 对应第 i 列（i = 0 为最左列）
struct Font {
    uint8_t h, w, adv;
    const uint16_t* bits;
};

namespace r3font {

enum { FONT_CHARS = 40 };

// 字符顺序
static const char FONT_INDEX[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ.-: ";

// ---- 7 px   字宽 5  步进 6
static const uint16_t G07[280] = {
  0x000E,0x0011,0x0019,0x0015,0x0013,0x0011,0x000E,0x0004,0x0006,0x0004,0x0004,0x0004,
  0x0004,0x000E,0x000E,0x0011,0x0010,0x000C,0x0002,0x0001,0x001F,0x001F,0x0008,0x0004,
  0x0008,0x0010,0x0011,0x000E,0x0008,0x000C,0x000A,0x0009,0x001F,0x0008,0x0008,0x001F,
  0x0001,0x000F,0x0010,0x0010,0x0011,0x000E,0x000C,0x0002,0x0001,0x000F,0x0011,0x0011,
  0x000E,0x001F,0x0010,0x0008,0x0004,0x0002,0x0002,0x0002,0x000E,0x0011,0x0011,0x000E,
  0x0011,0x0011,0x000E,0x000E,0x0011,0x0011,0x001E,0x0010,0x0008,0x0006,0x000E,0x0011,
  0x0011,0x001F,0x0011,0x0011,0x0011,0x000F,0x0011,0x0011,0x000F,0x0011,0x0011,0x000F,
  0x000E,0x0011,0x0001,0x0001,0x0001,0x0011,0x000E,0x0007,0x0009,0x0011,0x0011,0x0011,
  0x0009,0x0007,0x001F,0x0001,0x0001,0x000F,0x0001,0x0001,0x001F,0x001F,0x0001,0x0001,
  0x000F,0x0001,0x0001,0x0001,0x000E,0x0011,0x0001,0x001D,0x0011,0x0011,0x001E,0x0011,
  0x0011,0x0011,0x001F,0x0011,0x0011,0x0011,0x000E,0x0004,0x0004,0x0004,0x0004,0x0004,
  0x000E,0x001C,0x0008,0x0008,0x0008,0x0008,0x0009,0x0006,0x0011,0x0009,0x0005,0x0003,
  0x0005,0x0009,0x0011,0x0001,0x0001,0x0001,0x0001,0x0001,0x0001,0x001F,0x0011,0x001B,
  0x0015,0x0015,0x0011,0x0011,0x0011,0x0011,0x0013,0x0015,0x0015,0x0019,0x0011,0x0011,
  0x000E,0x0011,0x0011,0x0011,0x0011,0x0011,0x000E,0x000F,0x0011,0x0011,0x000F,0x0001,
  0x0001,0x0001,0x000E,0x0011,0x0011,0x0011,0x0015,0x0009,0x0016,0x000F,0x0011,0x0011,
  0x000F,0x0005,0x0009,0x0011,0x001E,0x0001,0x0001,0x000E,0x0010,0x0010,0x000F,0x001F,
  0x0004,0x0004,0x0004,0x0004,0x0004,0x0004,0x0011,0x0011,0x0011,0x0011,0x0011,0x0011,
  0x000E,0x0011,0x0011,0x0011,0x0011,0x0011,0x000A,0x0004,0x0011,0x0011,0x0011,0x0015,
  0x0015,0x001B,0x0011,0x0011,0x0011,0x000A,0x0004,0x000A,0x0011,0x0011,0x0011,0x0011,
  0x000A,0x0004,0x0004,0x0004,0x0004,0x001F,0x0010,0x0008,0x0004,0x0002,0x0001,0x001F,
  0x0000,0x0000,0x0000,0x0000,0x0000,0x000C,0x000C,0x0000,0x0000,0x0000,0x001F,0x0000,
  0x0000,0x0000,0x0000,0x000C,0x000C,0x0000,0x000C,0x000C,0x0000,0x0000,0x0000,0x0000,
  0x0000,0x0000,0x0000,0x0000,
};

static const Font g_font[] = {
  { 7, 5, 6, G07 },
};

#ifndef FONT_PX
#define FONT_PX 7
#endif

}  // namespace r3font

// 热点函数放入 IRAM：光栅化内层循环每帧执行数十万条指令，从 flash cache 取指
// 会产生可见开销。IRAM_ATTR 由 Arduino 平台头提供；本文件不主动包含平台头，
// 非 Arduino 构建下自动退化为空宏，以保持可移植性。
#if defined(ARDUINO_ARCH_ESP32) && defined(IRAM_ATTR)
#define R3_HOT IRAM_ATTR
#define R3_AI __attribute__((always_inline))
#else
#define R3_HOT
#define R3_AI
#endif

namespace r3 {

// 32 位写入时禁止编译器按严格别名规则优化（用于帧缓冲与描边缓冲的双像素写）
typedef uint32_t r3_u32a __attribute__((may_alias));

#if R3_PROF
// ---- 临时性能剖析（仅在 bench 剖析构建中启用，正式固件不编译） ----
static uint32_t g_rp[16];
enum { RP_LOOP = 0, RP_SHADE, RP_EMIT, RP_PROJ, RP_PLANE, RP_RAST, RP_SPAN, RP_PIX,
       RP_OUTLINE, RP_PIN, RP_VCHIT, RP_VCMISS, RP_CLEAR, RP_PCALL, RP_FXG, RP_FXP, RP_N };
static inline uint32_t rpCyc() { uint32_t c; __asm__ __volatile__("rsr.ccount %0" : "=a"(c)); return c; }
#define RP_ADD(idx, t0) do { g_rp[idx] += (rpCyc() - (t0)); } while (0)
#endif

// ---------------------------------------------------------------- 配置
enum {
    SCR_W = 160,
    SCR_H = 128,
    SCR_PIX = SCR_W * SCR_H,
};

// 顶点定点 -> 世界单位
#define R3_VTX_SCALE   (1.0f / 1024.0f)

#define R3_NEAR_Z      0.12f
#define R3_MAX_FAR     32.0f     // 渲染距离上限（顶点位置为 int16，可表示范围约 ±31.99 m）

// 深度缓冲使用 1/z 定点：q = R3_DEPTH_K / z，q 越大越近，0 表示无穷远。
// 上限取 65000 而非 65535：近平面附近浮点插值存在千分之几的误差，若达到 65535
// 后继续增大，截断回 uint16 会溢出为 0，使该像素深度变为最远，被后方物体覆盖，
// 表现为近处墙面出现闪烁黑点。
#define R3_DEPTH_MAX   65000
#define R3_DEPTH_K     ((float)R3_DEPTH_MAX * R3_NEAR_Z)

// 光照参数。室内：环境光占比高（白墙相互反射），直射光比例低。
#define R3_AMB         0.600f
#define R3_DIF         0.500f
#define R3_SKY         0.130f

// 视角相关光（见 shadeApply 的说明）
#define R3_HEAD        0.100f
#define R3_HEAD_R      9.0f
#define R3_RIM         0.060f

#define R3_SHADE_MAX   1.23f     // = AMB + DIF + SKY
#define R3_GAMMA       0.60f     // <1 = 提亮暗部
#define R3_LUT_N       512

// 房间位：bit0..3 为房间编号（仅 HUD 使用），bit7 为天空盒标记。
#define R3_ROOM_SKY    0x80

// ---------------------------------------------------------------- 运行时开关
// 以下开关均为全局变量，可在运行时通过串口命令修改，无需重新编译，便于在同一
// 固件上对比平面/插值着色、描边开关及不同渲染距离。
enum : uint16_t {
    R3F_LIGHT   = 1u << 0,   // 方向光 + 视角相关光
    R3F_FOG     = 1u << 1,   // 雾
    R3F_GOURAUD = 1u << 2,   // 顶点光照插值（关闭时为平面着色，每个面单色）
    R3F_OUTLINE = 1u << 3,   // 深度 + 件 id 边缘检测描边
    R3F_WHITE   = 1u << 4,   // 白模：忽略反照率
    R3F_WIRE    = 1u << 5,   // 纯线框
};

// 引擎默认标志：仅启用 R3F_LIGHT，即逐面光照 + 透视投影 + 光栅化 + 1/z 深度测试，
// 不启用雾、描边、插值、白模与线框。场景层（LightBleed.ino）会在切换场景时
// 按场景覆盖这些标志；此处仅为未调用场景层时的初始值。
static uint16_t g_flags = R3F_LIGHT;

static float   g_farZ      = 26.0f;   // 渲染距离基准（m），见 farZFor()
static float   g_fogNear   = 8.0f;    // 雾起点（视图空间 z）
static float   g_fogFar    = 24.0f;   // 雾终点，达到该距离后完全变为雾色

// ---------------------------------------------------------------- 按尺寸剔除
// 三角形的距离剔除阈值取决于其尺寸，而非材质：
//
//   大面（墙体、天花板）：远处仍占较大屏幕面积，剔除会造成明显缺失，
//   因此不按距离剔除，仅在包围球离开视锥时跳过。
//   小件（杯子等）：远处投影仅 1~2 像素，提前剔除可省去变换、裁剪与扫描线
//   设置开销，对画面几乎无影响。
//
// 全局 farZ 无法区分两类物体：大面会先被剔除而小件保留。此外，资产中的墙体被
// 拆分为多块，单块半径可能仅约 1 m，无法仅凭尺寸识别为结构件。因此 farZFor()
// 只负责第 1 级（普通件）；结构件与小件的距离由 cullFarZ() 按优先级表决定。
#define R3_SIZE_REF    2.0f   // 参考半径（m）：达到该尺寸时使用完整的 g_farZ
#define R3_SIZE_MIN    0.5f   // 最小系数：更小的件剔除距离不低于 0.5 * farZ
#define R3_SIZE_KEEP   3.0f   // 半径 >= 该值为大件，不按距离剔除

static uint16_t g_statMeshDraw = 0;   // 实际提交的件数
static uint16_t g_statMeshCull = 0;   // 被包围球剔除的件数
static uint16_t g_statMeshDist = 0;   // 其中因距离过远或尺寸过小被剔除的件数

// ---------------------------------------------------------------- 剔除优先级
// 共三级，每件的类别由 cull_data.h 烘焙给出：
//
//   0 结构  墙 / 地板 / 天花 / 门窗套 / 天空盒
//           仅做视锥与遮挡剔除，不按渲染距离剔除，不替换为 2D 卡片。
//   1 普通  沙发 / 桌 / 柜 / 窗
//           按尺寸使用 farZFor()，并可使用 2D 卡片（g_cardDist / g_cardMaxPx）。
//   2 小件  杯子 / 书 / 花瓶 / 摆件
//           判定条件：包围球半径 <= 0.28 m 且包围盒最长边 <= 0.50 m。
//           卡片距离与像素上限按普通件的 0.9 倍 / 1.2 倍计算，更早替换为卡片。
//
// 关闭 g_cullPriOn 后所有件退化为第 1 级规则（仅按半径），便于 A/B 对比。
static bool  g_cullPriOn = true;      // 串口 `i` 开关
// 小件强剔除距离（m）。小件档直接使用该值作为退场距离，不再乘以尺寸系数，
// 以保证参数与实际生效距离一致。
//
// 默认 14 m。小件在该距离前已替换为 2D 卡片（距离 = 0.9 * g_cardDist），
// 因此该值主要限制卡片的可见距离，不影响光栅化面数。
static float g_tinyFarZ  = 14.0f;     // 强剔除距离（m），串口 `P`/`O` 每次调整 ±1 m
// 场景级剔除表与卡片表：默认使用室内烘焙表（g_cullClsTbl == nullptr，
// g_cardTblOk == true）。户外场景没有 2D 卡片表，切换场景时由 .ino 设置
// g_cardTblOk = false，并将 g_cullClsTbl 指向对应场景的剔除表。
static const uint8_t* g_cullClsTbl = nullptr;
static int  g_cullClsN = 0;
static bool g_cardTblOk = true;
// 小件卡片参数由普通件派生：距离 × 0.9，像素上限 × 1.2。
// 这样串口 `N`/`M`（卡片距离）与 `n`/`m`（像素上限）仍统一控制所有档位。
// 采用 0.9/1.2 而非更激进的 0.6/1.6：卡片已覆盖远距离场景，继续缩小距离
// 对面数收益有限，却会把 5 m 处仍有约 20 像素的物体替换为单色块。
#define R3_TINY_CARD_D 0.9f
#define R3_TINY_CARD_P 1.2f

static uint16_t g_statClsDraw[3] = { 0, 0, 0 };   // 本帧各类提交件数
static uint16_t g_statClsCull[3] = { 0, 0, 0 };   // 本帧各类被剔除件数（视锥 + 距离）
static uint16_t g_statClsDist[3] = { 0, 0, 0 };   // 其中因距离过远被剔除的件数
static uint16_t g_statClsCard[3] = { 0, 0, 0 };   // 本帧各类走卡片件数

// 雾色取自天空盒地平线亮度，使远处物体与天空自然融合，避免出现可见边界。
static int g_fogR = 198, g_fogG = 208, g_fogB = 220;

// ---------------------------------------------------------------- 基础类型
struct Vec3 { float x, y, z; };

// 3x4 矩阵：行主序，m[r*4+c]，c = 3 为平移列
struct Mat34 { float m[12]; };

// 顶点：12 字节。位置 int16（1/1024 单位）、法线 int8（/127 编码）、反照率 uint8
struct MeshVtx {
    int16_t x, y, z;
    int8_t  nx, ny, nz;
    uint8_t r, g, b;
};
static_assert(sizeof(MeshVtx) == 12, "MeshVtx must be 12 bytes");

// 网格：顶点已按三角面展开（每 3 个一组），无需索引。
//
// 顶点直接烘焙到世界空间，静态场景无需每帧对每个顶点做矩阵变换。
// 附带包围球，用于整件剔除，剔除粒度为一个物体。
//
// room：bit0..3 为房间编号（仅 HUD 使用），bit7 为天空盒标记（跳过远裁剪）。
// alpha：255 为不透明；< 255 在所有不透明件之后单独绘制，仅做深度测试，不写深度。
struct Mesh {
    const MeshVtx* vtx;
    uint16_t vcount;         // 3 的倍数
    int16_t  cx, cy, cz;     // 包围球中心（1/1024 单位）
    int16_t  rad;            // 包围球半径（1/1024 单位）
    uint8_t  room;
    uint8_t  alpha;
};

enum { ROOM_LIVING = 1, ROOM_BEDROOM = 2, ROOM_KITCHEN = 4, ROOM_HALL = 8,
       ROOM_ALL = 15 };

// ---------------------------------------------------------------- 全局状态
static uint16_t* g_fb = nullptr;      // 帧缓冲（已字节交换的 RGB565）
static uint16_t* g_zb = nullptr;      // 深度缓冲，1/z 定点，0 表示最远
// 户外亚 LSB 深度小数位：与 g_zb 逐像素对应，保存深度平面 q4 小数部分的高 8 位
// （分辨率 1/256 个深度 LSB）。仅在 g_litOutdoor 的像素循环中读写，室内路径不访问，
// 以保证室内输出逐位不变。贴面与基底 1/z 差不足 1 LSB 时用于区分先后，
// 避免 floor(q4>>10) 相等时结果取决于绘制顺序而产生随视角变化的闪烁。
static uint8_t s_zf[SCR_PIX];
static bool g_litOutdoor = false;     // 户外渲染分支总开关（提前定义于此，供 beginFrameRGB 使用）
static uint16_t* g_mid = nullptr;     // 件 id 缓冲（描边用），0 为背景（16 位，支持超过 255 件）
// 本帧是否写入 g_mid。描边关闭时逐像素写件 id 没有用途，跳过可省去 40 KB 写带宽
// 与一次 memset。drawScene() 每次根据 R3F_OUTLINE 设置该指针，光栅内层仅做指针比较。
static uint16_t* g_midAct = nullptr;
// 描边关闭时户外透视校正 Gouraud 使用的临时件 id 行：使逐像素循环可以无条件写入
// mid[i]，避免热循环中的判空分支；该行内容不会被读取。
static uint16_t  s_midScratch[SCR_W];

// 准心像素归属：光栅化时记录最终写入屏幕中心像素的件。
//
// 不采用"读取中心像素深度、反推 3D 点、再判断所属包围球"的方案：包围球为件级
// 近似，大于实际几何，指向沙发靠背时可能命中沙发包围球内并不存在几何的像素，
// 导致准心变色并显示拾取提示，但画面中没有可见高亮。
//
// 光栅化本身逐像素执行深度测试，记录胜出的件即可得到像素级精确结果，且不增加
// 内存：深度测试单调递增，帧末保留的必然是中心像素对应的件，遮挡关系与渲染一致。
//
// 代价：每个三角形每条扫描线一次 y 比较，仅中心行进入分支体。
static const Mesh* g_curMesh  = nullptr;   // 正在画的件
static const Mesh* g_pickMesh = nullptr;   // 屏幕正中心那一像素的归属

// 描边脏矩形：逐行记录本帧实际写入的 x 范围，outlinePass 仅扫描这些像素。
// 全屏扫描需要读写 40 KB，而室内场景中近处地面外及门洞背景等区域不会产生边缘。
static int16_t  g_rowMin[SCR_H];
static int16_t  g_rowMax[SCR_H];
// 户外补洞本趟已补像素位图（仅保留当前行与上一行，每行 160 bit = 5 个 u32）：
// 补洞仅读取原始深度/颜色，新补出的像素不再作为后续像素的邻接实体，
// 消除与扫描顺序相关的级联补洞。
static uint32_t s_pinRow[3][(SCR_W + 31) / 32];
static int      g_spanY0 = SCR_H;   // 有内容的 y 范围 [Y0, Y1], Y1 < Y0 = 空
static int      g_spanY1 = -1;

// 雾表重建签名（浮点参数无法放入位掩码，单独比较）
static uint16_t g_fogSigFlags = 0xFFFF;
static float    g_fogSigNear = -1.0f, g_fogSigFar = -1.0f;

static float     g_cx, g_cy, g_focal, g_invFocal;
static Mat34     g_view;
static Vec3      g_lightWorld = { -0.16f, 0.86f, -0.48f };

static Vec3  g_eyePos;
static Vec3  g_camFwd, g_camRight, g_camUp;
static float g_tanX = 1.0f, g_tanY = 1.0f;
// 侧面剔除阈值：比 g_tanX/g_tanY 宽 2 个像素，推导见 applyView。
static float g_tanXm = 1.0f, g_tanYm = 1.0f;

// 统计
static uint16_t g_statTri = 0;        // 本帧实际光栅化的三角形
static uint32_t g_statPix = 0;        // 本帧通过深度测试写入的像素数
static uint32_t g_statPixIter = 0;    // 本帧扫描线内层循环迭代次数（含被深度测试拒绝的像素）
static uint32_t g_statSpan = 0;       // 本帧实际刷出的扫描线行数
static uint32_t g_statTriIn = 0;      // 本帧进入管线的三角形数（背面剔除前）
// 本帧实际开始的扫描线行数。光栅化耗时主要随行数增长：每行需计算左右端点、
// 两次 ceil 取整与边界夹取，当每行仅覆盖少量像素时，固定开销高于像素循环本身。
// 单独统计该值用于区分像素迭代数与行数对耗时的影响。
static uint16_t g_statInView = 0;     // 位于视锥内且正面朝向的三角形数（进入管线）
static uint16_t g_meshId = 1;         // 当前网格的描边 id（0 为背景）
// 每件分配一个 id；16 位回绕时跳过 0，避免该件被当作背景而不参与描边。
static R3_AI inline void nextMeshId() {
    g_meshId++;
    if (g_meshId == 0) g_meshId = 1;
}

// 2D LOD 状态（见 drawCard）。在此声明以便 beginFrameRGB() 清零统计。
static bool     g_cardOn   = true;    // 总开关
static float    g_cardDist = 4.5f;    // 视图空间 z 不到这个距离的件不换卡片
// 卡片替换的直接判据是投影尺寸，而非距离：仅当物体投影足够小时才替换为卡片。
// 若只按距离判断，3 m × 3 m 的墙板（半径 2.12 m）在 9.4 m 处会被替换为 44×44
// 的实心矩形剪影，遮挡门洞。因此要求投影半边长 <= g_cardMaxPx 才替换。
static float    g_cardMaxPx = 12.0f;  // 方片半边长上限（像素）
static uint16_t g_statCard     = 0;   // 本帧走卡片的件数
static uint32_t g_statCardPix  = 0;   // 本帧卡片真正写进缓冲的像素
static uint32_t g_statCardSave = 0;   // 本帧因改用 2D 卡片而省去的三角形数

// ---------------------------------------------------------------- 颜色
// ST7735 通过 SPI 发送 RGB565 时高字节在前，帧缓冲直接保存字节交换后的 565，
// 避免在内层循环中逐像素交换。
static R3_AI inline uint16_t packRGB(int r, int g, int b) {
    return (uint16_t)((r & 0xF8) | (g >> 5) | ((g & 0x1C) << 11) | ((b & 0xF8) << 5));
}

#define R3_RGB(r, g, b) r3::packRGB((r), (g), (b))

// ---------------------------------------------------------------- 数学
static inline Vec3 v3(float x, float y, float z) { Vec3 r = {x, y, z}; return r; }
static inline float vdot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline Vec3 vcross(const Vec3& a, const Vec3& b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline Vec3 vnorm(const Vec3& a) {
    float l = vdot(a, a);
    if (l < 1e-12f) return v3(0.0f, 1.0f, 0.0f);
    float s = 1.0f / sqrtf(l);
    return v3(a.x * s, a.y * s, a.z * s);
}

static inline const Mat34& viewMatrix() { return g_view; }

// 雾按逐像素的真实距离计算，而非在顶点上整体染色：同一面 5 m 长的墙，
// 近端 2 m、远端 7 m，若只使用单一雾浓度，整面会被染成同一颜色。
// 逐像素雾浓度直接由深度缓冲中的 1/z 得出。
//
// 每像素计算 z = K/q 需要除法，开销较高；因此将 q（1/z 定点）到雾浓度的映射
// 预计算为 256 项查找表。索引 = (q - qFar) * mul >> 16，仅两次整数乘法。
enum { R3_FOG_LUT_N = 256 };
static uint16_t g_fogLut[R3_FOG_LUT_N];   // 0（无雾）.. 256（全雾）
static int      g_fogQFar   = 0;          // 对应 fogFar 的 1/z 定点值
static int      g_fogSpan   = 1;          // qNear - qFar
static int      g_fogMul    = 0;          // 255<<16 / span
static bool     g_fogMono   = true;       // 雾浓度随 q 单调不增（快路径据此做阈值判定）
static int      g_fogZeroQ  = 0;          // 雾浓度为 0 的最小 q（不存在时为 R3_DEPTH_MAX + 1）
static int      g_fogFullQ  = 0;          // 雾浓度为 256 的最大 q（不存在时为 -1）
static bool     g_fogOn     = false;
// 天空盒不参与雾：其距离约 28 m，若叠加雾会整体变为雾色，破坏天空渐变。
// 该标志逐件设置，光栅内层只读取一次。
static bool     g_noFogMesh = false;
static uint16_t g_fogR5, g_fogG6, g_fogB5; // 雾色的 5/6/5 分量

static R3_AI inline int fogAt(uint16_t q);
static void buildFogLut() {
    g_fogSigFlags = (uint16_t)(g_flags & R3F_FOG);
    g_fogSigNear = g_fogNear;
    g_fogSigFar  = g_fogFar;
    g_fogOn = (g_flags & R3F_FOG) != 0;
    g_fogR5 = (uint16_t)(g_fogR >> 3);
    g_fogG6 = (uint16_t)(g_fogG >> 2);
    g_fogB5 = (uint16_t)(g_fogB >> 3);
    g_fogMono = true;
    g_fogZeroQ = R3_DEPTH_MAX + 1;
    g_fogFullQ = -1;
    if (!g_fogOn) return;

    // q = R3_DEPTH_K / z：远处 q 小，近处 q 大
    float qFar  = R3_DEPTH_K / g_fogFar;    // 雾终点 -> 表头
    float qNear = R3_DEPTH_K / g_fogNear;   // 雾起点 -> 表尾
    if (qNear <= qFar + 1.0f) qNear = qFar + 1.0f;
    g_fogQFar = (int)(qFar + 0.5f);
    g_fogSpan = (int)(qNear + 0.5f) - g_fogQFar;
    if (g_fogSpan < 1) g_fogSpan = 1;
    g_fogMul = (int)((255.0 * 65536.0) / (double)g_fogSpan);

    const float invR = 1.0f / (g_fogFar - g_fogNear);
    for (int i = 0; i < R3_FOG_LUT_N; i++) {
        float q = (float)g_fogQFar + (float)g_fogSpan * ((float)i / (float)(R3_FOG_LUT_N - 1));
        float z = R3_DEPTH_K / q;
        float f = (z - g_fogNear) * invR;
        if (f <= 0.0f) f = 0.0f;
        if (f >= 1.0f) f = 1.0f;
        g_fogLut[i] = (uint16_t)(f * 256.0f + 0.5f);
    }
    // q 越大距离越近、雾越淡，表值随下标单调不增。参数正常时通过二分求出
    // 全雾/无雾阈值，光栅行首只需两次比较即可确定雾形态，与 fogAt 逐位等价。
    for (int i = 1; i < R3_FOG_LUT_N; i++) {
        if (g_fogLut[i] > g_fogLut[i - 1]) { g_fogMono = false; break; }
    }
    if (g_fogMono) {
        int lo = 0, hi = R3_DEPTH_MAX + 1;
        while (lo < hi) {
            const int mid = (lo + hi) >> 1;
            if (fogAt((uint16_t)mid) == 0) hi = mid; else lo = mid + 1;
        }
        g_fogZeroQ = lo;
        lo = 0; hi = R3_DEPTH_MAX + 1;
        while (lo < hi) {
            const int mid = (lo + hi) >> 1;
            if (fogAt((uint16_t)mid) == 256) lo = mid + 1; else hi = mid;
        }
        g_fogFullQ = lo - 1;
    }
}

// q（1/z 定点）-> 雾浓度 0..256
static R3_AI inline int fogAt(uint16_t q) {
    int d = (int)q - g_fogQFar;
    if (d < 0) d = 0; else if (d > g_fogSpan) d = g_fogSpan;
    return (int)g_fogLut[(d * g_fogMul) >> 16];
}

// 将已字节交换的 565 颜色按 f（0..256）混合到雾色；f == 0 时原样返回。
static inline uint16_t fogMix565(uint16_t c, int f) {
    uint16_t v = (uint16_t)((c >> 8) | (c << 8));
    int r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
    r += (((int)g_fogR5 - r) * f) >> 8;
    g += (((int)g_fogG6 - g) * f) >> 8;
    b += (((int)g_fogB5 - b) * f) >> 8;
    if (r < 0) r = 0; else if (r > 31) r = 31;
    if (g < 0) g = 0; else if (g > 63) g = 63;
    if (b < 0) b = 0; else if (b > 31) b = 31;
    uint16_t o = (uint16_t)((r << 11) | (g << 5) | b);
    return (uint16_t)((o >> 8) | (o << 8));
}

// 单通道最终值：反照率 × 亮度。雾在此步骤之后逐像素叠加，见 fogMix565。
static R3_AI inline int shadeChan(int alb, int sh) {
    int v = (alb * sh) >> 8;
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

// ---------------------------------------------------------------- 色调映射表
// sh（0..R3_SHADE_MAX）-> 0..255，曲线为 pow(sh / SHADE_MAX, R3_GAMMA)。
//
// 每个顶点一次乘法加一次查表；表在开关变化时重建，运行时无额外开销。
//
// 关闭 R3F_LIGHT 时整表填 255，顶点色等于反照率原样输出。
static uint8_t g_shadeLut[R3_LUT_N];
static bool    g_lutReady = false;
static uint8_t g_lutSig = 0xFF;

static inline uint8_t lutSignature() {
    return (uint8_t)(g_flags & R3F_LIGHT);
}

static void buildShadeLut() {
    const float step = R3_SHADE_MAX / (float)(R3_LUT_N - 1);
    const bool  lit  = (g_flags & R3F_LIGHT) != 0;
    for (int i = 0; i < R3_LUT_N; i++) {
        float v;
        if (!lit) {
            v = 255.0f;
        } else {
            float s = (float)i * step / R3_SHADE_MAX;
            float t = powf(s, R3_GAMMA);
            v = t * 255.0f;
        }
        g_shadeLut[i] = (uint8_t)(v > 255.0f ? 255.0f : v);
    }
    g_lutReady = true;
    g_lutSig = lutSignature();
}

// 户外光照的色调映射表（定义见 shadeScalar 之后）
static void buildOutLut();

// 固定查找表声明为 const 并存放于 flash，节省约 741 B 内部 DRAM。
static const uint8_t g_c6Lut[256] = {      // 8 位 -> 6 位颜色：(v * 63 + 127) / 255 查表
    0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,
    4,4,4,5,5,5,5,6,6,6,6,7,7,7,7,8,
    8,8,8,9,9,9,9,10,10,10,10,11,11,11,11,12,
    12,12,12,13,13,13,13,14,14,14,14,15,15,15,15,16,
    16,16,16,17,17,17,17,18,18,18,18,19,19,19,19,20,
    20,20,20,21,21,21,21,21,22,22,22,22,23,23,23,23,
    24,24,24,24,25,25,25,25,26,26,26,26,27,27,27,27,
    28,28,28,28,29,29,29,29,30,30,30,30,31,31,31,31,
    32,32,32,32,33,33,33,33,34,34,34,34,35,35,35,35,
    36,36,36,36,37,37,37,37,38,38,38,38,39,39,39,39,
    40,40,40,40,41,41,41,41,42,42,42,42,42,43,43,43,
    43,44,44,44,44,45,45,45,45,46,46,46,46,47,47,47,
    47,48,48,48,48,49,49,49,49,50,50,50,50,51,51,51,
    51,52,52,52,52,53,53,53,53,54,54,54,54,55,55,55,
    55,56,56,56,56,57,57,57,57,58,58,58,58,59,59,59,
    59,60,60,60,60,61,61,61,61,62,62,62,62,63,63,63,
};
static const uint8_t s_isqrt[485] = {      // floor(sqrt(i)), 0..22^2 光晕行半径表
    0,1,1,1,2,2,2,2,2,3,3,3,3,3,3,3,4,4,4,4,
    4,4,4,4,4,5,5,5,5,5,5,5,5,5,5,5,6,6,6,6,
    6,6,6,6,6,6,6,6,6,7,7,7,7,7,7,7,7,7,7,7,
    7,7,7,7,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,
    8,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,
    10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,10,
    10,11,11,11,11,11,11,11,11,11,11,11,11,11,11,11,11,11,11,11,
    11,11,11,11,12,12,12,12,12,12,12,12,12,12,12,12,12,12,12,12,
    12,12,12,12,12,12,12,12,12,13,13,13,13,13,13,13,13,13,13,13,
    13,13,13,13,13,13,13,13,13,13,13,13,13,13,13,13,14,14,14,14,
    14,14,14,14,14,14,14,14,14,14,14,14,14,14,14,14,14,14,14,14,
    14,14,14,14,14,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,
    15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,16,16,16,16,
    16,16,16,16,16,16,16,16,16,16,16,16,16,16,16,16,16,16,16,16,
    16,16,16,16,16,16,16,16,16,17,17,17,17,17,17,17,17,17,17,17,
    17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,17,
    17,17,17,17,18,18,18,18,18,18,18,18,18,18,18,18,18,18,18,18,
    18,18,18,18,18,18,18,18,18,18,18,18,18,18,18,18,18,18,18,18,
    18,19,19,19,19,19,19,19,19,19,19,19,19,19,19,19,19,19,19,19,
    19,19,19,19,19,19,19,19,19,19,19,19,19,19,19,19,19,19,19,19,
    20,20,20,20,20,20,20,20,20,20,20,20,20,20,20,20,20,20,20,20,
    20,20,20,20,20,20,20,20,20,20,20,20,20,20,20,20,20,20,20,20,
    20,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,
    21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,
    21,21,21,21,22,
};
// 引擎初始化。使用前必须调用一次；不能依赖全局构造顺序。
static void initEngine() {
    buildShadeLut();
    buildOutLut();
    buildFogLut();
    // 描边脏矩形：行范围使用 g_spanY0/Y1 标记是否有效，行内范围在此初始化。
    for (int y = 0; y < SCR_H; y++) { g_rowMin[y] = 32767; g_rowMax[y] = -1; }
    g_spanY0 = SCR_H; g_spanY1 = -1;
}

// 参数变化时重建查找表。串口修改开关后每帧调用一次，开销为若干次比较。
static inline void syncEngine() {
    if (!g_lutReady || g_lutSig != lutSignature()) buildShadeLut();
    if (g_fogSigFlags != (uint16_t)(g_flags & R3F_FOG) ||
        g_fogSigNear != g_fogNear || g_fogSigFar != g_fogFar) buildFogLut();
}

// ---------------------------------------------------------------- 相机
static void applyView(const Vec3& pos, const Vec3& fwd, const Vec3& right,
                      const Vec3& up, float fovYRad) {
    g_view.m[0] = right.x; g_view.m[1] = right.y; g_view.m[2]  = right.z;
    g_view.m[4] = up.x;    g_view.m[5] = up.y;    g_view.m[6]  = up.z;
    g_view.m[8] = fwd.x;   g_view.m[9] = fwd.y;   g_view.m[10] = fwd.z;
    g_view.m[3]  = -vdot(right, pos);
    g_view.m[7]  = -vdot(up, pos);
    g_view.m[11] = -vdot(fwd, pos);

    g_cx = SCR_W * 0.5f;
    g_cy = SCR_H * 0.5f;
    g_focal = (SCR_H * 0.5f) / tanf(fovYRad * 0.5f);
    g_invFocal = 1.0f / g_focal;

    g_eyePos   = pos;
    g_camRight = right;
    g_camUp    = up;
    g_camFwd   = fwd;
    g_tanY = tanf(fovYRad * 0.5f);
    g_tanX = g_tanY * ((float)SCR_W / (float)SCR_H);

    // 侧面剔除使用的放宽 2 像素阈值。
    //
    // 投影公式 px = cx + vx*focal/vz，因此 px < 0 等价于 vx + (cx/focal)*vz < 0，
    // 其中 cx/focal 即 g_tanX。将阈值改为 (cx+2)/focal 后，判据变为"至少超出
    // 屏幕 2 像素"。保留 2 像素余量用于吸收 (int) 向零截断误差：例如 px = -0.5
    // 截断后为 0，仍在屏幕内，若直接按 px < 0 判断会误剔。
    g_tanXm = g_tanX + 2.0f / g_focal;
    g_tanYm = g_tanY + 2.0f / g_focal;
}

// 第一视角相机：位于 (ex, ey, ez)，按 yaw/pitch 朝向观察。
//   yaw   ：0 = 朝 +Z，递增时朝向向 +X 偏转
//   pitch ：> 0 = 抬头。调用方需将其限制在 ±1.4 内，否则正交基会退化。
static void setCameraEye(float ex, float ey, float ez,
                         float yaw, float pitch, float fovYRad) {
    const float cp = cosf(pitch), sp = sinf(pitch);
    Vec3 pos   = v3(ex, ey, ez);
    Vec3 fwd   = v3(cp * sinf(yaw), sp, cp * cosf(yaw));
    // right 必须为 fwd × worldUp。若写成 worldUp × fwd 会得到左手基，
    // 导致视图 x 方向反转、画面左右镜像，并使屏幕方向与摇杆及碰撞方向不一致。
    Vec3 right = vnorm(vcross(fwd, v3(0.0f, 1.0f, 0.0f)));
    Vec3 up    = vcross(right, fwd);
    applyView(pos, fwd, right, up, fovYRad);
}

// ---------------------------------------------------------------- 帧开始
// 背景竖直渐变：上半屏为天花板色调，下半屏为地板色调。
static void beginFrameRGB(int r0, int g0, int b0, int r1, int g1, int b1) {
    syncEngine();

    g_statTri = 0;
    g_statPix = 0;
    g_statPixIter = 0;
    g_statSpan = 0;
    g_statTriIn = 0;
    g_statInView = 0;
    g_statMeshDraw = 0;
    g_statMeshCull = 0;
    g_statMeshDist = 0;
    g_statCard = 0;
    g_statCardPix = 0;
    g_statCardSave = 0;
    g_meshId = 1;
    g_pickMesh = nullptr;   // 中心像素所属网格，每帧重新计算

    // 清除上一帧使用过的行范围（通常为数十行，无需遍历全部 128 行）
    for (int y = g_spanY0; y <= g_spanY1; y++) { g_rowMin[y] = 32767; g_rowMax[y] = -1; }
    g_spanY0 = SCR_H;
    g_spanY1 = -1;

    if (g_zb) {
        memset(g_zb, 0, SCR_PIX * sizeof(uint16_t));
        if (g_litOutdoor) memset(s_zf, 0, SCR_PIX);
    }
    if (g_mid && (g_flags & R3F_OUTLINE)) memset(g_mid, 0, SCR_PIX * sizeof(uint16_t));

    for (int y = 0; y < SCR_H; y++) {
        int t = (y * 256) / (SCR_H - 1);
        int r = r0 + (((r1 - r0) * t) >> 8);
        int g = g0 + (((g1 - g0) * t) >> 8);
        int b = b0 + (((b1 - b0) * t) >> 8);
        uint16_t c = packRGB(r, g, b);
        uint32_t v = ((uint32_t)c << 16) | c;
        r3_u32a* p = reinterpret_cast<r3_u32a*>(g_fb + y * SCR_W);
        for (int i = 0; i < SCR_W / 2; i++) p[i] = v;
    }
}

// ---------------------------------------------------------------- 顶点着色
struct CVert { float x, y, z; };      // 视图空间
struct VCol  { int r, g, b; };

// 一个面的亮度（0..255）。三个顶点共用一次运算，因为资产按面法线烘焙。
//
// 法线输入为 int8（/127 编码），必须先乘以 1/127 归一化。若直接使用原始
// int8 数值，天空补光项 sky = ny * 0.45 + 0.55 在朝下的面（ny = -127）上
// 为 -56，sh 为负并被截断到 0，导致天花板、柜底、桌面下沿等朝下表面呈
// 纯黑，在暗色背景上看起来像缺失。该现象与排序、深度精度和剔除无关。
struct ShadeN { float nx, ny, nz, sh; };

// 法线相关部分：同一个面的三个顶点共用同一个法线，只计算一次。
static R3_AI inline ShadeN shadePre(float nx, float ny, float nz) {
    const float k = 1.0f / 127.0f;
    nx *= k; ny *= k; nz *= k;
    float nl = nx * g_lightWorld.x + ny * g_lightWorld.y + nz * g_lightWorld.z;
    nl = nl * 0.65f + 0.35f;
    nl = nl < 0.0f ? 0.0f : (nl > 1.0f ? 1.0f : nl);
    float sky = ny * 0.45f + 0.55f;
    ShadeN r;
    r.nx = nx; r.ny = ny; r.nz = nz;
    r.sh = R3_AMB + R3_DIF * nl + R3_SKY * sky;
    return r;
}

// 位置相关部分：头灯与边缘光。
// 运算顺序与 shadeScalar 保持一致，尤其是 sh += head + rim 的结合顺序。
static R3_AI inline int shadeApply(const ShadeN& sn,
                                                       float px, float py, float pz) {
    const float vx = g_eyePos.x - px, vy = g_eyePos.y - py, vz = g_eyePos.z - pz;
    const float vd = sqrtf(vx * vx + vy * vy + vz * vz);
    float nv = sn.nx * vx + sn.ny * vy + sn.nz * vz;      // > 0：法线朝向观察者
    if (vd > 0.0001f) nv /= vd;

    float att = 1.0f - vd * (1.0f / R3_HEAD_R);  // 头灯：二次衰减，超出半径后归零
    att = att < 0.0f ? 0.0f : att;
    float head = nv > 0.0f ? nv * att * att : 0.0f;
    float rim = 1.0f - (nv < 0.0f ? -nv : nv);   // 边缘光：法线垂直于视线时最亮
    rim = rim * rim * rim;
    float sh = sn.sh;
    sh += R3_HEAD * head + R3_RIM * rim;

    int si = (int)(sh * ((R3_LUT_N - 1) * (1.0f / R3_SHADE_MAX)));
    si = si < 0 ? 0 : (si > R3_LUT_N - 1 ? R3_LUT_N - 1 : si);
    return g_shadeLut[si];
}

static R3_AI inline int shadeScalar(float nx, float ny, float nz,
                              float px, float py, float pz) {
    return shadeApply(shadePre(nx, ny, nz), px, py, pz);
}

// ---------------------------------------------------------------- 户外增强光照
// 仅在 g_litOutdoor = true 时启用；室内路径不经过这些分支，输出保持不变。
//
// 相对室内单通道亮度的差异：
//   1) 分通道光照：暖色夕阳 + 冷色天空/暖色地面半球环境 + 冷色边缘光
//   2) 点光源：逐顶点 N·L 与距离衰减，每件先按包围球筛选相关光源位掩码
//   3) 色调映射：线性光强 -> 0.72 gamma LUT
//   4) 自发光件（亮窗/灯泡/霓虹/车灯/信号灯）：room |= R3_ROOM_EMISSIVE，
//      反照率直接输出
#define R3_ROOM_EMISSIVE 0x40
enum { R3_MAX_LIGHTS = 6 };
struct PointLight { float x, y, z, r, g, b, range, invR, invR2; };
static int  g_projQBias  = 0;   // outdoor emissive depth bias (q units)
static Vec3 g_sunDir = { -0.4211f, 0.3609f, 0.8322f };   // 指向太阳（已归一化）
static Vec3 g_sunCol = { 1.02f, 0.70f, 0.42f };
static Vec3 g_skyCol = { 0.26f, 0.34f, 0.54f };
static Vec3 g_gndCol = { 0.30f, 0.23f, 0.20f };
static Vec3 g_rimCol = { 0.22f, 0.30f, 0.48f };
static PointLight g_lights[R3_MAX_LIGHTS];
static int g_lightCount = 0;

enum { R3_OUT_LUT_N = 640 };
static uint8_t g_outLut[R3_OUT_LUT_N];
static void buildOutLut() {
    for (int i = 0; i < R3_OUT_LUT_N; i++) {
        const float v = (float)i * (1.0f / 256.0f);
        const float t = powf(v, 0.72f) * 255.0f;
        g_outLut[i] = (uint8_t)(t > 255.0f ? 255.0f : t);
    }
}
struct ShadeOutN { float nx, ny, nz, lr, lg, lb; };

// 法线相关部分（每面一次）：夕阳方向光 + 半球环境光
static R3_AI inline ShadeOutN shadeOutPre(float nx, float ny, float nz) {
    const float k = 1.0f / 127.0f;
    nx *= k; ny *= k; nz *= k;
    float ndl = nx * g_sunDir.x + ny * g_sunDir.y + nz * g_sunDir.z;
    ndl = ndl < 0.0f ? 0.0f : ndl;
    const float hemi = ny * 0.5f + 0.5f;
    ShadeOutN r;
    r.nx = nx; r.ny = ny; r.nz = nz;
    r.lr = g_gndCol.x + (g_skyCol.x - g_gndCol.x) * hemi + g_sunCol.x * ndl;
    r.lg = g_gndCol.y + (g_skyCol.y - g_gndCol.y) * hemi + g_sunCol.y * ndl;
    r.lb = g_gndCol.z + (g_skyCol.z - g_gndCol.z) * hemi + g_sunCol.z * ndl;
    return r;
}

static R3_AI inline uint8_t outTone(float lin, int alb) {
    int idx = (int)(lin * (float)alb * (256.0f / 255.0f) + 0.5f);
    if (idx <= 0) return 0;
    if (idx >= R3_OUT_LUT_N) idx = R3_OUT_LUT_N - 1;
    return g_outLut[idx];
}

// 快速反平方根（Quake III 算法 + 1 次牛顿迭代，误差 < 0.2%），用于替代
// sqrtf 与浮点除法。Xtensa 上 __divsf3 约 190 周期，逐顶点两次除法开销显著。
static R3_AI inline float fastInvSqrt(float x) {
    union { float f; uint32_t u; } c;
    c.f = x;
    c.u = 0x5F3759DFu - (c.u >> 1);
    c.f = c.f * (1.5f - 0.5f * x * c.f * c.f);
    return c.f;
}

// 快速倒数：整数位技巧给出初值，再做 4 次牛顿迭代；误差 <= 1 ulp
// （与 1/x 逐位一致率约 67%，其余差 1 ulp）。替代 __divsf3（约 150~190 周期），
// 耗时约 25 周期。
static R3_AI inline float fastRcp(float x) {
    union { float f; uint32_t u; } c;
    c.f = x;
    c.u = 0x7EF311C3u - c.u;
    c.f = c.f * (2.0f - x * c.f);
    c.f = c.f * (2.0f - x * c.f);
    c.f = c.f * (2.0f - x * c.f);
    c.f = c.f * (2.0f - x * c.f);
    return c.f;
}

// 位置相关部分（每顶点一次）：冷色边缘光 + 点光源（无 sqrt 与除法）
static R3_AI inline void shadeOutApply(const ShadeOutN& sn, float px, float py, float pz,
                                 uint16_t mask, int ar, int ag, int ab, VCol& o) {
    float lr = sn.lr, lg = sn.lg, lb = sn.lb;
    const float vx = g_eyePos.x - px, vy = g_eyePos.y - py, vz = g_eyePos.z - pz;
    const float vd2 = vx * vx + vy * vy + vz * vz;
    if (vd2 > 1e-8f) {
        const float invd = fastInvSqrt(vd2);
        float nv = (sn.nx * vx + sn.ny * vy + sn.nz * vz) * invd;
        if (nv < 0.0f) nv = -nv;
        float rim = 1.0f - nv;
        rim = rim * rim * rim;
        lr += g_rimCol.x * rim; lg += g_rimCol.y * rim; lb += g_rimCol.z * rim;
    }
    unsigned m = mask;
    while (m) {
        const int i = __builtin_ctz(m);
        m &= m - 1;
        const PointLight& L = g_lights[i];
        const float dx = L.x - px, dy = L.y - py, dz = L.z - pz;
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 * L.invR2 >= 1.0f) continue;
        const float invd = fastInvSqrt(d2);
        const float nd = (sn.nx * dx + sn.ny * dy + sn.nz * dz) * invd;
        if (nd <= 0.0f) continue;
        const float cut = 1.0f - d2 * invd * L.invR;
        const float f = cut * cut * nd;
        lr += L.r * f; lg += L.g * f; lb += L.b * f;
    }
    o.r = outTone(lr, ar);
    o.g = outTone(lg, ag);
    o.b = outTone(lb, ab);
}


// ---------------------------------------------------------------- 光栅化
static R3_AI inline int min3i(int a, int b, int c) { int m = a < b ? a : b; return m < c ? m : c; }
static R3_AI inline int max3i(int a, int b, int c) { int m = a > b ? a : b; return m > c ? m : c; }

// RGB565 逐像素混合。缓冲中保存的是字节交换后的 565，先交换回来再拆分分量。
// 使用 >>8 而非 /255：分母为 2 的幂，避免除法；误差 < 1 LSB。
static inline uint16_t blend565(uint16_t dst, uint16_t src, int a) {
    uint16_t d = (uint16_t)((dst >> 8) | (dst << 8));
    uint16_t s = (uint16_t)((src >> 8) | (src << 8));
    const int ia = 256 - a;
    int r = (((s >> 11) & 31) * a + ((d >> 11) & 31) * ia) >> 8;
    int g = (((s >> 5) & 63) * a + ((d >> 5) & 63) * ia) >> 8;
    int b = ((s & 31) * a + (d & 31) * ia) >> 8;
    uint16_t o = (uint16_t)((r << 11) | (g << 5) | b);
    return (uint16_t)((o >> 8) | (o << 8));
}

// ---------------------------------------------------------------- 扫描线（纯整数）
// 屏幕 x 使用 16.16 定点，深度使用 1/z 的定点数，光栅化内层不使用浮点。
//
// Xtensa LX7 没有除法指令，浮点除法通过 libgcc 的 __divsf3 实现，开销约 150 周期。
// 整数化后：
//   * 每三角形 5 次浮点除法 -> 1 次 64 位整数除法（求深度平面）+ 整数斜率除法
//   * 每行 1 次除法（dzinv）-> 0 次（深度由平面直接求，逐像素仅一次整数加法）
//   * 每行两次 ceilf -> 两次整数移位
//
// 定点精度：x 的 16 位小数远细于 float 尾数，像素边界判定不变；深度使用 10 位
// 小数（见 R3_QF），斜率截断误差乘上屏幕尺度后小于 0.2 个深度 LSB。
// 户外亚像素屏幕坐标：1/4096 像素（Q12），由 project() 与整数坐标同时给出。
// 整数坐标经 (int) 截断，大斜率边若用截断端点外推扫描线，首末行会偏离真实
// 边线几十像素（扁平大物体边缘的水平溢出线）。户外光栅化改用 Q12 坐标计算
// 真实边线斜率与行首端点；室内路径不读取该值，保持逐位不变。
#define R3_SUB_SHIFT 12
#define R3_SUB_ONE   (1 << R3_SUB_SHIFT)

struct Span {
    int   ys, ye;
    int   X0, X1, X2;                    // 按 y 升序排好的屏幕坐标
    int   Y0, Y1, Y2;
    int   splitY;                        // 短边切换行：y < splitY 用边 0-1，否则边 1-2
    bool  fastE;                         // 三条边在 32 位内可安全步进
    int32_t slopeL, slopeS1, slopeS2;    // 16.16, 每行增量
    int32_t A4, B4;                      // 深度平面 dq/dx、dq/dy（R3_QF 位小数）
    int64_t C4;                          // 深度平面常数项 q(0,0)*2^F
    int64_t det;                         // 三角形行列式（颜色平面复用）
    int64_t bxL, bxS1, bxS2;             // 三条边在 y=ys 行中心处的 x（16.16 定点）
};

// 定点除法统一向零截断（与 C 的 / 语义一致），避免负斜率时产生 1 LSB 偏差。
static inline int64_t idiv64(int64_t a, int64_t b) {
    return b == 0 ? 0 : (a / b);
}
// 64 位除法快路径：被除数与除数均可放入 32 位时使用硬件 32 位无符号除法，
// 否则退回 64 位除法；结果与 idiv64() 逐位一致（向零截断）。
static R3_AI inline int64_t idiv64Fast(int64_t a, int64_t b) {
    if (b == 0) return 0;
    const bool neg = (a < 0) != (b < 0);
    const uint64_t aa = (uint64_t)(a < 0 ? -a : a);
    const uint64_t ab = (uint64_t)(b < 0 ? -b : b);
    uint64_t q;
    if (aa <= 0xFFFFFFFFull && ab <= 0xFFFFFFFFull)
        q = (uint64_t)((uint32_t)aa / (uint32_t)ab);
    else
        q = aa / ab;
    return neg ? -(int64_t)q : (int64_t)q;
}
// 夹取在 64 位中完成，再收窄到 int32：商可达 5e12，先收窄会回绕为错误的小值，
// 导致夹取失效。
static R3_AI inline int32_t clampi64(int64_t v, int32_t lim) {
    return v < -lim ? -lim : (v > lim ? lim : (int32_t)v);
}
static inline int64_t abs64(int64_t v) { return v < 0 ? -v : v; }
static inline int64_t max64(int64_t a, int64_t b) { return a > b ? a : b; }

// 扫描线端点公式 trunc((2*dy+1)*slope/2) == c(slope) + dy*slope (dy>=0) 的常数项
static R3_AI inline int64_t edgeConst(int32_t slope) {
    return slope >= 0 ? (int64_t)(slope >> 1) : -(int64_t)((-slope) >> 1);
}

// 定点 x 的夹取上限：±4096 像素。屏幕宽度为 160 像素，超出该范围的边按出屏处理；
// 夹取不改变覆盖判定（0..159 的取舍一致），并可避免中间量溢出 int32：
// 顶点坐标夹在 ±20000，|X2-X0| 可达 40000，左移 16 位后约 2.6e9，超过 int32 上限。
#define R3_XCLAMP   (1 << 28)
#define R3_SCLAMP   (1 << 28)

// 平面斜率夹取上限：用于防止有符号整数溢出。
// 一行内 q4 += A4 最多执行 SCR_W 步；q4 夹在 [0, R3_QMAX] 内，
// 因此最大值为 R3_QMAX + |A4| = 6.7e7 + 3.4e7 = 1e8，远小于 2^31。
//
// q 在扫描线上线性，三个顶点的 q 均在 0..65000（由 project 保证），
// 因此三角形内部像素的 q 同样位于该范围；夹取对正常几何无影响，
// 仅作用于斜率被夹取的退化三角形。
//
// 2^25 对应每像素 32768 个深度 LSB；被夹取的三角形会在约 2 个像素内横跨
// 整个深度范围，属于投影面积不足 2 像素的碎片。
#define R3_ALIM     (1 << 25)   // 深度平面斜率
#define R3_CLIM     (1 << 20)   // 颜色平面斜率（8 位小数，相当于每像素 16 级）
#define R3_RGLIM    (1 << 24)   // 颜色行首中间量

// ---- 深度平面的定点精度：10 位小数 ----
// 平面以屏幕原点为锚点：顶点可能位于屏幕外两万像素，若以顶点为锚点，
// 斜率截断误差会放大至数十个深度 LSB；以原点为锚点时乘数仅 159/127 像素，
// 同样截断误差约 0.16 个 LSB。实测 122880 个像素中，4 位小数有 14065 个
// 与精确浮点深度不一致，10 位小数有 22 个。
#define R3_QF       10
#define R3_QONE     (1 << R3_QF)
#define R3_QMAX     ((int32_t)R3_DEPTH_MAX << R3_QF)

// 定点深度 -> 缓冲值。算术右移等价于向下取整（负数向 -inf），夹取用于处理
// 斜率被截断的退化三角形。
static R3_AI inline uint16_t qof(int32_t q4) {
    const int32_t q = q4 >> R3_QF;
    return (uint16_t)(q < 0 ? 0 : (q > R3_DEPTH_MAX ? R3_DEPTH_MAX : q));
}

// ---- 32 位除法快路径 ----
// Xtensa LX7 没有除法指令，64 位除法（__divdi3）开销可达数百条指令。三角形每帧
// 需要多次除法，绝大多数操作数可放入 32 位，因此使用 32 位无符号除法，
// 结果与 idiv64() 逐位一致，仅在放不下时退回 64 位。
//
// (dx << 16) / dy，夹取到 ±R3_SCLAMP。前提：|dx| <= 40000，dy > 0
// （project 将屏幕坐标夹在 ±20000，任意两点跨度 <= 40000）。
static R3_AI inline int32_t slopeDiv(int dx, int dy) {
    if (dy <= 0) return 0;
    const uint32_t adx = (uint32_t)(dx < 0 ? -dx : dx);
    const uint32_t udy = (uint32_t)dy;
    // 商 >= 2^28 等价于 adx >= dy << 12；达到夹取上限时直接返回
    if (adx >= (udy << 12)) return dx < 0 ? -R3_SCLAMP : R3_SCLAMP;
    const int32_t q = (int32_t)((adx << 16) / udy);
    return dx < 0 ? -q : q;
}

// (num << sh) / det，向零截断，夹取到 ±lim。
// 与 clampi64(idiv64(num << sh, det), lim) 逐位一致。
static R3_AI inline int32_t divPlane(int64_t num, int64_t det, int sh, int32_t lim) {
    if (det == 0) return 0;
    const bool neg = (num < 0) != (det < 0);
    const uint64_t an = (uint64_t)(num < 0 ? -num : num);
    const uint64_t ad = (uint64_t)(det < 0 ? -det : det);
    const uint64_t numer = an << sh;
    if (numer >= ad * (uint64_t)lim) return neg ? -lim : lim;   // 商 >= lim, 夹住
    uint32_t q;
    if (numer <= 0xFFFFFFFFull && ad <= 0xFFFFFFFFull)
        q = (uint32_t)numer / (uint32_t)ad;
    else
        q = (uint32_t)(numer / ad);
    return neg ? -(int32_t)q : (int32_t)q;
}

// ---------------------------------------------------------------- 精确深度平面（户外）
// 整数屏幕坐标反解深度平面（q4 = C4 + A4*x + B4*y）存在截断误差：
// 顶点屏幕坐标经 (int) 截断，近平面裁剪产生的顶点被夹在 ±20000，可能偏离真实
// 投影位置数万像素。斜率放大后深度偏差可达数十 LSB，而贴面与基底（窗/门/招牌/
// 路面/地毯）的 1/z 差仅 1~5 LSB，会导致贴面随视角闪烁。
//
// 1/z 在屏幕空间线性，可直接由视图空间顶点解析计算：
//   平面 n·P = d，n = (B-A)×(C-A)，d = n·A
//   两边除以 d*z：1/z = (n_x*(x/z) + n_y*(y/z) + n_z) / d
//   且 x/z = (px-cx)/f，y/z = (cy-py)/f（f = g_focal）
//   => q = K/z = (K/d)*n_z + (K*n_x/(d*f))*(px-cx) - (K*n_y/(d*f))*(py-cy)
// 全程使用单精度浮点（硬件 FPU），不经过整数截断与夹取；裁剪产生的新顶点位于
// 原平面上，不引入额外误差。误差 < 0.05 LSB。仅在户外启用，室内路径不受影响。
struct DepthPlane { int32_t A4, B4; int64_t C4; bool ok; };
static DepthPlane g_triPlane = { 0, 0, 0, false };
// 户外 Q12 屏幕坐标下的边线斜率：dx/dy（像素/行）转为 16.16 定点，夹取到 ±R3_SCLAMP。
static R3_AI inline int32_t subEdgeSlope(int32_t dx, int32_t dy) {
    if (dy <= 0) return 0;
    const float sf = (float)dx * fastRcp((float)dy) * 65536.0f;
    const float lim = (float)R3_SCLAMP;
    if (sf >= lim) return R3_SCLAMP;
    if (sf <= -lim) return -R3_SCLAMP;
    return (int32_t)(sf >= 0.0f ? sf + 0.5f : sf - 0.5f);
}

// 边线（上端点 fxA/fyA，Q12）在扫描行 y 的行中心 (y+0.5) 处的 x（16.16 定点）。
static R3_AI inline int64_t subEdgeBase(int32_t fxA, int32_t fyA, int32_t slope, int y) {
    const int64_t dy = (int64_t)y * R3_SUB_ONE + (R3_SUB_ONE >> 1) - (int64_t)fyA;
    return ((int64_t)fxA << (16 - R3_SUB_SHIFT)) + ((slope * dy) >> R3_SUB_SHIFT);
}

static R3_HOT inline void makeDepthPlane(const CVert& a, const CVert& b, const CVert& c) {
    g_triPlane.ok = false;
    if (!g_litOutdoor) return;
    const float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
    const float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
    const float nx = uy * vz - uz * vy;
    const float ny = uz * vx - ux * vz;
    const float nz = ux * vy - uy * vx;
    const float d  = nx * a.x + ny * a.y + nz * a.z;
    // 平面过眼（d ≈ 0）的三角形投影退化为线，由整数路径的 det == 0 分支丢弃
    if (!(d > 1e-9f || d < -1e-9f)) return;
    const float inv = R3_DEPTH_K * fastRcp(d);
    const float invf = inv * g_invFocal;    // 每个三角形只做一次浮点除法（乘以 1/f）
    const float A = invf * nx;              // 每像素 x 方向的 q 增量
    const float B = -invf * ny;             // 每像素 y 方向的 q 增量
    const float C = inv * nz;               // 屏幕中心 (g_cx, g_cy) 处的 q
    // 极端退化面的斜率可能溢出，夹取范围与整数路径的 R3_ALIM 一致
    const float a4f = A * (float)R3_QONE;
    const float b4f = B * (float)R3_QONE;
    if (!(a4f > -1e30f && a4f < 1e30f && b4f > -1e30f && b4f < 1e30f)) return;
    int32_t A4 = (int32_t)(a4f >= 0.0f ? a4f + 0.5f : a4f - 0.5f);
    int32_t B4 = (int32_t)(b4f >= 0.0f ? b4f + 0.5f : b4f - 0.5f);
    if (A4 >  R3_ALIM) A4 =  R3_ALIM;
    if (A4 < -R3_ALIM) A4 = -R3_ALIM;
    if (B4 >  R3_ALIM) B4 =  R3_ALIM;
    if (B4 < -R3_ALIM) B4 = -R3_ALIM;
    // 常数项以屏幕原点为锚点（与光栅循环 q4 = C4 + A4*x + B4*y 一致）。
    // 光栅采样点位于像素中心 (x+0.5, y+0.5)，而投影公式使用连续像素坐标；
    // 平面须按像素中心锚定，否则整体偏移半个像素。对大斜率面（如天花板
    // 72 LSB/像素），半个像素对应数十 LSB，会在墙顶边界产生深度反超与细线。
    const float c4f = (C - A * (g_cx - 0.5f) - B * (g_cy - 0.5f)) * (float)R3_QONE;
    if (!(c4f > -1e30f && c4f < 1e30f)) return;
    g_triPlane.A4 = A4;
    g_triPlane.B4 = B4;
    g_triPlane.C4 = (int64_t)(c4f >= 0.0f ? c4f + 0.5f : c4f - 0.5f)
                  + ((int64_t)g_projQBias << R3_QF);   // 自发光 +2q 偏置
    g_triPlane.ok = true;
}

// 户外扫描线设置：顶点按真实亚像素 y（Q12）排序，行范围与三条边线均由真实投影
// 坐标计算，不再经过 (int) 截断。首末行以像素中心 y+0.5 是否落在 [y0, y2) 判定，
// 边线 x 用真实斜率在扫描行中心求值，因此不会出现截断端点外推造成的横向溢出。
static R3_HOT inline bool spanSetupOutdoor(int X[3], int Y[3], int32_t Q[3],
                                           int32_t FX[3], int32_t FY[3], Span& s) {
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 2 - i; j++) {
            if (FY[j] > FY[j + 1]) {
                int t = X[j]; X[j] = X[j + 1]; X[j + 1] = t;
                t = Y[j]; Y[j] = Y[j + 1]; Y[j + 1] = t;
                t = Q[j]; Q[j] = Q[j + 1]; Q[j + 1] = t;
                t = FX[j]; FX[j] = FX[j + 1]; FX[j + 1] = t;
                t = FY[j]; FY[j] = FY[j + 1]; FY[j + 1] = t;
            }
        }
    }
    const int32_t fx0 = FX[0], fy0 = FY[0];
    const int32_t fx1 = FX[1], fy1 = FY[1];
    const int32_t fx2 = FX[2], fy2 = FY[2];
    if (fy0 >= fy2) return false;
    // 亚像素坐标下的退化判定（整数截断后可能共线，但真实三角形仍有面积）。
    const int64_t detS = ((int64_t)fx1 - fx0) * ((int64_t)fy2 - fy0)
                       - ((int64_t)fx2 - fx0) * ((int64_t)fy1 - fy0);
    if (detS == 0) return false;

    // 采样点位于像素中心 (y+0.5)：ys = ceil(y0 - 0.5)，ye 为满足 y+0.5 < y2 的最大行。
    int ys = (fy0 + (R3_SUB_ONE / 2 - 1)) >> R3_SUB_SHIFT;
    int ye = (fy2 - (R3_SUB_ONE / 2 + 1)) >> R3_SUB_SHIFT;
    if (ys < 0) ys = 0;
    if (ye > SCR_H - 1) ye = SCR_H - 1;
    if (ys > ye) return false;

    s.ys = ys; s.ye = ye;
    s.X0 = X[0]; s.X1 = X[1]; s.X2 = X[2];
    s.Y0 = Y[0]; s.Y1 = Y[1]; s.Y2 = Y[2];

    // 短边切换行：行中心 >= y1 时改用边 1-2；上下水平边分别固定到单侧。
    if (fy1 == fy0) s.splitY = ys;
    else if (fy1 == fy2) s.splitY = ye + 1;
    else s.splitY = (fy1 + (R3_SUB_ONE / 2 - 1)) >> R3_SUB_SHIFT;

    s.slopeL  = subEdgeSlope(fx2 - fx0, fy2 - fy0);
    s.slopeS1 = (fy1 > fy0) ? subEdgeSlope(fx1 - fx0, fy1 - fy0) : 0;
    s.slopeS2 = (fy2 > fy1) ? subEdgeSlope(fx2 - fx1, fy2 - fy1) : 0;
    s.bxL  = subEdgeBase(fx0, fy0, s.slopeL, ys);
    s.bxS1 = subEdgeBase(fx0, fy0, s.slopeS1, ys);
    s.bxS2 = subEdgeBase(fx1, fy1, s.slopeS2, ys);

    const int64_t ELIM = 0x7FFF0000ll;
    const int64_t rows = (int64_t)(ye - ys) + 1;
    s.fastE = (abs64(s.bxL)  + abs64((int64_t)s.slopeL)  * rows <= ELIM)
           && (abs64(s.bxS1) + abs64((int64_t)s.slopeS1) * rows <= ELIM)
           && (abs64(s.bxS2) + abs64((int64_t)s.slopeS2) * rows <= ELIM);

    if (g_triPlane.ok) {          // 户外：直接使用视图空间解析平面
        // 真实三角形非退化（detS != 0）；整数截断坐标可能塌缩为共线，此时
        // det0 == 0 仅使 Gouraud 颜色平面退化为常量色，不应丢弃覆盖。
        s.det = (int64_t)(X[1] - X[0]) * (Y[2] - Y[0])
              - (int64_t)(X[2] - X[0]) * (Y[1] - Y[0]);
        s.A4 = g_triPlane.A4;
        s.B4 = g_triPlane.B4;
        s.C4 = g_triPlane.C4;
        return true;
    }

    // 深度平面回退（g_triPlane 求解失败时）：沿用整数平面算法。
    const int64_t det = (int64_t)(X[1] - X[0]) * (Y[2] - Y[0])
                      - (int64_t)(X[2] - X[0]) * (Y[1] - Y[0]);
    if (det == 0) return false;
    const int64_t numA = (int64_t)(Q[1] - Q[0]) * (Y[2] - Y[0])
                       - (int64_t)(Q[2] - Q[0]) * (Y[1] - Y[0]);
    const int64_t numB = (int64_t)(Q[2] - Q[0]) * (X[1] - X[0])
                       - (int64_t)(Q[1] - Q[0]) * (X[2] - X[0]);
    s.det = det;
    s.A4 = divPlane(numA, det, R3_QF, R3_ALIM);
    s.B4 = divPlane(numB, det, R3_QF, R3_ALIM);
    s.C4 = ((int64_t)Q[0] << R3_QF)
         - idiv64Fast((numA * X[0] + numB * Y[0]) << R3_QF, det);
    return true;
}

static R3_HOT inline bool spanSetup(int X[3], int Y[3], int32_t Q[3],
                                    int32_t FX[3], int32_t FY[3], Span& s) {
    if (g_litOutdoor) return spanSetupOutdoor(X, Y, Q, FX, FY, s);
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 2 - i; j++) {
            if (Y[j] > Y[j + 1]) {
                int t = X[j]; X[j] = X[j + 1]; X[j + 1] = t;
                t = Y[j]; Y[j] = Y[j + 1]; Y[j + 1] = t;
                t = Q[j]; Q[j] = Q[j + 1]; Q[j + 1] = t;
            }
        }
    }
    if (Y[0] == Y[2]) return false;

    // 扫描线按半开区间 [Y0, Y2) 取：采样点位于 y+0.5，须严格落在三角形 y 跨度内。
    // 若取到 Y2，该行采样点已位于三角形外，两边按外插继续延伸 0.5 行；
    // 被透视压扁的细长三角形斜率可达数千，0.5 × 数千会在屏幕上形成横贯全宽的细线。
    s.ys = Y[0] < 0 ? 0 : Y[0];
    s.ye = Y[2] - 1;
    if (s.ye > SCR_H - 1) s.ye = SCR_H - 1;
    if (s.ys > s.ye) return false;

    s.X0 = X[0]; s.X1 = X[1]; s.X2 = X[2];
    s.Y0 = Y[0]; s.Y1 = Y[1]; s.Y2 = Y[2];
    s.splitY = Y[1];

    // 64 位中间量：|X2-X0| 可达 40000（project 夹在 ±20000），左移 16 位会超出
    // int32，交由 slopeDiv() 的 32 位快路径与夹取处理。
    s.slopeL  = slopeDiv(X[2] - X[0], Y[2] - Y[0]);
    s.slopeS1 = (Y[1] > Y[0]) ? slopeDiv(X[1] - X[0], Y[1] - Y[0]) : 0;
    s.slopeS2 = (Y[2] > Y[1]) ? slopeDiv(X[2] - X[1], Y[2] - Y[1]) : 0;

    // 三条边在首扫描行（y = ys 的行中心）处的 x：与逐行递推
    //   x(y) = X*65536 + edgeConst(slope) + (y - Y)*slope
    // 逐位一致，仅把锚点统一移到 ys，光栅循环每行只剩加法。
    const int32_t sL = s.slopeL, sS1 = s.slopeS1, sS2 = s.slopeS2;
    const int64_t x0b  = (int64_t)X[0] * 65536 + edgeConst(sL);
    const int64_t xr1b = (int64_t)X[0] * 65536 + edgeConst(sS1);
    const int64_t xr2b = (int64_t)X[1] * 65536 + edgeConst(sS2);
    const int64_t k1a = s.ys - Y[0], k1b = s.ye - Y[0];
    const int64_t k1 = (k1a < 0 ? -k1a : k1a) > (k1b < 0 ? -k1b : k1b)
                     ? (k1a < 0 ? -k1a : k1a) : (k1b < 0 ? -k1b : k1b);
    const int64_t k2a = s.ys - Y[1], k2b = s.ye - Y[1];
    const int64_t k2 = (k2a < 0 ? -k2a : k2a) > (k2b < 0 ? -k2b : k2b)
                     ? (k2a < 0 ? -k2a : k2a) : (k2b < 0 ? -k2b : k2b);
    const int64_t ELIM = 0x7FFF0000ll;
    const int64_t aL  = sL  < 0 ? -(int64_t)sL  : (int64_t)sL;
    const int64_t aS1 = sS1 < 0 ? -(int64_t)sS1 : (int64_t)sS1;
    const int64_t aS2 = sS2 < 0 ? -(int64_t)sS2 : (int64_t)sS2;
    const int64_t bL  = x0b  < 0 ? -x0b  : x0b;
    const int64_t bS1 = xr1b < 0 ? -xr1b : xr1b;
    const int64_t bS2 = xr2b < 0 ? -xr2b : xr2b;
    s.fastE = (bL + aL * k1 <= ELIM) && (bS1 + aS1 * k1 <= ELIM)
           && (bS2 + aS2 * k2 <= ELIM);
    s.bxL  = x0b  + k1a * sL;
    s.bxS1 = xr1b + k1a * sS1;
    s.bxS2 = xr2b + k2a * sS2;

    if (g_triPlane.ok) {          // 户外：直接使用视图空间解析平面，整数行列式仅用于退化判定
        const int64_t det0 = (int64_t)(X[1] - X[0]) * (Y[2] - Y[0])
                           - (int64_t)(X[2] - X[0]) * (Y[1] - Y[0]);
        if (det0 == 0) return false;
        s.det = det0;
        s.A4 = g_triPlane.A4;
        s.B4 = g_triPlane.B4;
        s.C4 = g_triPlane.C4;
        return true;
    }

    // ---- 深度平面 q(x,y) = C4 + A*x + B*y
    // 1/z 在屏幕空间为线性关系（恒等式，非近似），因此可直接求解平面，
    // 无需沿边插值。
    //
    // 锚点取屏幕原点 (0,0)，而非三角形顶点：顶点可能位于屏幕外两万像素，
    // 斜率仅保留 10 位小数时，截断误差放大两万倍可达数十个深度 LSB；
    // 以原点为锚点时 x <= 159、y <= 127，同样误差约 0.16 个 LSB。
    const int64_t det = (int64_t)(X[1] - X[0]) * (Y[2] - Y[0])
                      - (int64_t)(X[2] - X[0]) * (Y[1] - Y[0]);
    if (det == 0) return false;
    const int64_t numA = (int64_t)(Q[1] - Q[0]) * (Y[2] - Y[0])
                       - (int64_t)(Q[2] - Q[0]) * (Y[1] - Y[0]);
    const int64_t numB = (int64_t)(Q[2] - Q[0]) * (X[1] - X[0])
                       - (int64_t)(Q[1] - Q[0]) * (X[2] - X[0]);
    // 夹取须在 64 位中完成：退化三角形的商可达 5e12，先收窄为 int32 会回绕，
    // 导致夹取失效。
    s.det = det;
    s.A4 = divPlane(numA, det, R3_QF, R3_ALIM);
    s.B4 = divPlane(numB, det, R3_QF, R3_ALIM);
    // 常数项须使用精确梯度计算，不能使用截断后的 A4/B4，否则会再次引入误差。
    // 此处以 int64 全精度计算后保存，不做夹取；行首求出后立即夹入 [0, R3_QMAX]。
    s.C4 = ((int64_t)Q[0] << R3_QF)
         - idiv64Fast((numA * X[0] + numB * Y[0]) << R3_QF, det);
    return true;
}

// =====================================================================
//  软件遮挡剔除（software occlusion culling）
//
//  背景：室内一帧约 320 件，其中大量物件完全被墙体或其他房间遮挡，却仍要经过
//  变换、裁剪、投影与着色。
//
//  方法：维护一张 1/8 分辨率的深度图，记录每个 8×8 tile 内已绘制像素的最小 q
//  （q = 1/z，越大越近；最小 q 对应已绘制内容中最远者）。
//  提交一件前先将包围球投影到屏幕，若其覆盖的每个 tile 均满足
//      tileZ > 球面最近点的 q
//  则该件完全位于已绘制内容之后，可整件跳过，不进入三角形管线。
//
//  可行性：物件按中心深度由近到远提交，该顺序正好满足增量遮挡剔除的要求。
//
//  实现：在扫描线光栅化时直接更新 tile 深度，而非绘制后回读 zb：
//  扫描线上 q 线性（q4 = q4s + A4*(x-xs)），一段覆盖区间内的最小 q 位于两端点，
//  一次比较即可更新。成本由 O(像素) 降为 O(扫描线)。
//
//  正确性（逐像素结果不变）：
//    * 使用球面最近点判定，只会少剔，不会误剔。
//    * 仅当 tile 的 8 行 × 8 列全部被扫描后才标记为盖满；半覆盖 tile 中可能仍有
//      空像素，使用其最小 q 会误剔。
//    * tile 盖满后最小深度不再下降（后续面若写入，q 必大于当前最小值；否则被
//      深度测试拒绝），因此可冻结该值。若不冻结，被深度拒绝但几何覆盖该区域的
//      远面会把较小的 q 写入，导致剔除率下降。
// =====================================================================
enum {
    R3_OCC_SHIFT = 3,
    R3_OCC_TILE  = 1 << R3_OCC_SHIFT,
    R3_OCC_TW    = (SCR_W + R3_OCC_TILE - 1) / R3_OCC_TILE,   // 20
    R3_OCC_TH    = (SCR_H + R3_OCC_TILE - 1) / R3_OCC_TILE,   // 16
    R3_OCC_NT    = R3_OCC_TW * R3_OCC_TH,                     // 320
    R3_OCC_NROW  = SCR_H * R3_OCC_TW,                         // 2560
    // 提交件数少于该值时不启用遮挡记账：件数过少时，节省的面数不足以抵消记账开销。
    R3_OCC_MIN_ORDER = 150,
};

enum {
    R3_OCC_Z_BYTES    = R3_OCC_NT * (int)sizeof(uint16_t),     // 640 B  tile 里已画像素的最小 q
    R3_OCC_ROW_BYTES  = R3_OCC_NROW * (int)sizeof(uint16_t),   // 5120 B 每个 tile 行的最小 q
    R3_OCC_COL_BYTES  = R3_OCC_NROW,                           // 2560 B 每个 tile 行里 8 个列位的覆盖掩码
    R3_OCC_MASK_BYTES = R3_OCC_NT,                             // 320 B  每个 tile 的 8 个 tile 行覆盖掩码
    R3_OCC_BYTES      = R3_OCC_Z_BYTES + R3_OCC_ROW_BYTES + R3_OCC_COL_BYTES + R3_OCC_MASK_BYTES,
};
#if defined(ARDUINO_ARCH_ESP32)
// 描边 id 改为 16 位后内部 DRAM 余量更小，而遮挡记账是串口 `x` 开启的可选功能：
// 这 8640 B 工作区分配在外部 PSRAM，默认关闭时不分配也不访问；分配失败则禁用遮挡剔除。
static bool      s_occTried = false;
static uint16_t* s_occZ    = nullptr;
static uint16_t* s_occRow  = nullptr;
static uint8_t*  s_occCol  = nullptr;
static uint8_t*  s_occMask = nullptr;
static bool occEnsure() {
    if (s_occZ) return true;
    if (s_occTried) return false;
    s_occTried = true;
    void* p = heap_caps_malloc(R3_OCC_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) return false;
    uint8_t* b = (uint8_t*)p;
    s_occZ    = (uint16_t*)b;
    s_occRow  = (uint16_t*)(b + R3_OCC_Z_BYTES);
    s_occCol  = b + R3_OCC_Z_BYTES + R3_OCC_ROW_BYTES;
    s_occMask = b + R3_OCC_Z_BYTES + R3_OCC_ROW_BYTES + R3_OCC_COL_BYTES;
    return true;
}
static inline bool occAvail() { return s_occZ != nullptr; }
#else
static uint16_t s_occZ[R3_OCC_NT];       // 640 B  tile 里已画像素的最小 q
static uint16_t s_occRow[R3_OCC_NROW];   // 5120 B 每个 tile 行的最小 q
static uint8_t  s_occCol[R3_OCC_NROW];   // 2560 B 每个 tile 行里 8 个列位的覆盖掩码
static uint8_t  s_occMask[R3_OCC_NT];    // 320 B  每个 tile 的 8 个 tile 行覆盖掩码
static bool occEnsure() { return true; }
static inline bool occAvail() { return true; }
#endif
//                                                                合计 8640 B

static bool     g_occOn   = false;       // 串口 `x` 开关。默认关闭：开启后每件增加
                                         // 4 次 __divsf3（约 0.6 ms），并影响 2D LOD 的帧率读数。
static bool     s_occAct  = false;       // 本帧是否执行遮挡记账（由 drawScene 决定）
static uint16_t g_statOccCull = 0;       // 本帧被遮挡剔除的件数
static uint32_t g_statOccFace = 0;       // 本帧被遮挡剔除的面数
static uint16_t g_statOccFull = 0;       // 本帧已盖满的 tile 数（仅用于统计）

static inline void occClear() {
    g_statOccCull = 0;
    g_statOccFace = 0;
    g_statOccFull = 0;
    if (!g_occOn || !occEnsure()) return;   // 默认关闭时不访问 tile 表，同时跳过每帧清零
    // s_occZ 初值为 0：0 同时表示"tile 尚未盖满"和"盖满但深度不够近"，
    // 因为 q >= 1，任何真实物体都无法被 0 遮挡，无需额外标志位。
    // 若使用 0xFFFF 作为初值，空 tile 会被误判为已盖满，导致帧初所有物体被剔除。
    memset(s_occZ,    0x00, R3_OCC_Z_BYTES);
    memset(s_occRow,  0xFF, R3_OCC_ROW_BYTES);   // 该数组为取最小值的累加器，需初始化为最大值
    memset(s_occCol,  0x00, R3_OCC_COL_BYTES);
    memset(s_occMask, 0x00, R3_OCC_MASK_BYTES);
}

// 扫描线（y，xs..xe，行首 q4 = q4s，每像素增量 A4）对 tile 深度图记账。
// 仅对写入深度（a == 255）的不透明面调用。
static inline void occSpanRow(int y, int xs, int xe, int32_t q4s, int32_t A4) {
    const int t0 = xs >> R3_OCC_SHIFT;
    const int t1 = xe >> R3_OCC_SHIFT;
    const int tr = y * R3_OCC_TW;
    const int ti = (y >> R3_OCC_SHIFT) * R3_OCC_TW;
    const uint8_t bit = (uint8_t)(1u << (y & (R3_OCC_TILE - 1)));

    for (int t = t0; t <= t1; t++) {
        const int ti2 = ti + t;
        if (s_occMask[ti2] == 0xFF) continue;   // 已完全覆盖：最小深度不会再下降，冻结该 tile

        const int px0 = t << R3_OCC_SHIFT;
        const int px1 = px0 + R3_OCC_TILE - 1;
        const int lo = xs > px0 ? xs : px0;     // 这条扫描线在本 tile 列上的覆盖区间
        const int hi = xe < px1 ? xe : px1;
        if (lo > hi) continue;

        // 列位掩码：将 [lo-px0, hi-px0] 对应位置 1
        const uint8_t cb = (uint8_t)(((1u << (hi - px0 + 1)) - 1u) ^
                                     ((1u << (lo - px0)) - 1u));

        // 区间两端的 q；由于 q 线性，区间内最小 q 必位于端点
        int64_t wa = (int64_t)q4s + (int64_t)(lo - xs) * A4;
        int64_t wb = (int64_t)q4s + (int64_t)(hi - xs) * A4;
        if (wa < 0) wa = 0; else if (wa > R3_QMAX) wa = R3_QMAX;
        if (wb < 0) wb = 0; else if (wb > R3_QMAX) wb = R3_QMAX;
        const int32_t qa = (int32_t)(wa >> R3_QF);
        const int32_t qb = (int32_t)(wb >> R3_QF);
        const uint16_t v = (uint16_t)(qa < qb ? qa : qb);

        const int ri = tr + t;
        if (v < s_occRow[ri]) s_occRow[ri] = v;

        const uint8_t nm = (uint8_t)(s_occCol[ri] | cb);
        if (nm == s_occCol[ri]) continue;       // 该 tile 行没有新增覆盖列
        s_occCol[ri] = nm;
        if (nm != 0xFF) continue;               // 该 tile 行尚未完全覆盖

        const uint8_t mk = (uint8_t)(s_occMask[ti2] | bit);
        if (mk == s_occMask[ti2]) continue;
        s_occMask[ti2] = mk;
        if (mk != 0xFF) continue;               // 仍有 tile 行未完全覆盖

        // 8 行均已覆盖：该 tile 已盖满，取 8 行中的最小 q 作为最终值
        const int base = (y & ~(R3_OCC_TILE - 1)) * R3_OCC_TW;
        uint16_t mn = 0xFFFF;
        for (int k = 0; k < R3_OCC_TILE; k++) {
            const uint16_t vv = s_occRow[base + k * R3_OCC_TW + t];
            if (vv < mn) mn = vv;
        }
        s_occZ[ti2] = mn;
        g_statOccFull++;
    }
}

// 整件判定：返回 true 表示该件被遮挡，可整件跳过。
static inline bool occTest(const Mesh& m) {
    if (!s_occAct) return false;
    if (m.room & R3_ROOM_SKY) return false;    // 天空盒作为背景，不参与剔除

    const float S = R3_VTX_SCALE;
    // 资产的包围球半径按整数存储，可能偏小 1 个单位，此处补偿 2 个单位
    const float r  = ((float)m.rad + 2.0f) * S;
    const float dx = (float)m.cx * S - g_eyePos.x;
    const float dy = (float)m.cy * S - g_eyePos.y;
    const float dz = (float)m.cz * S - g_eyePos.z;

    const float vz = dx * g_camFwd.x + dy * g_camFwd.y + dz * g_camFwd.z;
    const float zc = vz - r;                   // 球面最近点的视图深度
    if (zc < R3_NEAR_Z * 2.0f) return false;

    const float qn = R3_DEPTH_K / zc;          // 球面最近点的 q
    if (qn > (float)R3_DEPTH_MAX) return false;

    const float vx = dx * g_camRight.x + dy * g_camRight.y + dz * g_camRight.z;
    const float vy = dx * g_camUp.x    + dy * g_camUp.y    + dz * g_camUp.z;
    const float sx = g_cx + vx / vz * g_focal;
    const float sy = g_cy - vy / vz * g_focal;
    const float rp = r / zc * g_focal * 1.25f; // 25% 余量，确保包围球完全位于裁剪框内

    // 包围球出屏时不判定，交由视锥剔除处理；此处仅判断是否被遮挡
    if (sx - rp < 0.0f || sy - rp < 0.0f ||
        sx + rp > (float)(SCR_W - 1) || sy + rp > (float)(SCR_H - 1)) return false;

    const int x0 = (int)(sx - rp) >> R3_OCC_SHIFT;
    const int x1 = (int)(sx + rp) >> R3_OCC_SHIFT;
    const int y0 = (int)(sy - rp) >> R3_OCC_SHIFT;
    const int y1 = (int)(sy + rp) >> R3_OCC_SHIFT;
    // +1 使截断后的整数阈值 >= 浮点 qn：判据必须保持保守，避免将 1232.7
    // 截断为 1232 而误剔。
    const uint16_t q16 = (uint16_t)(qn + 1.0f);

    for (int ty = y0; ty <= y1; ty++) {
        const uint16_t* zr = s_occZ + ty * R3_OCC_TW;
        for (int tx = x0; tx <= x1; tx++) {
            // 该 tile 必须被更近的内容完全覆盖才能拦截；0 表示尚未盖满。
            if (zr[tx] <= q16) return false;
        }
    }
    return true;
}

// 平面着色：每个三角形一个颜色。
// a == 255 走不透明路径（写深度）；a < 255 仅读深度、不写深度，与已有像素混合。
//
// 实现要点：
//   * 不内联进 drawMesh()：内联会增加寄存器压力，导致逐像素循环产生栈溢出读写
//   * 雾/逐像素雾分支移到行外，每种情况使用独立的内层循环
//   * 逐像素仅保留深度移位、比较与写色；雾直接在 565 分量上混合
//   * 行首 x、深度、颜色均采用增量步进，避免每行执行 64 位乘法
static R3_AI inline uint16_t fogColSwap(int fogR5, int fogG6, int fogB5) {
    return (uint16_t)((fogR5 << 3) | (fogG6 >> 3) | ((fogG6 & 7) << 13) | (fogB5 << 8));
}
// 缓冲中的 565 已字节交换：低字节 = r5<<3 | g6>>3，高字节 = (g6&7)<<5 | b5
static R3_AI inline void unpack565s(uint16_t c, int& r5, int& g6, int& b5) {
    r5 = (c >> 3) & 31;
    g6 = ((c & 7) << 3) | ((c >> 13) & 7);   // 低字节的低 3 位对应 g6 高 3 位；高字节的高 3 位对应 g6 低 3 位
    b5 = (c >> 8) & 31;
}
static R3_AI inline uint16_t pack565s(int r5, int g6, int b5) {
    return (uint16_t)((r5 << 3) | (g6 >> 3) | ((g6 & 7) << 13) | (b5 << 8));
}
// 与 fogMix565 逐位一致：r' = r + ((fogR - r) * f >> 8)。
// 结果位于 [r, fogR] 区间内，无需额外范围夹取。
static R3_AI inline uint16_t fogBlendS(int r5, int g6, int b5, int f,
                                 int fogR5, int fogG6, int fogB5) {
    r5 += ((fogR5 - r5) * f) >> 8;
    g6 += ((fogG6 - g6) * f) >> 8;
    b5 += ((fogB5 - b5) * f) >> 8;
    return pack565s(r5, g6, b5);
}

template <bool QFAST, bool PERPIX>
static __attribute__((noinline)) uint32_t flatPixels(uint16_t* __restrict zp, uint16_t* __restrict xp, int n,
                                  int32_t q4, int32_t A4, uint16_t col,
                                  int cR5, int cG6, int cB5,
                                  const uint16_t* __restrict fogLut,
                                  int fogQFar, int fogSpan, int fogMul,
                                  int fogR5, int fogG6, int fogB5,
                                  uint16_t* __restrict mid, uint16_t midId,
                                  uint8_t* __restrict zf) {
    uint32_t wrote = 0;
    for (int i = 0; i < n; i++, q4 += A4) {
        int32_t t = q4;
        if (!QFAST) { if (t < 0) t = 0; else if (t > R3_QMAX) t = R3_QMAX; }
        const uint16_t q = (uint16_t)(t >> R3_QF);
        const uint16_t zq = zp[i];
        if (q < zq) continue;
        if (q == zq) {
            if (!zf) continue;
            if ((uint8_t)((t >> (R3_QF - 8)) & 0xFF) <= zf[i]) continue;
        }
        uint16_t cv = col;
        if (PERPIX) {
            int d = (int)q - fogQFar;
            if (d < 0) d = 0; else if (d > fogSpan) d = fogSpan;
            const int f = (int)fogLut[(d * fogMul) >> 16];
            cv = fogBlendS(cR5, cG6, cB5, f, fogR5, fogG6, fogB5);
        }
        zp[i] = q;
        if (zf) zf[i] = (uint8_t)((t >> (R3_QF - 8)) & 0xFF);
        xp[i] = cv;
        if (mid) mid[i] = midId;
        wrote++;
    }
    return wrote;
}

static __attribute__((noinline)) void rasterFlat(int X[3], int Y[3], int32_t Q[3],
                                                        int32_t FX[3], int32_t FY[3],
                                                        uint16_t col, uint8_t a) {
    Span s;
    if (!spanSetup(X, Y, Q, FX, FY, s)) return;
    const int32_t A4 = s.A4, B4 = s.B4;
    const bool fOn = g_fogOn && !g_noFogMesh;
    const bool occRec = s_occAct && (a >= 255);   // 半透明不写 z, 不参与记账
    const uint16_t id = g_meshId;

    // 将全局量局部化：循环中的指针写入会阻止编译器把 g_fogLut 等提升到循环外
    const uint16_t* const fogLut = g_fogLut;
    const int fogQFar = g_fogQFar, fogSpan = g_fogSpan, fogMul = g_fogMul;
    const int fogR5 = g_fogR5, fogG6 = g_fogG6, fogB5 = g_fogB5;
    const uint16_t fogCol = fogColSwap(fogR5, fogG6, fogB5);
    int cR5, cG6, cB5;
    unpack565s(col, cR5, cG6, cB5);
    uint16_t* const midBase = g_midAct;
    // 户外不透明面：描边 id 仅在深度测试通过时逐像素写入，与深度归属一致；
    // 室内与半透明路径保持按扫描线整段写入。
    const bool midPass = midBase && g_litOutdoor && a >= 255;
    const bool midOld  = midBase && !midPass;

    // 深度行首与扫描线端点按 y 增量步进（纯加法，精确）。
    // spanSetup 已把三条边的起点统一到 y=ys 行中心，循环内每行只加斜率。
    const int32_t sL = s.slopeL, sS1 = s.slopeS1, sS2 = s.slopeS2;
    const int64_t bxL = s.bxL, bxS1 = s.bxS1, bxS2 = s.bxS2;
    const bool fastE = s.fastE;
    int32_t xl32 = 0, xr132 = 0, xr232 = 0;
    if (fastE) {
        xl32  = (int32_t)bxL;
        xr132 = (int32_t)bxS1;
        xr232 = (int32_t)bxS2;
    }
    int64_t rowQ = s.C4 + (int64_t)B4 * s.ys;

    for (int y = s.ys; y <= s.ye; y++) {
        int32_t xlc, xrc;
        if (fastE) {
            int32_t a = xl32;
            int32_t b = (y < s.splitY) ? xr132 : xr232;
            if (a > b) { const int32_t t = a; a = b; b = t; }
            xlc = a < -R3_XCLAMP ? -R3_XCLAMP : (a > R3_XCLAMP ? R3_XCLAMP : a);
            xrc = b < -R3_XCLAMP ? -R3_XCLAMP : (b > R3_XCLAMP ? R3_XCLAMP : b);
            xl32 += sL; xr132 += sS1; xr232 += sS2;
        } else {
            const int yy = y - s.ys;
            int64_t xlw = bxL + (int64_t)yy * sL;
            int64_t xrw = (y < s.splitY) ? (bxS1 + (int64_t)yy * sS1)
                                         : (bxS2 + (int64_t)yy * sS2);
            if (xlw > xrw) { const int64_t t = xlw; xlw = xrw; xrw = t; }
            xlc = (int32_t)(xlw < -R3_XCLAMP ? -R3_XCLAMP : (xlw > R3_XCLAMP ? R3_XCLAMP : xlw));
            xrc = (int32_t)(xrw < -R3_XCLAMP ? -R3_XCLAMP : (xrw > R3_XCLAMP ? R3_XCLAMP : xrw));
        }
        int xs = (xlc + 32767) >> 16;
        int xe = (xrc + 32767) >> 16;
        if (xs < 0) xs = 0;
        if (xe > SCR_W - 1) xe = SCR_W - 1;

        if (xs > xe) { rowQ += B4; continue; }
        g_statSpan++;

        // 深度：由平面直接计算首个像素，之后每像素仅加一个整数（平面锚在屏幕原点）。
        int64_t q4w = rowQ + (int64_t)A4 * xs;
        if (q4w < 0) q4w = 0;
        else if (q4w > R3_QMAX) q4w = R3_QMAX;
        int32_t q4 = (int32_t)q4w;

        const int row = y * SCR_W;
        uint16_t* zp = g_zb + row;
        uint16_t* xp = g_fb + row;

        // 准心像素归属（见 g_pickMesh）：仅在中心行且本像素通过深度测试时记录。
        if (a >= 255 && y == SCR_H / 2 && xs <= SCR_W / 2 && SCR_W / 2 <= xe) {
            int32_t qc4 = q4 + (int32_t)((int64_t)(SCR_W / 2 - xs) * A4);
            if (qc4 < 0) qc4 = 0;
            else if (qc4 > R3_QMAX) qc4 = R3_QMAX;
            if (qof(qc4) > zp[SCR_W / 2]) g_pickMesh = g_curMesh;
        }

        // 雾：1/z 沿扫描线线性，由两端浓度确定整行形态
        const int64_t q4end = (int64_t)q4 + (int64_t)(xe - xs) * A4;
        int fA = 0, fB = 0;
        bool perPix = false;
        if (fOn) {
            int32_t q4e = q4end < 0 ? 0 : (q4end > R3_QMAX ? R3_QMAX : (int32_t)q4end);
            fA = fogAt(qof(q4));
            fB = fogAt(qof(q4e));
            perPix = (fA != fB);
        }
        uint16_t fc = col;
        if (fOn && (fA | fB) != 0) fc = (fA == 256) ? fogCol : fogMix565(col, fA);

        // 遮挡剔除记账：仅记录写深度的不透明面。此处 q4 仍为行首值，逐像素循环会修改它。
        if (occRec) occSpanRow(y, xs, xe, q4, A4);

        const int n = xe - xs + 1;
        uint16_t* const zp0 = zp + xs;
        uint16_t* const xp0 = xp + xs;
        uint16_t* const mpP = midPass ? (midBase + row + xs) : nullptr;
        // 户外不透明面：传入亚 LSB 小数位缓冲；室内/半透明传入 nullptr（保持原深度判定）
        uint8_t* const zf0 = (g_litOutdoor && a >= 255) ? (s_zf + row + xs) : nullptr;
        const bool qFast = (q4end >= 0 && q4end <= R3_QMAX);   // q4 行首已夹在 [0, QMAX]

        uint32_t wrote;
        if (a >= 255) {
            if (qFast) {
                wrote = perPix
                    ? flatPixels<true, true>(zp0, xp0, n, q4, A4, col, cR5, cG6, cB5,
                                             fogLut, fogQFar, fogSpan, fogMul, fogR5, fogG6, fogB5,
                                             mpP, id, zf0)
                    : flatPixels<true, false>(zp0, xp0, n, q4, A4, fc, cR5, cG6, cB5,
                                              fogLut, fogQFar, fogSpan, fogMul, fogR5, fogG6, fogB5,
                                              mpP, id, zf0);
            } else {
                wrote = perPix
                    ? flatPixels<false, true>(zp0, xp0, n, q4, A4, col, cR5, cG6, cB5,
                                              fogLut, fogQFar, fogSpan, fogMul, fogR5, fogG6, fogB5,
                                              mpP, id, zf0)
                    : flatPixels<false, false>(zp0, xp0, n, q4, A4, fc, cR5, cG6, cB5,
                                               fogLut, fogQFar, fogSpan, fogMul, fogR5, fogG6, fogB5,
                                               mpP, id, zf0);
            }
        } else {
            // 半透明：通过深度测试后混合，不写深度。玻璃件数量很少，使用简单循环。
            uint32_t w = 0;
            for (int i = 0; i < n; i++, q4 += A4) {
                int32_t t = q4;
                if (t < 0) t = 0; else if (t > R3_QMAX) t = R3_QMAX;
                const uint16_t q = (uint16_t)(t >> R3_QF);
                if (q > zp0[i]) {
                    uint16_t sc = fc;
                    if (perPix) {
                        int d = (int)q - fogQFar;
                        if (d < 0) d = 0; else if (d > fogSpan) d = fogSpan;
                        const int f = (int)fogLut[(d * fogMul) >> 16];
                        sc = fogBlendS(cR5, cG6, cB5, f, fogR5, fogG6, fogB5);
                    }
                    xp0[i] = blend565(xp0[i], sc, a);
                    w++;
                }
            }
            wrote = w;
        }
        g_statPix += wrote;
        g_statPixIter += (uint32_t)n;
        if (wrote) {
            if (y < g_spanY0) g_spanY0 = y;
            if (y > g_spanY1) g_spanY1 = y;
            if (xs < g_rowMin[y]) g_rowMin[y] = (int16_t)xs;
            if (xe > g_rowMax[y]) g_rowMax[y] = (int16_t)xe;
        }
        // 室内与半透明路径：按扫描线整段写入件 id；
        // 户外不透明面已在像素循环中按深度测试结果逐像素写入。
        if (midOld) {
            uint16_t* mp = midBase + row + xs;
            for (int i = 0; i < n; i++) mp[i] = id;
        }
        rowQ += B4;
    }
}

struct ColPlane { int32_t A, B; int64_t C; };
// 求解单条颜色通道的平面，结果与原实现逐位一致。三通道合并到一个函数以共用
// 行列式、顶点坐标与调用开销，各通道仍按原顺序独立计算。
static inline void solveColOne(
        int32_t v0, int32_t v1, int32_t v2,
        int32_t dx10, int32_t dy10, int32_t dx20, int32_t dy20,
        int64_t det, int32_t X0, int32_t Y0, ColPlane& o) {
    const int64_t na = (int64_t)(v1 - v0) * dy20 - (int64_t)(v2 - v0) * dy10;
    const int64_t nb = (int64_t)(v2 - v0) * dx10 - (int64_t)(v1 - v0) * dx20;
    o.A = divPlane(na, det, 8, R3_CLIM);
    o.B = divPlane(nb, det, 8, R3_CLIM);
    o.C = ((int64_t)v0 << 8) - idiv64Fast((na * X0 + nb * Y0) << 8, det);
}
static __attribute__((noinline)) void solveCol3(
        const VCol& c0, const VCol& c1, const VCol& c2,
        int32_t dx10, int32_t dy10, int32_t dx20, int32_t dy20,
        int64_t det, int32_t X0, int32_t Y0, ColPlane cp[3]) {
    solveColOne(c0.r, c1.r, c2.r, dx10, dy10, dx20, dy20, det, X0, Y0, cp[0]);
    solveColOne(c0.g, c1.g, c2.g, dx10, dy10, dx20, dy20, det, X0, Y0, cp[1]);
    solveColOne(c0.b, c1.b, c2.b, dx10, dy10, dx20, dy20, det, X0, Y0, cp[2]);
}

// Gouraud：三个顶点三种颜色，逐像素插值。
// 同一份低模顶点数据下，渐变着色比单色平面着色更能表现空间感；天空盒的
// 地平线渐变也由 2 个三角形通过插值实现。
//
// 三条颜色通道在屏幕空间均为线性，因此同样是每三角形求解一次平面，
// 逐像素加一个整数。颜色使用 8 位小数。
//
// 实现要点：
//   * 雾按行分为三种情况：无雾 / 逐像素雾 / 整行全雾（常数色，跳过颜色插值）
//   * 深度行内不夹取（两端在范围内则中间必然在范围内），逐像素仅一次移位
//   * 颜色夹取改为一次无符号比较，正常几何不进入分支
//   * 雾混合直接在 565 分量上完成，并省略不会触发的范围夹取
template <bool QFAST, int FOGMODE>   // FOGMODE：0 无雾，1 逐像素，2 整行全雾
static __attribute__((noinline)) uint32_t gouraudPixels(uint16_t* __restrict zp, uint16_t* __restrict xp, int n,
                                     int32_t q4, int32_t A4,
                                     int32_t rr, int32_t gg, int32_t bb,
                                     int32_t cA0, int32_t cA1, int32_t cA2,
                                     const uint16_t* __restrict fogLut,
                                     int fogQFar, int fogSpan, int fogMul,
                                     int fogR5, int fogG6, int fogB5, uint16_t fogCol) {
    uint32_t wrote = 0;
    for (int i = 0; i < n; i++, q4 += A4, rr += cA0, gg += cA1, bb += cA2) {
        int32_t t = q4;
        if (!QFAST) { if (t < 0) t = 0; else if (t > R3_QMAX) t = R3_QMAX; }
        const uint16_t q = (uint16_t)(t >> R3_QF);
        if (q <= zp[i]) continue;
        uint16_t cv;
        if (FOGMODE == 2) {
            cv = fogCol;
        } else {
            int ir = rr >> 8, ig = gg >> 8, ib = bb >> 8;
            if ((unsigned)ir > 255u) ir = ir < 0 ? 0 : 255;
            if ((unsigned)ig > 255u) ig = ig < 0 ? 0 : 255;
            if ((unsigned)ib > 255u) ib = ib < 0 ? 0 : 255;
            if (FOGMODE == 0) {
                cv = (uint16_t)((ir & 0xF8) | (ig >> 5) | ((ig & 0x1C) << 11) | ((ib & 0xF8) << 5));
            } else {
                int d = (int)q - fogQFar;
                if (d < 0) d = 0; else if (d > fogSpan) d = fogSpan;
                const int f = (int)fogLut[(d * fogMul) >> 16];
                cv = fogBlendS(ir >> 3, ig >> 2, ib >> 3, f, fogR5, fogG6, fogB5);
            }
        }
        zp[i] = q;
        xp[i] = cv;
        wrote++;
    }
    return wrote;
}

// 逐像素内联版本（仅用于 QFAST=true 快路径）：与 gouraudPixels<true,FOGMODE>
// 逐位一致，省去每行 18 个参数的调用与压栈开销。
template <int FOGMODE>
static R3_HOT inline uint32_t gouraudPixelsFast(
        uint16_t* __restrict zp, uint16_t* __restrict xp, int n,
        int32_t q4, int32_t A4,
        int32_t rr, int32_t gg, int32_t bb,
        int32_t cA0, int32_t cA1, int32_t cA2,
        const uint16_t* __restrict fogLut,
        int fogQFar, int fogSpan, int fogMul,
        int fogR5, int fogG6, int fogB5, uint16_t fogCol) {
    uint32_t wrote = 0;
    for (int i = 0; i < n; i++, q4 += A4, rr += cA0, gg += cA1, bb += cA2) {
        const uint16_t q = (uint16_t)(q4 >> R3_QF);
        if (q <= zp[i]) continue;
        uint16_t cv;
        if (FOGMODE == 2) {
            cv = fogCol;
        } else {
            int ir = rr >> 8, ig = gg >> 8, ib = bb >> 8;
            if ((unsigned)ir > 255u) ir = ir < 0 ? 0 : 255;
            if ((unsigned)ig > 255u) ig = ig < 0 ? 0 : 255;
            if ((unsigned)ib > 255u) ib = ib < 0 ? 0 : 255;
            if (FOGMODE == 0) {
                cv = (uint16_t)((ir & 0xF8) | (ig >> 5) | ((ig & 0x1C) << 11) | ((ib & 0xF8) << 5));
            } else {
                int d = (int)q - fogQFar;
                if (d < 0) d = 0; else if (d > fogSpan) d = fogSpan;
                const int f = (int)fogLut[(d * fogMul) >> 16];
                cv = fogBlendS(ir >> 3, ig >> 2, ib >> 3, f, fogR5, fogG6, fogB5);
            }
        }
        zp[i] = q;
        xp[i] = cv;
        wrote++;
    }
    return wrote;
}

// 逐行向遮挡图写入 id，精确覆盖 [p, p+n)。Gouraud 段平均约 3~4 像素：
// 1 像素直接写；2 像素及以上在首尾各写一个重叠的 32 位字（一次写 2 像素）；
// 更长区间的中间部分按 2 像素对齐循环写入。ESP32-S3 支持非对齐 32 位访问；
// 使用 may_alias 防止编译器将定长写优化为 memcpy 调用。
static inline void fillBytesId(uint16_t* p, int n, uint16_t v) {
    const uint32_t v2 = (uint32_t)v | ((uint32_t)v << 16);
    if (n >= 2) {
        *reinterpret_cast<r3_u32a*>(p) = v2;
        *reinterpret_cast<r3_u32a*>(p + n - 2) = v2;
        uint16_t* q = p + 2;
        for (int rem = n - 4; rem > 0; rem -= 2, q += 2)
            *reinterpret_cast<r3_u32a*>(q) = v2;
    } else if (n == 1) {
        p[0] = v;
    }
}

// Gouraud 32 位行状态快路径：面级检查通过后接管整面的逐行/逐像素循环。
// 返回 false 表示需要使用 64 位通用路径（慢边/大斜率/雾表非单调）。
// 与通用路径逐位一致的依据：
//   * fastE 条件与通用路径相同，行首 x 步进同样使用 32 位加法；
//   * 深度/颜色行首与逐步增量在面级上界检查范围内不会溢出 int32，
//     因此 int32 乘加与 int64 乘加再夹取的结果完全相同；
//   * 雾阈值由 buildFogLut 使用 fogAt 二分得到，判定结果与原两次 fogAt 相同。
static __attribute__((noinline)) bool gouraudFaceFast(
        const Span& sr, const ColPlane cp[3],
        bool fOn, bool occRec, uint16_t id, uint8_t a, uint16_t* midBase) {
    if (occRec) return false;   // 遮挡记账走通用路径，热循环中不再保留调用点
    const int ys = sr.ys, ye = sr.ye;
    const int splitY = sr.splitY;
    const int32_t sL = sr.slopeL, sS1 = sr.slopeS1, sS2 = sr.slopeS2;
    const int32_t A4 = sr.A4, B4 = sr.B4;
    const int64_t C4 = sr.C4;
    if (!sr.fastE) return false;

    // 面级 32 位范围检查：y ∈ [ys, ye]，循环末还会再执行一次 +=，故按 ye+1 界定。
    const int64_t maxY = (int64_t)ye + 1;
    const int64_t LIMQ = 0x7F000000ll - (int64_t)R3_QMAX;
    const int64_t qb = abs64(C4) + abs64((int64_t)B4) * maxY
                     + (int64_t)160 * abs64((int64_t)A4);
    if (qb > LIMQ) return false;
    const int32_t cA0 = cp[0].A, cA1 = cp[1].A, cA2 = cp[2].A;
    const int32_t cB0 = cp[0].B, cB1 = cp[1].B, cB2 = cp[2].B;
    const int64_t cC0 = cp[0].C, cC1 = cp[1].C, cC2 = cp[2].C;
    const int64_t LCOL = 0x7F000000ll;
    if (abs64(cC0) + abs64((int64_t)cB0) * maxY + (int64_t)160 * abs64((int64_t)cA0) > LCOL) return false;
    if (abs64(cC1) + abs64((int64_t)cB1) * maxY + (int64_t)160 * abs64((int64_t)cA1) > LCOL) return false;
    if (abs64(cC2) + abs64((int64_t)cB2) * maxY + (int64_t)160 * abs64((int64_t)cA2) > LCOL) return false;
    if (fOn && !g_fogMono) return false;

    int32_t xl32  = (int32_t)sr.bxL;
    int32_t xr132 = (int32_t)sr.bxS1;
    int32_t xr232 = (int32_t)sr.bxS2;
    int32_t rowQ  = (int32_t)(C4  + (int64_t)B4  * ys);
    int32_t rowC0 = (int32_t)(cC0 + (int64_t)cB0 * ys);
    int32_t rowC1 = (int32_t)(cC1 + (int64_t)cB1 * ys);
    int32_t rowC2 = (int32_t)(cC2 + (int64_t)cB2 * ys);

    const uint16_t* const fogLut = g_fogLut;
    const int fogQFar = g_fogQFar, fogSpan = g_fogSpan, fogMul = g_fogMul;
    const int fogR5 = g_fogR5, fogG6 = g_fogG6, fogB5 = g_fogB5;
    const uint16_t fogCol = fogColSwap(fogR5, fogG6, fogB5);
    const int zeroQ = g_fogZeroQ, fullQ = g_fogFullQ;

    uint16_t* zpRow = g_zb + ys * SCR_W;
    uint16_t* xpRow = g_fb + ys * SCR_W;
    uint16_t* midRow = midBase ? midBase + ys * SCR_W : nullptr;
    int16_t* minP = g_rowMin + ys;
    int16_t* maxP = g_rowMax + ys;
    int spY0 = g_spanY0, spY1 = g_spanY1;
    uint32_t spans = 0, pix = 0, iters = 0;
    const int midY = SCR_H / 2, midX = SCR_W / 2;

    for (int y = ys; y <= ye; y++) {
        int32_t ea = xl32;
        int32_t eb = (y < splitY) ? xr132 : xr232;
        if (ea > eb) { const int32_t t = ea; ea = eb; eb = t; }
        const int32_t xlc = ea < -R3_XCLAMP ? -R3_XCLAMP : (ea > R3_XCLAMP ? R3_XCLAMP : ea);
        const int32_t xrc = eb < -R3_XCLAMP ? -R3_XCLAMP : (eb > R3_XCLAMP ? R3_XCLAMP : eb);
        xl32 += sL; xr132 += sS1; xr232 += sS2;
        int xs = (xlc + 32767) >> 16;
        int xe = (xrc + 32767) >> 16;
        if (xs < 0) xs = 0;
        if (xe > SCR_W - 1) xe = SCR_W - 1;

        if (xs <= xe) {
            spans++;
            const int32_t q4raw = rowQ + A4 * xs;
            const int32_t q4 = q4raw < 0 ? 0 : (q4raw > R3_QMAX ? R3_QMAX : q4raw);
            int32_t rr = rowC0 + cA0 * xs;
            rr = rr < -R3_RGLIM ? -R3_RGLIM : (rr > R3_RGLIM ? R3_RGLIM : rr);
            int32_t gg = rowC1 + cA1 * xs;
            gg = gg < -R3_RGLIM ? -R3_RGLIM : (gg > R3_RGLIM ? R3_RGLIM : gg);
            int32_t bb = rowC2 + cA2 * xs;
            bb = bb < -R3_RGLIM ? -R3_RGLIM : (bb > R3_RGLIM ? R3_RGLIM : bb);

            if (y == midY && xs <= midX && midX <= xe) {
                int32_t qc4 = q4 + (midX - xs) * A4;
                if (qc4 < 0) qc4 = 0; else if (qc4 > R3_QMAX) qc4 = R3_QMAX;
                if (qof(qc4) > zpRow[midX]) g_pickMesh = g_curMesh;
            }
            const int n = xe - xs + 1;
            const int32_t q4end = q4 + (n - 1) * A4;
            int fogMode = 0;
            if (fOn) {
                const int32_t q4e = q4end < 0 ? 0 : (q4end > R3_QMAX ? R3_QMAX : q4end);
                const int qA = q4 >> R3_QF;
                const int qB = (int)qof(q4e);
                if (qA >= zeroQ && qB >= zeroQ) fogMode = 0;
                else if (qA <= fullQ && qB <= fullQ) fogMode = 2;
                else fogMode = 1;
            }
            if (occRec) occSpanRow(y, xs, xe, q4, A4);

            uint16_t* const zp0 = zpRow + xs;
            uint16_t* const xp0 = xpRow + xs;
            const bool qFast = (q4end >= 0 && q4end <= R3_QMAX);
            uint32_t wrote;
            if (qFast) {
                if (fogMode == 0)
                    wrote = gouraudPixelsFast<0>(zp0, xp0, n, q4, A4, rr, gg, bb,
                                                 cA0, cA1, cA2, fogLut, fogQFar, fogSpan, fogMul,
                                                 fogR5, fogG6, fogB5, fogCol);
                else if (fogMode == 1)
                    wrote = gouraudPixelsFast<1>(zp0, xp0, n, q4, A4, rr, gg, bb,
                                                 cA0, cA1, cA2, fogLut, fogQFar, fogSpan, fogMul,
                                                 fogR5, fogG6, fogB5, fogCol);
                else
                    wrote = gouraudPixelsFast<2>(zp0, xp0, n, q4, A4, rr, gg, bb,
                                                 cA0, cA1, cA2, fogLut, fogQFar, fogSpan, fogMul,
                                                 fogR5, fogG6, fogB5, fogCol);
            } else {
                if (fogMode == 0)
                    wrote = gouraudPixels<false, 0>(zp0, xp0, n, q4, A4, rr, gg, bb,
                                                    cA0, cA1, cA2, fogLut, fogQFar, fogSpan, fogMul,
                                                    fogR5, fogG6, fogB5, fogCol);
                else if (fogMode == 1)
                    wrote = gouraudPixels<false, 1>(zp0, xp0, n, q4, A4, rr, gg, bb,
                                                    cA0, cA1, cA2, fogLut, fogQFar, fogSpan, fogMul,
                                                    fogR5, fogG6, fogB5, fogCol);
                else
                    wrote = gouraudPixels<false, 2>(zp0, xp0, n, q4, A4, rr, gg, bb,
                                                    cA0, cA1, cA2, fogLut, fogQFar, fogSpan, fogMul,
                                                    fogR5, fogG6, fogB5, fogCol);
            }
            pix += wrote;
            iters += (uint32_t)n;
            if (wrote) {
                if (y < spY0) spY0 = y;
                if (y > spY1) spY1 = y;
                if (xs < minP[0]) minP[0] = (int16_t)xs;
                if (xe > maxP[0]) maxP[0] = (int16_t)xe;
            }
            if (midRow) fillBytesId(midRow + xs, n, id);
        }
        rowQ  += B4;
        rowC0 += cB0; rowC1 += cB1; rowC2 += cB2;
        zpRow += SCR_W; xpRow += SCR_W;
        if (midRow) midRow += SCR_W;
        minP++; maxP++;
    }
    g_statSpan += spans;
    g_statPix += pix;
    g_statPixIter += iters;
    if (spY0 != g_spanY0) g_spanY0 = spY0;
    if (spY1 != g_spanY1) g_spanY1 = spY1;
    return true;
}

// =====================================================================
// 户外透视校正 Gouraud（仅 g_litOutdoor）：
//   屏幕空间线性量 q = w0*q0+w1*q1+w2*q2 与
//   M_c = w0*q0*C0 + w1*q1*C1 + w2*q2*C2；
//   像素颜色 = M_c / q，用于消除仿射插值在大三角形上的明暗断裂。
//   q_i 为投影整数深度（K/z）；颜色取 6 位（与 RGB565 同精度），分子为 Q4 定点；
//   每像素一次 32 位无符号除法求倒数 k = floor(2^32 / q4)，再乘 3 个分子
//   （乘积恒小于 2^32）。
// =====================================================================
#define R3_MLIM   (1 << 26)
#define R3_MSLIM  (1 << 28)
#define R3_M16LIM (R3_MLIM << 4)

struct NumPlane { int32_t A, B; int64_t C; };

static R3_AI inline int c6of(int v) { return g_c6Lut[v]; }

static inline void solveNumOne(int32_t m0, int32_t m1, int32_t m2,
                               int32_t dx10, int32_t dy10, int32_t dx20, int32_t dy20,
                               int64_t det, int32_t X0, int32_t Y0, NumPlane& o) {
    const int64_t na = (int64_t)(m1 - m0) * dy20 - (int64_t)(m2 - m0) * dy10;
    const int64_t nb = (int64_t)(m2 - m0) * dx10 - (int64_t)(m1 - m0) * dx20;
    o.A = divPlane(na, det, 4, R3_MSLIM);
    o.B = divPlane(nb, det, 4, R3_MSLIM);
    o.C = ((int64_t)m0 << 4) - idiv64Fast((na * X0 + nb * Y0) << 4, det);
}

static R3_AI inline float i64ToF(int64_t v) {
    if (v >= -2147483520ll && v <= 2147483520ll) return (float)(int32_t)v;
    return (float)v;
}

// 浮点快路径：na/nb 仍用 int64 精确相减（避免大数相消），两次 divPlane 改为
// 一次倒数乘法。常数项按同一浮点斜率锚定；锚点项离屏过远（|C| >= 2e9）或数值
// 异常时返回 false，由调用方回退到精确整数路径 solveNumOne()（仅极端退化三角形）。
static R3_HOT inline bool solveNumFast(int32_t m0, int32_t m1, int32_t m2,
                                int32_t dx10, int32_t dy10, int32_t dx20, int32_t dy20,
                                float invDet, int32_t X0, int32_t Y0, NumPlane& o) {
    const int64_t na = (int64_t)(m1 - m0) * dy20 - (int64_t)(m2 - m0) * dy10;
    const int64_t nb = (int64_t)(m2 - m0) * dx10 - (int64_t)(m1 - m0) * dx20;
    float af = i64ToF(na) * invDet * 16.0f;
    float bf = i64ToF(nb) * invDet * 16.0f;
    if (!(af > -1e30f && af < 1e30f && bf > -1e30f && bf < 1e30f)) return false;
    if (af >  (float)R3_MSLIM) af =  (float)R3_MSLIM;
    if (af < -(float)R3_MSLIM) af = -(float)R3_MSLIM;
    if (bf >  (float)R3_MSLIM) bf =  (float)R3_MSLIM;
    if (bf < -(float)R3_MSLIM) bf = -(float)R3_MSLIM;
    const float cf = (float)m0 * 16.0f - af * (float)X0 - bf * (float)Y0;
    if (!(cf > -2.0e9f && cf < 2.0e9f)) return false;
    o.A = (int32_t)(af >= 0.0f ? af + 0.5f : af - 0.5f);
    o.B = (int32_t)(bf >= 0.0f ? bf + 0.5f : bf - 0.5f);
    o.C = (int64_t)(int32_t)(cf >= 0.0f ? cf + 0.5f : cf - 0.5f);
    return true;
}

template <bool QFAST, int FOGMODE>
static R3_AI inline uint32_t perspPixels(
        uint16_t* __restrict zp, uint16_t* __restrict xp, int n,
        int32_t q4, int32_t A4,
        int32_t mr, int32_t A0, int32_t mg, int32_t A1, int32_t mb, int32_t A2,
        uint16_t* __restrict mid, uint16_t midId,
        uint8_t* __restrict zf) {
    // 雾参数为帧内只读全局量，由本函数直接读取，避免每次 span 调用传递 8 个栈参数。
    // FOGMODE == 0 的实例不引用这些参数，会被死代码消除。
    const uint16_t* const fogLut = g_fogLut;
    const int fogQFar = g_fogQFar, fogSpan = g_fogSpan, fogMul = g_fogMul;
    const int fogR5 = g_fogR5, fogG6 = g_fogG6, fogB5 = g_fogB5;
    const uint16_t fogCol = (FOGMODE == 2) ? fogColSwap(fogR5, fogG6, fogB5) : (uint16_t)0;
    uint32_t wrote = 0;
#define R3_PERSP_PIX(IDX) do { \
    int32_t t = q4; \
    if (!QFAST) { if (t < 0) t = 0; else if (t > R3_QMAX) t = R3_QMAX; } \
    const uint16_t q = (uint16_t)(t >> R3_QF); \
    const uint16_t zq = zp[IDX]; \
    if (t > 0 && (q > zq || (q == zq && (uint8_t)((t >> (R3_QF - 8)) & 0xFF) > zf[IDX]))) { \
        /* 仅对通过深度测试的像素执行颜色反投影：钳位、除法与打包均在分支内完成。 */ \
        const int32_t mx = t - ((t + 63) >> 6); \
        int32_t cr = mr >> 4; if (cr < 0) cr = 0; if (cr > mx) cr = mx; \
        int32_t cg = mg >> 4; if (cg < 0) cg = 0; if (cg > mx) cg = mx; \
        int32_t cb = mb >> 4; if (cb < 0) cb = 0; if (cb > mx) cb = mx; \
        const uint32_t k = 0xFFFFFFFFu / (uint32_t)t; \
        uint32_t r6 = ((uint32_t)cr * k + (1u << 25)) >> 26; \
        uint32_t g6 = ((uint32_t)cg * k + (1u << 25)) >> 26; \
        uint32_t b6 = ((uint32_t)cb * k + (1u << 25)) >> 26; \
        if (r6 > 63u) r6 = 63u; \
        if (g6 > 63u) g6 = 63u; \
        if (b6 > 63u) b6 = 63u; \
        uint16_t cv; \
        if (FOGMODE == 2) { \
            cv = fogCol; \
        } else if (FOGMODE == 0) { \
            cv = pack565s((int)r6 >> 1, (int)g6, (int)b6 >> 1); \
        } else { \
            int d = (int)q - fogQFar; \
            if (d < 0) d = 0; else if (d > fogSpan) d = fogSpan; \
            const int f = (int)fogLut[(d * fogMul) >> 16]; \
            cv = fogBlendS((int)r6 >> 1, (int)g6, (int)b6 >> 1, f, fogR5, fogG6, fogB5); \
        } \
        zp[IDX] = q; \
        zf[IDX] = (uint8_t)((t >> (R3_QF - 8)) & 0xFF); \
        xp[IDX] = cv; \
        mid[IDX] = midId; \
        wrote++; \
    } \
    q4 += A4; mr += A0; mg += A1; mb += A2; \
} while (0)
    int i = 0;
    if (QFAST) {
        // 仅快路径做 2 倍展开；慢路径保持单步，避免热函数超出 32 KB ICache。
        for (; i + 1 < n; i += 2) {
            R3_PERSP_PIX(i);
            R3_PERSP_PIX(i + 1);
        }
        for (; i < n; i++) {
            R3_PERSP_PIX(i);
        }
    } else {
        for (; i < n; i++) {
            R3_PERSP_PIX(i);
        }
    }
#undef R3_PERSP_PIX
    return wrote;
}

static R3_HOT __attribute__((noinline)) void rasterGouraudPersp(
        int X[3], int Y[3], int32_t Q[3], int32_t FX[3], int32_t FY[3],
        const VCol& c0, const VCol& c1, const VCol& c2, uint8_t a) {
#if R3_PROF
    uint32_t tp0 = rpCyc();
#endif
    // 户外按真实亚像素 y 升序重排，颜色/坐标/亚像素数组须随同一置换重排。
    VCol cc[3] = { c0, c1, c2 };
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 2 - i; j++) {
            if (FY[j] > FY[j + 1]) {
                int t = X[j]; X[j] = X[j + 1]; X[j + 1] = t;
                t = Y[j]; Y[j] = Y[j + 1]; Y[j + 1] = t;
                int32_t tq = Q[j]; Q[j] = Q[j + 1]; Q[j + 1] = tq;
                t = FX[j]; FX[j] = FX[j + 1]; FX[j + 1] = t;
                t = FY[j]; FY[j] = FY[j + 1]; FY[j + 1] = t;
                VCol tc = cc[j]; cc[j] = cc[j + 1]; cc[j + 1] = tc;
            }
        }
    }
    Span s;
    if (!spanSetup(X, Y, Q, FX, FY, s)) {
#if R3_PROF
        RP_ADD(RP_SPAN, tp0);
#endif
        return;
    }
    const int64_t det = s.det;
    const int32_t dx10 = s.X1 - s.X0, dy10 = s.Y1 - s.Y0;
    const int32_t dx20 = s.X2 - s.X0, dy20 = s.Y2 - s.Y0;
    int32_t mR[3], mG[3], mB[3];
    for (int i = 0; i < 3; i++) {
        const int32_t qv = Q[i];
        // 分母平面为 q4 = (Q << 10) 的屏幕线性插值；分子取 Q * c6 * 16，
        // 使 64 * (分子平面) / (分母平面) = 透视校正颜色（c6 为 0..63）。
        mR[i] = qv * (int)g_c6Lut[cc[i].r] * 16;
        mG[i] = qv * (int)g_c6Lut[cc[i].g] * 16;
        mB[i] = qv * (int)g_c6Lut[cc[i].b] * 16;
    }
    NumPlane cp[3];
    {
        const float invDet = fastRcp(i64ToF(det));
        if (!(solveNumFast(mR[0], mR[1], mR[2], dx10, dy10, dx20, dy20, invDet, s.X0, s.Y0, cp[0])
              && solveNumFast(mG[0], mG[1], mG[2], dx10, dy10, dx20, dy20, invDet, s.X0, s.Y0, cp[1])
              && solveNumFast(mB[0], mB[1], mB[2], dx10, dy10, dx20, dy20, invDet, s.X0, s.Y0, cp[2]))) {
            solveNumOne(mR[0], mR[1], mR[2], dx10, dy10, dx20, dy20, det, s.X0, s.Y0, cp[0]);
            solveNumOne(mG[0], mG[1], mG[2], dx10, dy10, dx20, dy20, det, s.X0, s.Y0, cp[1]);
            solveNumOne(mB[0], mB[1], mB[2], dx10, dy10, dx20, dy20, det, s.X0, s.Y0, cp[2]);
        }
    }

    const int32_t A4 = s.A4, B4 = s.B4;
    const bool fOn = g_fogOn && !g_noFogMesh;
    const uint16_t id = g_meshId;
    uint16_t* const midBase = g_midAct;

    const uint16_t* const fogLut = g_fogLut;
    const int fogQFar = g_fogQFar, fogSpan = g_fogSpan, fogMul = g_fogMul;
    const int fogR5 = g_fogR5, fogG6 = g_fogG6, fogB5 = g_fogB5;
    const uint16_t fogCol = fogColSwap(fogR5, fogG6, fogB5);
    const bool fogMono = g_fogMono;
    const int fogZeroQ = g_fogZeroQ, fogFullQ = g_fogFullQ;

    const int32_t sL = s.slopeL, sS1 = s.slopeS1, sS2 = s.slopeS2;
    const int64_t bxL = s.bxL, bxS1 = s.bxS1, bxS2 = s.bxS2;
    const bool fastE = s.fastE;
    int32_t xl32 = 0, xr132 = 0, xr232 = 0;
    if (fastE) {
        xl32  = (int32_t)bxL;
        xr132 = (int32_t)bxS1;
        xr232 = (int32_t)bxS2;
    }

    int64_t rowQ  = s.C4 + (int64_t)B4 * s.ys;
    int64_t rowM0 = cp[0].C + (int64_t)cp[0].B * s.ys;
    int64_t rowM1 = cp[1].C + (int64_t)cp[1].B * s.ys;
    int64_t rowM2 = cp[2].C + (int64_t)cp[2].B * s.ys;
#if R3_PROF
    RP_ADD(RP_SPAN, tp0);
    tp0 = rpCyc();
#endif


    // 32 位快路径判定：行内所有平面值（含行尾 q4end 与夹取余量）均能放入 int32 时，
    // 行循环使用纯 int32 步进（适用于绝大多数三角形）；否则使用 int64 通用路径。
    bool fast32;
    {
        const int64_t aq = A4 < 0 ? -(int64_t)A4 : A4, bq = B4 < 0 ? -(int64_t)B4 : B4;
        fast32 = ((s.C4 < 0 ? -s.C4 : s.C4) + aq * (2 * SCR_W) + bq * SCR_H + R3_QMAX) <= 0x7FFFFFFFll;
        for (int k = 0; k < 3 && fast32; k++) {
            const int64_t a = cp[k].A < 0 ? -(int64_t)cp[k].A : cp[k].A;
            const int64_t b = cp[k].B < 0 ? -(int64_t)cp[k].B : cp[k].B;
            fast32 = ((cp[k].C < 0 ? -cp[k].C : cp[k].C) + a * SCR_W + b * SCR_H) <= 0x7FFFFFFFll;
        }
    }

    if (fast32) {
        const int32_t cA0 = cp[0].A, cB0 = cp[0].B, cA1 = cp[1].A, cB1 = cp[1].B, cA2 = cp[2].A, cB2 = cp[2].B;
        int32_t rq = (int32_t)rowQ, rm0 = (int32_t)rowM0, rm1 = (int32_t)rowM1, rm2 = (int32_t)rowM2;
        for (int y = s.ys; y <= s.ye; y++) {
            int32_t xlc, xrc;
            if (fastE) {
                int32_t a = xl32;
                int32_t b = (y < s.splitY) ? xr132 : xr232;
                if (a > b) { const int32_t t = a; a = b; b = t; }
                xlc = a < -R3_XCLAMP ? -R3_XCLAMP : (a > R3_XCLAMP ? R3_XCLAMP : a);
                xrc = b < -R3_XCLAMP ? -R3_XCLAMP : (b > R3_XCLAMP ? R3_XCLAMP : b);
                xl32 += sL; xr132 += sS1; xr232 += sS2;
            } else {
                const int yy = y - s.ys;
                int64_t xlw = bxL + (int64_t)yy * sL;
                int64_t xrw = (y < s.splitY) ? (bxS1 + (int64_t)yy * sS1)
                                             : (bxS2 + (int64_t)yy * sS2);
                if (xlw > xrw) { const int64_t t = xlw; xlw = xrw; xrw = t; }
                xlc = (int32_t)(xlw < -R3_XCLAMP ? -R3_XCLAMP : (xlw > R3_XCLAMP ? R3_XCLAMP : xlw));
                xrc = (int32_t)(xrw < -R3_XCLAMP ? -R3_XCLAMP : (xrw > R3_XCLAMP ? R3_XCLAMP : xrw));
            }
            int xs = (xlc + 32767) >> 16;
            int xe = (xrc + 32767) >> 16;
            if (xs < 0) xs = 0;
            if (xe > SCR_W - 1) xe = SCR_W - 1;

            if (xs > xe) {
                rq += B4; rm0 += cB0; rm1 += cB1; rm2 += cB2;
                continue;
            }
            g_statSpan++;

            int32_t q4 = rq + A4 * xs;
            if (q4 < 0) q4 = 0; else if (q4 > R3_QMAX) q4 = R3_QMAX;
            int32_t r0 = rm0 + cA0 * xs; if (r0 < 0) r0 = 0; else if (r0 > R3_M16LIM) r0 = R3_M16LIM;
            int32_t g0 = rm1 + cA1 * xs; if (g0 < 0) g0 = 0; else if (g0 > R3_M16LIM) g0 = R3_M16LIM;
            int32_t b0 = rm2 + cA2 * xs; if (b0 < 0) b0 = 0; else if (b0 > R3_M16LIM) b0 = R3_M16LIM;

            const int32_t q4end = q4 + (xe - xs) * A4;
            int fogMode = 0;
            if (fOn) {
                int32_t q4e = q4end < 0 ? 0 : (q4end > R3_QMAX ? R3_QMAX : q4end);
                const int qA = q4 >> R3_QF;
                const int qB = (int)(q4e >> R3_QF);
                if (fogMono) {
                    if (qA >= fogZeroQ && qB >= fogZeroQ) fogMode = 0;
                    else if (qA <= fogFullQ && qB <= fogFullQ) fogMode = 2;
                    else fogMode = 1;
                } else {
                    const int fA = fogAt((uint16_t)qA);
                    const int fB = fogAt((uint16_t)qB);
                    if ((fA | fB) != 0) fogMode = (fA == 256 && fB == 256) ? 2 : 1;
                }
            }
            const int n = xe - xs + 1;
            const int rowOff = y * SCR_W + xs;
            uint16_t* const zp0 = g_zb + rowOff;
            uint16_t* const xp0 = g_fb + rowOff;
            uint8_t* const zf0 = s_zf + rowOff;
            uint16_t* const mp = midBase ? (midBase + rowOff) : (s_midScratch + xs);
            if (y == SCR_H / 2) {
                const int co = SCR_W / 2 - xs;
                if (co >= 0 && co < n) {
                    const int32_t tw = q4 + A4 * co;
                    const int32_t tc = tw < 0 ? 0 : (tw > R3_QMAX ? R3_QMAX : tw);
                    if (tc > 0 && (uint16_t)(tc >> R3_QF) >= zp0[co]) g_pickMesh = g_curMesh;
                }
            }
            const bool qFast = (q4end >= 0 && q4end <= R3_QMAX);
            uint32_t wrote;
#if R3_PROF
            uint32_t tpc = rpCyc();
#endif
            if (qFast) {
                if (fogMode == 0)
                    wrote = perspPixels<true, 0>(zp0, xp0, n, q4, A4, r0, cA0, g0, cA1, b0, cA2, mp, id, zf0);
                else if (fogMode == 1)
                    wrote = perspPixels<true, 1>(zp0, xp0, n, q4, A4, r0, cA0, g0, cA1, b0, cA2, mp, id, zf0);
                else
                    wrote = perspPixels<true, 2>(zp0, xp0, n, q4, A4, r0, cA0, g0, cA1, b0, cA2, mp, id, zf0);
            } else {
                if (fogMode == 0)
                    wrote = perspPixels<false, 0>(zp0, xp0, n, q4, A4, r0, cA0, g0, cA1, b0, cA2, mp, id, zf0);
                else if (fogMode == 1)
                    wrote = perspPixels<false, 1>(zp0, xp0, n, q4, A4, r0, cA0, g0, cA1, b0, cA2, mp, id, zf0);
                else
                    wrote = perspPixels<false, 2>(zp0, xp0, n, q4, A4, r0, cA0, g0, cA1, b0, cA2, mp, id, zf0);
            }
#if R3_PROF
            g_rp[RP_PCALL] += (rpCyc() - tpc);
#endif
            g_statPix += wrote;
            g_statPixIter += (uint32_t)n;
            if (wrote) {
                if (y < g_spanY0) g_spanY0 = y;
                if (y > g_spanY1) g_spanY1 = y;
                if (xs < g_rowMin[y]) g_rowMin[y] = (int16_t)xs;
                if (xe > g_rowMax[y]) g_rowMax[y] = (int16_t)xe;
            }
            rq += B4; rm0 += cB0; rm1 += cB1; rm2 += cB2;
        }
    } else {
    for (int y = s.ys; y <= s.ye; y++) {
        int32_t xlc, xrc;
        if (fastE) {
            int32_t a = xl32;
            int32_t b = (y < s.splitY) ? xr132 : xr232;
            if (a > b) { const int32_t t = a; a = b; b = t; }
            xlc = a < -R3_XCLAMP ? -R3_XCLAMP : (a > R3_XCLAMP ? R3_XCLAMP : a);
            xrc = b < -R3_XCLAMP ? -R3_XCLAMP : (b > R3_XCLAMP ? R3_XCLAMP : b);
            xl32 += sL; xr132 += sS1; xr232 += sS2;
        } else {
            const int yy = y - s.ys;
            int64_t xlw = bxL + (int64_t)yy * sL;
            int64_t xrw = (y < s.splitY) ? (bxS1 + (int64_t)yy * sS1)
                                         : (bxS2 + (int64_t)yy * sS2);
            if (xlw > xrw) { const int64_t t = xlw; xlw = xrw; xrw = t; }
            xlc = (int32_t)(xlw < -R3_XCLAMP ? -R3_XCLAMP : (xlw > R3_XCLAMP ? R3_XCLAMP : xlw));
            xrc = (int32_t)(xrw < -R3_XCLAMP ? -R3_XCLAMP : (xrw > R3_XCLAMP ? R3_XCLAMP : xrw));
        }
        int xs = (xlc + 32767) >> 16;
        int xe = (xrc + 32767) >> 16;
        if (xs < 0) xs = 0;
        if (xe > SCR_W - 1) xe = SCR_W - 1;

        if (xs > xe) {
            rowQ  += B4;
            rowM0 += cp[0].B; rowM1 += cp[1].B; rowM2 += cp[2].B;
            continue;
        }
        g_statSpan++;

        int64_t q4w = rowQ + (int64_t)A4 * xs;
        if (q4w < 0) q4w = 0;
        else if (q4w > R3_QMAX) q4w = R3_QMAX;
        int32_t q4 = (int32_t)q4w;
        int64_t rv = rowM0 + (int64_t)cp[0].A * xs;
        int64_t gv = rowM1 + (int64_t)cp[1].A * xs;
        int64_t bv = rowM2 + (int64_t)cp[2].A * xs;
        int32_t r0 = rv < 0 ? 0 : (rv > R3_M16LIM ? R3_M16LIM : (int32_t)rv);
        int32_t g0 = gv < 0 ? 0 : (gv > R3_M16LIM ? R3_M16LIM : (int32_t)gv);
        int32_t b0 = bv < 0 ? 0 : (bv > R3_M16LIM ? R3_M16LIM : (int32_t)bv);

        const int64_t q4end = (int64_t)q4 + (int64_t)(xe - xs) * A4;
        int fogMode = 0;
        if (fOn) {
            int32_t q4e = q4end < 0 ? 0 : (q4end > R3_QMAX ? R3_QMAX : (int32_t)q4end);
            const int qA = q4 >> R3_QF;
            const int qB = (int)(q4e >> R3_QF);
            if (fogMono) {
                // LUT 单调时使用全雾/无雾阈值判定，与两次 fogAt 逐位等价（同 gouraudFaceFast）
                if (qA >= fogZeroQ && qB >= fogZeroQ) fogMode = 0;
                else if (qA <= fogFullQ && qB <= fogFullQ) fogMode = 2;
                else fogMode = 1;
            } else {
                const int fA = fogAt((uint16_t)qA);
                const int fB = fogAt((uint16_t)qB);
                if ((fA | fB) != 0) fogMode = (fA == 256 && fB == 256) ? 2 : 1;
            }
        }
        const int n = xe - xs + 1;
        uint16_t* const zp0 = g_zb + y * SCR_W + xs;
        uint16_t* const xp0 = g_fb + y * SCR_W + xs;
        uint8_t* const zf0 = s_zf + y * SCR_W + xs;
        // 描边关闭时 mid 指向临时行：内层循环不再逐像素判空，减少一个分支与栈槽
        uint16_t* const mp = midBase ? (midBase + y * SCR_W + xs) : (s_midScratch + xs);
        // 准心像素归属：进入像素循环前按同一判据（t > 0 && q >= zp）预判一次，
        // 命中时记录当前件；内层循环不再逐像素比较 i == centerOff。
        if (y == SCR_H / 2) {
            const int co = SCR_W / 2 - xs;
            if (co >= 0 && co < n) {
                const int64_t tw = (int64_t)q4 + (int64_t)A4 * co;
                const int32_t tc = tw < 0 ? 0 : (tw > R3_QMAX ? R3_QMAX : (int32_t)tw);
                if (tc > 0 && (uint16_t)(tc >> R3_QF) >= zp0[co]) g_pickMesh = g_curMesh;
            }
        }
        const bool qFast = (q4end >= 0 && q4end <= R3_QMAX);
        uint32_t wrote;
        if (qFast) {
            if (fogMode == 0)
                wrote = perspPixels<true, 0>(zp0, xp0, n, q4, A4, r0, cp[0].A, g0, cp[1].A, b0, cp[2].A,
                                              mp, id, zf0);
            else if (fogMode == 1)
                wrote = perspPixels<true, 1>(zp0, xp0, n, q4, A4, r0, cp[0].A, g0, cp[1].A, b0, cp[2].A,
                                              mp, id, zf0);
            else
                wrote = perspPixels<true, 2>(zp0, xp0, n, q4, A4, r0, cp[0].A, g0, cp[1].A, b0, cp[2].A,
                                              mp, id, zf0);
        } else {
            if (fogMode == 0)
                wrote = perspPixels<false, 0>(zp0, xp0, n, q4, A4, r0, cp[0].A, g0, cp[1].A, b0, cp[2].A,
                                               mp, id, zf0);
            else if (fogMode == 1)
                wrote = perspPixels<false, 1>(zp0, xp0, n, q4, A4, r0, cp[0].A, g0, cp[1].A, b0, cp[2].A,
                                               mp, id, zf0);
            else
                wrote = perspPixels<false, 2>(zp0, xp0, n, q4, A4, r0, cp[0].A, g0, cp[1].A, b0, cp[2].A,
                                               mp, id, zf0);
        }
        g_statPix += wrote;
        g_statPixIter += (uint32_t)n;
        if (wrote) {
            if (y < g_spanY0) g_spanY0 = y;
            if (y > g_spanY1) g_spanY1 = y;
            if (xs < g_rowMin[y]) g_rowMin[y] = (int16_t)xs;
            if (xe > g_rowMax[y]) g_rowMax[y] = (int16_t)xe;
        }
        rowQ  += B4;
        rowM0 += cp[0].B; rowM1 += cp[1].B; rowM2 += cp[2].B;
    }
    }
#if R3_PROF
    RP_ADD(RP_PIX, tp0);
#endif
}

static R3_HOT __attribute__((noinline)) void rasterGouraud(int X[3], int Y[3], int32_t Q[3],
                                                           int32_t FX[3], int32_t FY[3],
                                                           const VCol& c0, const VCol& c1, const VCol& c2,
                                                           uint8_t a) {
    if (g_litOutdoor) {
        if (a >= 255) rasterGouraudPersp(X, Y, Q, FX, FY, c0, c1, c2, a);
        else          rasterFlat(X, Y, Q, FX, FY, packRGB(c0.r, c0.g, c0.b), a);
        return;
    }
    Span s;
    if (!spanSetup(X, Y, Q, FX, FY, s)) return;
    const int32_t A4 = s.A4, B4 = s.B4;
    const bool fOn = g_fogOn && !g_noFogMesh;
    const bool occRec = s_occAct && (a >= 255);   // 半透明不写 z, 不参与记账
    const uint16_t id = g_meshId;

    // 颜色平面：与深度共用 det，三条通道各解一次。斜率夹取到 ±R3_CLIM，锚点为屏幕原点。
    const int64_t det = s.det;
    const int32_t dx10 = s.X1 - s.X0, dy10 = s.Y1 - s.Y0;
    const int32_t dx20 = s.X2 - s.X0, dy20 = s.Y2 - s.Y0;
    ColPlane cp[3];
    solveCol3(c0, c1, c2, dx10, dy10, dx20, dy20, det, s.X0, s.Y0, cp);
    if (gouraudFaceFast(s, cp, fOn, occRec, id, a, g_midAct)) return;
    const int32_t cA[3] = { cp[0].A, cp[1].A, cp[2].A };
    const int32_t cB[3] = { cp[0].B, cp[1].B, cp[2].B };
    const int64_t cC[3] = { cp[0].C, cp[1].C, cp[2].C };

    const uint16_t* const fogLut = g_fogLut;
    const int fogQFar = g_fogQFar, fogSpan = g_fogSpan, fogMul = g_fogMul;
    const int fogR5 = g_fogR5, fogG6 = g_fogG6, fogB5 = g_fogB5;
    const uint16_t fogCol = fogColSwap(fogR5, fogG6, fogB5);
    uint16_t* const midBase = g_midAct;

    // 深度与三通道颜色的行首按 y 增量步进（纯加法，精确）。
    // 扫描线两端：原式 X<<16 + trunc((2*dy+1)*slope/2) 精确等价于
    //   X<<16 + c(slope) + dy*slope (dy >= 0)。绝大多数三角形的三个端点值
    // 在整个行范围内均可放入 int32，逐行只需 3 次 32 位加法；放不下的情况
    // （斜率被夹取或顶点过远的退化三角形）使用 64 位公式，结果逐位一致。
    const int32_t sL = s.slopeL, sS1 = s.slopeS1, sS2 = s.slopeS2;
    const int64_t x0b  = (int64_t)s.X0 * 65536 + edgeConst(sL);
    const int64_t xr1b = (int64_t)s.X0 * 65536 + edgeConst(sS1);
    const int64_t xr2b = (int64_t)s.X1 * 65536 + edgeConst(sS2);
    const int64_t k1a = s.ys - s.Y0, k1b = s.ye - s.Y0;
    const int64_t k1 = (k1a < 0 ? -k1a : k1a) > (k1b < 0 ? -k1b : k1b)
                     ? (k1a < 0 ? -k1a : k1a) : (k1b < 0 ? -k1b : k1b);
    const int64_t k2a = s.ys - s.Y1, k2b = s.ye - s.Y1;
    const int64_t k2 = (k2a < 0 ? -k2a : k2a) > (k2b < 0 ? -k2b : k2b)
                     ? (k2a < 0 ? -k2a : k2a) : (k2b < 0 ? -k2b : k2b);
    const int64_t ELIM = 0x7FFF0000ll;
    const int64_t aL  = sL  < 0 ? -(int64_t)sL  : (int64_t)sL;
    const int64_t aS1 = sS1 < 0 ? -(int64_t)sS1 : (int64_t)sS1;
    const int64_t aS2 = sS2 < 0 ? -(int64_t)sS2 : (int64_t)sS2;
    const int64_t bL  = x0b  < 0 ? -x0b  : x0b;
    const int64_t bS1 = xr1b < 0 ? -xr1b : xr1b;
    const int64_t bS2 = xr2b < 0 ? -xr2b : xr2b;
    const bool fastE = (bL + aL * k1 <= ELIM) && (bS1 + aS1 * k1 <= ELIM)
                    && (bS2 + aS2 * k2 <= ELIM);
    int32_t xl32  = (int32_t)(x0b  + k1a * sL);
    int32_t xr132 = (int32_t)(xr1b + k1a * sS1);
    int32_t xr232 = (int32_t)(xr2b + k2a * sS2);

    int64_t rowQ  = s.C4 + (int64_t)B4 * s.ys;
    int64_t rowC0 = cC[0] + (int64_t)cB[0] * s.ys;
    int64_t rowC1 = cC[1] + (int64_t)cB[1] * s.ys;
    int64_t rowC2 = cC[2] + (int64_t)cB[2] * s.ys;

    for (int y = s.ys; y <= s.ye; y++) {
        int32_t xlc, xrc;
        if (fastE) {
            int32_t a = xl32;
            int32_t b = (y < s.Y1) ? xr132 : xr232;
            if (a > b) { const int32_t t = a; a = b; b = t; }
            xlc = a < -R3_XCLAMP ? -R3_XCLAMP : (a > R3_XCLAMP ? R3_XCLAMP : a);
            xrc = b < -R3_XCLAMP ? -R3_XCLAMP : (b > R3_XCLAMP ? R3_XCLAMP : b);
            xl32 += sL; xr132 += sS1; xr232 += sS2;
        } else {
            const int dy = y - s.Y0;
            int64_t xlw = (int64_t)s.X0 * 65536 + idiv64((int64_t)(2 * dy + 1) * s.slopeL, 2);
            int64_t xrw;
            if (y < s.Y1)
                xrw = (int64_t)s.X0 * 65536 + idiv64((int64_t)(2 * dy + 1) * s.slopeS1, 2);
            else {
                const int dy1 = y - s.Y1;
                xrw = (int64_t)s.X1 * 65536 + idiv64((int64_t)(2 * dy1 + 1) * s.slopeS2, 2);
            }
            if (xlw > xrw) { const int64_t t = xlw; xlw = xrw; xrw = t; }
            xlc = (int32_t)(xlw < -R3_XCLAMP ? -R3_XCLAMP : (xlw > R3_XCLAMP ? R3_XCLAMP : xlw));
            xrc = (int32_t)(xrw < -R3_XCLAMP ? -R3_XCLAMP : (xrw > R3_XCLAMP ? R3_XCLAMP : xrw));
        }
        int xs = (xlc + 32767) >> 16;
        int xe = (xrc + 32767) >> 16;
        if (xs < 0) xs = 0;
        if (xe > SCR_W - 1) xe = SCR_W - 1;

        if (xs > xe) {
            rowQ  += B4;
            rowC0 += cB[0]; rowC1 += cB[1]; rowC2 += cB[2];
            continue;
        }
        g_statSpan++;

        // 行首深度与三通道颜色：平面锚在屏幕原点，使用 x/y 绝对坐标。
        // cA <= 2^20 且 xs <= 159，cA*xs 不会溢出 int32，无需 64 位乘法。
        int64_t q4w = rowQ + (int64_t)A4 * xs;
        if (q4w < 0) q4w = 0;
        else if (q4w > R3_QMAX) q4w = R3_QMAX;
        int32_t q4 = (int32_t)q4w;
        int32_t rr = clampi64(rowC0 + (int64_t)(cA[0] * xs), R3_RGLIM);
        int32_t gg = clampi64(rowC1 + (int64_t)(cA[1] * xs), R3_RGLIM);
        int32_t bb = clampi64(rowC2 + (int64_t)(cA[2] * xs), R3_RGLIM);

        const int row = y * SCR_W;
        uint16_t* zp = g_zb + row;
        uint16_t* xp = g_fb + row;

        // 准心像素归属（与 rasterFlat 中逻辑相同）
        if (y == SCR_H / 2 && xs <= SCR_W / 2 && SCR_W / 2 <= xe) {
            int32_t qc4 = q4 + (int32_t)((int64_t)(SCR_W / 2 - xs) * A4);
            if (qc4 < 0) qc4 = 0;
            else if (qc4 > R3_QMAX) qc4 = R3_QMAX;
            if (qof(qc4) > zp[SCR_W / 2]) g_pickMesh = g_curMesh;
        }

        // 雾行形态：0 无雾（两端均为 0）/ 1 逐像素 / 2 整行全雾
        const int64_t q4end = (int64_t)q4 + (int64_t)(xe - xs) * A4;
        int fogMode = 0;
        if (fOn) {
            int32_t q4e = q4end < 0 ? 0 : (q4end > R3_QMAX ? R3_QMAX : (int32_t)q4end);
            const int fA = fogAt(qof(q4));
            const int fB = fogAt(qof(q4e));
            if ((fA | fB) != 0) fogMode = (fA == 256 && fB == 256) ? 2 : 1;
        }
        // 遮挡剔除记账（同 rasterFlat）：此处 q4 仍为行首值。
        if (occRec) occSpanRow(y, xs, xe, q4, A4);

        const int n = xe - xs + 1;
        uint16_t* const zp0 = zp + xs;
        uint16_t* const xp0 = xp + xs;
        const bool qFast = (q4end >= 0 && q4end <= R3_QMAX);
        uint32_t wrote;
        if (qFast) {
            if (fogMode == 0)
                wrote = gouraudPixels<true, 0>(zp0, xp0, n, q4, A4, rr, gg, bb,
                                               cA[0], cA[1], cA[2], fogLut, fogQFar, fogSpan, fogMul,
                                               fogR5, fogG6, fogB5, fogCol);
            else if (fogMode == 1)
                wrote = gouraudPixels<true, 1>(zp0, xp0, n, q4, A4, rr, gg, bb,
                                               cA[0], cA[1], cA[2], fogLut, fogQFar, fogSpan, fogMul,
                                               fogR5, fogG6, fogB5, fogCol);
            else
                wrote = gouraudPixels<true, 2>(zp0, xp0, n, q4, A4, rr, gg, bb,
                                               cA[0], cA[1], cA[2], fogLut, fogQFar, fogSpan, fogMul,
                                               fogR5, fogG6, fogB5, fogCol);
        } else {
            if (fogMode == 0)
                wrote = gouraudPixels<false, 0>(zp0, xp0, n, q4, A4, rr, gg, bb,
                                                cA[0], cA[1], cA[2], fogLut, fogQFar, fogSpan, fogMul,
                                                fogR5, fogG6, fogB5, fogCol);
            else if (fogMode == 1)
                wrote = gouraudPixels<false, 1>(zp0, xp0, n, q4, A4, rr, gg, bb,
                                                cA[0], cA[1], cA[2], fogLut, fogQFar, fogSpan, fogMul,
                                                fogR5, fogG6, fogB5, fogCol);
            else
                wrote = gouraudPixels<false, 2>(zp0, xp0, n, q4, A4, rr, gg, bb,
                                                cA[0], cA[1], cA[2], fogLut, fogQFar, fogSpan, fogMul,
                                                fogR5, fogG6, fogB5, fogCol);
        }
        g_statPix += wrote;
        g_statPixIter += (uint32_t)n;
        if (wrote) {
            if (y < g_spanY0) g_spanY0 = y;
            if (y > g_spanY1) g_spanY1 = y;
            if (xs < g_rowMin[y]) g_rowMin[y] = (int16_t)xs;
            if (xe > g_rowMax[y]) g_rowMax[y] = (int16_t)xe;
        }
        if (midBase) {
            uint16_t* mp = midBase + row + xs;
            for (int i = 0; i < n; i++) mp[i] = id;
        }
        rowQ  += B4;
        rowC0 += cB[0]; rowC1 += cB[1]; rowC2 += cB[2];
    }
}

// ---------------------------------------------------------------- 线框
static void drawLine(int x0, int y0, int x1, int y1, uint16_t col) {
    int dx = x1 - x0, dy = y1 - y0;
    const int sx = dx >= 0 ? 1 : -1, sy = dy >= 0 ? 1 : -1;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int err = dx - dy;
    // 线框不进行深度测试：线框用于观察结构，显示被遮挡的边更便于阅读。
    for (;;) {
        if ((unsigned)x0 < (unsigned)SCR_W && (unsigned)y0 < (unsigned)SCR_H)
            g_fb[y0 * SCR_W + x0] = col;
        if (x0 == x1 && y0 == y1) break;
        const int e2 = err + err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx)  { err += dx; y0 += sy; }
    }
}

// ---------------------------------------------------------------- 顶点投影缓存
// project() 为纯函数：同一视图空间坐标在同一帧内必然得到相同结果。
// 顶点数据按面存储，盒子等物体的多个面会重复引用同一顶点位置，每个引用都需
// 执行一次软件浮点除法（Xtensa 上的 __divsf3）。缓存可避免重复投影。
//
// 正确性：键为三个 float 的原始位模式；键相同意味着输入逐位相同，输出必然相同，
// 因此命中缓存不会返回错误结果，不影响逐位一致性。
//
// 采用 64 组 2 路组相联：相比直接映射可显著降低冲突，相比 4 路组相联比较次数更少，
// 命中率接近。具体命中率随场景顶点分布变化。
//
// gen 仅用于按件重置，保持局部性（整帧共用一张表会被大量键冲刷）。
// gen 不承担正确性：即使 gen 回绕后匹配到旧项，键匹配仍保证结果正确。
enum { VC_SETS = 64, VC_WAYS = 2 };
struct VProj {
    float    x, y, z;     // 键：视图空间坐标的原始位
    int16_t  sx, sy;      // project() 的屏幕坐标（已夹在 ±20000 内，可放入 int16）
    int32_t  q;           // R3_DEPTH_K / z，已为整数（光栅化仅使用整数深度）
    int32_t  fx, fy;      // 户外真实投影坐标（Q12，1/4096 像素，范围 ±20000*4096）
    uint32_t gen;         // 件序号（见下），结构总大小为 32 字节
};
static VProj   s_vc[VC_SETS][VC_WAYS];
static uint8_t  s_vcNext[VC_SETS];
// 使用 32 位件序号：每件 +1，一帧约 400 件。16 位在 164 帧后回绕，回绕后可能
// 命中件序号与键均相同的旧项，而相机位置已变化，返回的屏幕坐标将错误。
// 32 位需连续运行约三十小时才回绕。
static uint32_t s_vcGen = 1;

static R3_AI inline uint32_t fbits(float f) {
    union { float f; uint32_t u; } cv;
    cv.f = f;
    return cv.u;
}
static R3_AI inline uint32_t vcSet(float x, float y, float z) {
    const uint32_t h = fbits(x) * 0x9E3779B1u ^ fbits(y) * 0x85EBCA77u
                     ^ fbits(z) * 0xC2B2AE3Du;
    return (h ^ (h >> 15)) & (VC_SETS - 1);
}

// ---------------------------------------------------------------- 投影
// 仅执行一次 1/z 除法，屏幕坐标与深度共用；命中缓存时连该除法也省去。
//
// 深度在此处截断为整数（0..R3_DEPTH_MAX）：光栅化全程使用整数步进，避免每像素
// 执行 float→int 转换。
static R3_HOT inline void project(const CVert& v, int& sx, int& sy, int32_t& q,
                                  int32_t* fxOut = nullptr, int32_t* fyOut = nullptr) {
    const uint32_t st = vcSet(v.x, v.y, v.z);
    VProj* const w = s_vc[st];
    for (int i = 0; i < VC_WAYS; i++) {
        if (w[i].gen == s_vcGen && w[i].x == v.x && w[i].y == v.y && w[i].z == v.z) {
            sx = w[i].sx; sy = w[i].sy; q = w[i].q;
            if (fxOut) *fxOut = w[i].fx;
            if (fyOut) *fyOut = w[i].fy;
#if R3_PROF
            g_rp[RP_VCHIT]++;
#endif
            return;
        }
    }
#if R3_PROF
    g_rp[RP_VCMISS]++;
#endif

    const float iz = g_litOutdoor ? fastRcp(v.z) : 1.0f / v.z;
    const int LIM = 20000;
    int px, py;
    int32_t fx = 0, fy = 0;
    if (g_litOutdoor) {
        // 户外保留真实投影坐标 Q12，避免整数截断后边线外推产生溢出；
        // 整数坐标仍按 (int) 截断，与室内逐位一致。
        const float fxf = g_cx + v.x * g_focal * iz;
        const float fyf = g_cy - v.y * g_focal * iz;
        const float limf = (float)LIM;
        if (fxf <= -limf) { px = -LIM; fx = -(LIM << R3_SUB_SHIFT); }
        else if (fxf >= limf) { px = LIM; fx = (LIM << R3_SUB_SHIFT); }
        else { px = (int)fxf; fx = (int32_t)(fxf * (float)R3_SUB_ONE); }
        if (fyf <= -limf) { py = -LIM; fy = -(LIM << R3_SUB_SHIFT); }
        else if (fyf >= limf) { py = LIM; fy = (LIM << R3_SUB_SHIFT); }
        else { py = (int)fyf; fy = (int32_t)(fyf * (float)R3_SUB_ONE); }
    } else {
        // 使用 (int) 截断而非四舍五入；半像素偏差会导致整幅画面偏移
        px = (int)(g_cx + v.x * g_focal * iz);
        py = (int)(g_cy - v.y * g_focal * iz);
    }
    sx = px < -LIM ? -LIM : (px > LIM ? LIM : px);
    sy = py < -LIM ? -LIM : (py > LIM ? LIM : py);
    int qi = (int)(R3_DEPTH_K * iz) + g_projQBias;
    q = qi < 0 ? 0 : (qi > R3_DEPTH_MAX ? R3_DEPTH_MAX : qi);
    if (fxOut) *fxOut = fx;
    if (fyOut) *fyOut = fy;

    VProj& e = w[s_vcNext[st] & (VC_WAYS - 1)];
    s_vcNext[st]++;
    e.x = v.x; e.y = v.y; e.z = v.z;
    e.sx = (int16_t)sx; e.sy = (int16_t)sy; e.q = q;
    e.fx = fx; e.fy = fy;
    e.gen = s_vcGen;
}

// 投影 + 包围盒剔除 + 光栅化。a/b/c 为视图空间顶点。
static R3_HOT inline void emitTri(const CVert& a, const CVert& b, const CVert& c,
                           uint16_t col, uint8_t alpha) {
    int X[3], Y[3];
    int32_t Q[3], FX[3], FY[3];
    project(a, X[0], Y[0], Q[0], &FX[0], &FY[0]);
    project(b, X[1], Y[1], Q[1], &FX[1], &FY[1]);
    project(c, X[2], Y[2], Q[2], &FX[2], &FY[2]);

    // 包围盒剔除（开销最低的判定）
    int minx = min3i(X[0], X[1], X[2]), maxx = max3i(X[0], X[1], X[2]);
    int miny = min3i(Y[0], Y[1], Y[2]), maxy = max3i(Y[0], Y[1], Y[2]);
    if (maxx < 0 || minx > SCR_W - 1 || maxy < 0 || miny > SCR_H - 1) return;
    if (g_litOutdoor) {
        const int64_t detS = ((int64_t)FX[1] - FX[0]) * ((int64_t)FY[2] - FY[0])
                           - ((int64_t)FX[2] - FX[0]) * ((int64_t)FY[1] - FY[0]);
        if (detS == 0) return;
    } else if ((X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]) == 0) {
        return;
    }

    g_statTri++;
    makeDepthPlane(a, b, c);
    rasterFlat(X, Y, Q, FX, FY, col, alpha);
}

static R3_HOT inline void emitTriG(const CVert& a, const CVert& b, const CVert& c,
                            const VCol& c0, const VCol& c1, const VCol& c2,
                            uint8_t alpha) {
    int X[3], Y[3];
    int32_t Q[3], FX[3], FY[3];
#if R3_PROF
    uint32_t t0 = rpCyc();
#endif
    project(a, X[0], Y[0], Q[0], &FX[0], &FY[0]);
    project(b, X[1], Y[1], Q[1], &FX[1], &FY[1]);
    project(c, X[2], Y[2], Q[2], &FX[2], &FY[2]);
#if R3_PROF
    RP_ADD(RP_PROJ, t0);
#endif

    int minx = min3i(X[0], X[1], X[2]), maxx = max3i(X[0], X[1], X[2]);
    int miny = min3i(Y[0], Y[1], Y[2]), maxy = max3i(Y[0], Y[1], Y[2]);
    if (maxx < 0 || minx > SCR_W - 1 || maxy < 0 || miny > SCR_H - 1) return;
    if (g_litOutdoor) {
        const int64_t detS = ((int64_t)FX[1] - FX[0]) * ((int64_t)FY[2] - FY[0])
                           - ((int64_t)FX[2] - FX[0]) * ((int64_t)FY[1] - FY[0]);
        if (detS == 0) return;
    } else if ((X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]) == 0) {
        return;
    }

    g_statTri++;
#if R3_PROF
    t0 = rpCyc();
#endif
    makeDepthPlane(a, b, c);
#if R3_PROF
    RP_ADD(RP_PLANE, t0);
    t0 = rpCyc();
#endif
    // 未实现"半透明 + Gouraud"组合：玻璃为整片单色，插值没有可见收益。
    if (alpha >= 255) rasterGouraud(X, Y, Q, FX, FY, c0, c1, c2, 255);
    else              rasterFlat(X, Y, Q, FX, FY, packRGB(c0.r, c0.g, c0.b), alpha);
#if R3_PROF
    RP_ADD(RP_RAST, t0);
#endif
}

// ---------------------------------------------------------------- 近平面裁剪
static R3_HOT inline int clipNear(const CVert in[3], CVert out[4]) {
    int n = 0;
    for (int i = 0; i < 3; i++) {
        const CVert& A = in[i];
        const CVert& B = in[(i + 1) % 3];
        bool inA = A.z >= R3_NEAR_Z;
        bool inB = B.z >= R3_NEAR_Z;
        if (inA) out[n++] = A;
        if (inA != inB) {
            float t = g_litOutdoor ? (R3_NEAR_Z - A.z) * fastRcp(B.z - A.z) : (R3_NEAR_Z - A.z) / (B.z - A.z);
            CVert v;
            v.x = A.x + (B.x - A.x) * t;
            v.y = A.y + (B.y - A.y) * t;
            v.z = R3_NEAR_Z;
            out[n++] = v;
        }
    }
    return n;
}

// 近平面裁剪 + 顶点色线性插值（户外 Gouraud 使用）：裁剪产生的新顶点颜色按
// 同一参数 t 插值，而非退化为整面平面色。
static R3_HOT inline int clipNearVG(const CVert in[3], const VCol cin[3],
                             CVert out[4], VCol cout[4]) {
    int n = 0;
    for (int i = 0; i < 3; i++) {
        const int j = (i + 1) % 3;
        const CVert& A = in[i];
        const CVert& B = in[j];
        const bool inA = A.z >= R3_NEAR_Z;
        const bool inB = B.z >= R3_NEAR_Z;
        if (inA) { out[n] = A; cout[n] = cin[i]; n++; }
        if (inA != inB) {
            const float t = (R3_NEAR_Z - A.z) / (B.z - A.z);
            CVert v;
            v.x = A.x + (B.x - A.x) * t;
            v.y = A.y + (B.y - A.y) * t;
            v.z = R3_NEAR_Z;
            VCol c;
            c.r = (uint8_t)(cin[i].r + (cin[j].r - cin[i].r) * t + 0.5f);
            c.g = (uint8_t)(cin[i].g + (cin[j].g - cin[i].g) * t + 0.5f);
            c.b = (uint8_t)(cin[i].b + (cin[j].b - cin[i].b) * t + 0.5f);
            out[n] = v; cout[n] = c; n++;
        }
    }
    return n;
}

// ---------------------------------------------------------------- 网格剔除
// 计算该件的距离剔除阈值，rad 为包围球半径（m）。
//
//   rad >= R3_SIZE_KEEP -> 1e30（永不按距离剔除）
//   否则                -> g_farZ * clamp(rad / R3_SIZE_REF, R3_SIZE_MIN, 1)
//
// 因此 g_farZ 表示标准尺寸（2 m）物体的剔除距离：更大物体保留更远，
// 更小物体更早剔除。串口 `[` `]` 调整的即该基准值。
static inline float farZFor(float radM) {
    if (radM >= R3_SIZE_KEEP) return 1e30f;
    float k = radM * (1.0f / R3_SIZE_REF);
    if (k < R3_SIZE_MIN) k = R3_SIZE_MIN;
    if (k > 1.0f) k = 1.0f;
    return g_farZ * k;
}

// 当前绘制件的剔除距离，供三角形级剔除使用。
static float g_meshFarZ = 26.0f;

// ---------------------------------------------------------------- 优先级分档
// 类别通过该件在网格数组中的下标查询。drawScene() 进入时记录数组首地址，
// &m - g_meshBase 即件号，只需一次减法，无需额外查表或内存。
static const Mesh* g_meshBase = nullptr;

// 动态物体：顶点位于 RAM、按帧重建的件（演示中的球体）。
// 它不在场景数组中，&m - g_meshBase 无意义，因此显式排除，使其按普通件规则处理。
static const Mesh* g_dynMesh = nullptr;

// 准心指向的件。drawMesh 在计算顶点色前将反照率向琥珀色偏移，实现高亮：
// 不增加额外渲染遍数，也不改变深度关系（仍是同一批三角形，仅颜色不同）。
static const Mesh* g_hlMesh = nullptr;

// 准心高亮染色：将反照率向琥珀色偏移。drawMesh 与 drawCard 共用同一实现，
// 保证网格与卡片的高亮效果一致。保留原反照率比例，使纹理明暗仍可辨认。
static R3_AI inline void hlTint(int& r, int& g, int& b) {
    r = 190 + ((r * 3) >> 3);
    g = 140 + ((g * 3) >> 3);
    b =  30 + ((b * 3) >> 3);
}

static inline int meshCls(const Mesh& m) {
    if (!g_cullPriOn || !g_meshBase) return CULL_NORMAL;
    if (&m == g_dynMesh) return CULL_NORMAL;
    const uintptr_t base = (uintptr_t)g_meshBase;
    const uintptr_t addr = (uintptr_t)&m;
    if (addr < base) return CULL_NORMAL;
    const uintptr_t diff = addr - base;
    if ((diff % sizeof(Mesh)) != 0) return CULL_NORMAL;
    const uintptr_t ci = diff / sizeof(Mesh);
    const uint8_t* tbl = g_cullClsTbl ? g_cullClsTbl : CULL_CLS;
    const int cnt = g_cullClsTbl ? g_cullClsN : CULL_COUNT;
    if (ci >= (uintptr_t)cnt) return CULL_NORMAL;
    return (int)tbl[ci];
}

// 按优先级计算该件的距离剔除阈值：
//
//   结构  1e30         永不按距离剔除，避免墙体消失后直接露出天空板
//   普通  farZFor(rad) 按包围球尺寸计算
//   小件  g_tinyFarZ   固定距离（m），串口 `P`/`O` 每次 ±1 m
static inline float cullFarZ(int cls, float radM) {
    if (cls == CULL_STRUCT) return 1e30f;
    if (cls == CULL_TINY) return g_tinyFarZ;
    return farZFor(radM);
}

// 包围球与视锥求交。侧面测试以 (z + r) * tan 为边界：使用球远端计算边界，
// 结果偏保守，只会少剔，不会误剔。
//
// 不按房间掩码剔除，跨房间遮挡由深度缓冲处理。
static inline bool meshVisible(const Mesh& m) {
    const float S = R3_VTX_SCALE;
    const int   cls = meshCls(m);
    float dx = (float)m.cx * S - g_eyePos.x;
    float dy = (float)m.cy * S - g_eyePos.y;
    float dz = (float)m.cz * S - g_eyePos.z;
    float r  = (float)m.rad * S;

    float vz = dx * g_camFwd.x + dy * g_camFwd.y + dz * g_camFwd.z;
    if (vz + r < R3_NEAR_Z) { g_statMeshCull++; g_statClsCull[cls]++; return false; }
    // 天空盒不受渲染距离限制，否则调小 farZ 时 28 m 处的天空会先被剔除，
    // 窗外仅剩背景色。
    // 距离阈值按优先级计算：结构件为 1e30，因此"墙体不按距离剔除"是该规则的结果，
    // 而非单独分支。
    if (!(m.room & R3_ROOM_SKY) && vz - r > cullFarZ(cls, r)) {
        g_statMeshCull++; g_statMeshDist++; g_statClsCull[cls]++;
        g_statClsDist[cls]++; return false;
    }

    float vx = dx * g_camRight.x + dy * g_camRight.y + dz * g_camRight.z;
    float lim = (vz + r) * g_tanX;
    if (vx - r > lim || vx + r < -lim) { g_statMeshCull++; g_statClsCull[cls]++; return false; }

    float vy = dx * g_camUp.x + dy * g_camUp.y + dz * g_camUp.z;
    lim = (vz + r) * g_tanY;
    if (vy - r > lim || vy + r < -lim) { g_statMeshCull++; g_statClsCull[cls]++; return false; }

    g_statMeshDraw++;
    g_statClsDraw[cls]++;
    return true;
}

// ---------------------------------------------------------------- 2D LOD 卡片
// 视图空间深度超过阈值的件不再进入三角形管线，直接绘制屏幕对齐的方片。
//
// 一件二十余面的家具需要逐面执行矩阵变换、投影除法、spanSetup 与扫描线设置；
// 卡片只需一次除法与一次 16×16 1-bit 遮罩查表，跳过整段三角形管线。
//
// 三个设计要点：
//
// 1. 整张卡片使用单一深度（件中心）。卡片正对相机，且在 10 m 外通常仅占约
//    2 像素，逐像素深度计算没有可见收益。
//
// 2. 遮罩为 0 的像素跳过，不写颜色也不写深度。这相当于 alpha test，使卡片保留在
//    不透明通道，与网格共用同一套排序与深度测试，无需新增混合逻辑，也不会出现
//    卡片互相穿透的问题。
//
// 3. 亮度离线烘焙。卡片没有面法线，无法逐面计算光照；光照方向为常量，头灯
//    （半径 9 m，二次衰减）在卡片使用距离上已衰减为 0，因此使用平均亮度即可。
//
// 深度为常量而非平面方程，因此光栅化中不需要 spanSetup 或 idiv64，
// 每像素仅一次比较与一次写入。
static __attribute__((noinline)) bool drawCard(const Mesh& mesh, int ci) {
    g_curMesh = &mesh;
    const float S = R3_VTX_SCALE;
    const float dx = (float)mesh.cx * S - g_eyePos.x;
    const float dy = (float)mesh.cy * S - g_eyePos.y;
    const float dz = (float)mesh.cz * S - g_eyePos.z;

    const float vz = dx * g_camFwd.x + dy * g_camFwd.y + dz * g_camFwd.z;
    if (vz < R3_NEAR_Z * 4.0f) return false;  // 距离过近，交回网格路径处理

    // 单次除法同时得到投影中心、屏幕半径与深度。
    // 对比：一个 24 面的件在网格管线中最多需要 60 次 project()（60 次除法）。
    const float iz  = 1.0f / vz;
    const float fz  = g_focal * iz;
    const int   scx = (int)(g_cx + (dx * g_camRight.x + dy * g_camRight.y + dz * g_camRight.z) * fz);
    const int   scy = (int)(g_cy - (dx * g_camUp.x    + dy * g_camUp.y    + dz * g_camUp.z)    * fz);

    int hs = (int)((float)CARD_RAD[ci] * S * fz + 0.5f);   // 方片半边长（像素）
    if (hs < 0) hs = 0;

    int q = (int)(R3_DEPTH_K * iz);
    if (q < 1) q = 1;
    else if (q > R3_DEPTH_MAX) q = R3_DEPTH_MAX;
    const uint16_t q16 = (uint16_t)q;

    // 颜色：烘焙的平均反照率 × 平均亮度，再按整张卡片的单一深度做一次雾混合
    const int sh = g_shadeLut[CARD_SH[ci]];
    int ar = CARD_RGB[ci][0], ag = CARD_RGB[ci][1], ab = CARD_RGB[ci][2];
    if (g_flags & R3F_WHITE) { ar = ag = ab = 208; }
    // 准心指向该件时同样高亮。远处物件多为卡片，若不在此处理，指向远处物件
    // 将没有任何视觉反馈。
    if (&mesh == g_hlMesh) hlTint(ar, ag, ab);
    uint16_t col = packRGB(shadeChan(ar, sh), shadeChan(ag, sh), shadeChan(ab, sh));
    if (g_fogOn) col = fogMix565(col, fogAt(q16));

    const uint16_t id = g_meshId;
    nextMeshId();                           // 一件一个描边 id, 和 drawMesh 一致
    g_statCard++;
    g_statCardSave += (uint32_t)(mesh.vcount / 3);

    // ---- 小于 2 像素见方：直接绘制单像素，不查遮罩。
    // 这是多数卡片的情况。此尺寸下查遮罩存在风险：细长件的遮罩中心位可能为 0，
    // 采样后整件会消失。
    if (hs < 1) {
        if (scx < 0 || scx >= SCR_W || scy < 0 || scy >= SCR_H) return true;
        const int i = scy * SCR_W + scx;
        if (q16 <= g_zb[i]) return true;
        g_zb[i] = q16;
        s_zf[i] = 0;
        g_fb[i] = col;
        if (g_midAct) g_midAct[i] = id;
        // 该像素位于屏幕正中心时，记录准心指向此卡片
        if (scx == SCR_W / 2 && scy == SCR_H / 2) g_pickMesh = &mesh;
        g_statCardPix++;
        g_statSpan++;
        g_statPixIter++;
        if (scy < g_spanY0) g_spanY0 = scy;
        if (scy > g_spanY1) g_spanY1 = scy;
        if (scx < g_rowMin[scy]) g_rowMin[scy] = (int16_t)scx;
        if (scx > g_rowMax[scy]) g_rowMax[scy] = (int16_t)scx;
        return true;
    }

    // ---- 方片 [x0,x1) × [y0,y1)：铺 16×16 遮罩
    //
    // 投影方向按视线主轴选择：沿 Z 轴观察使用 dir0（水平轴 = x），沿 X 轴观察使用
    // dir1（水平轴 = z），即使用垂直于观察方向的剪影。对薄板可得到"正对为面、
    // 侧看为线"的效果；单一方向无法处理门扇沿 -Z 投影为零宽度线的情况。
    const int ax = (fabsf(g_camFwd.x) > fabsf(g_camFwd.z)) ? 1 : 0;
    const uint16_t* const mk = CARD_MASK[ci][ax];

    const int x0 = scx - hs, x1 = scx + hs;
    const int y0 = scy - hs, y1 = scy + hs;
    const int w  = 2 * hs;
    // 16.16 定点步长：每像素仅一次整数加法，无除法。
    const int32_t step = (int32_t)(((uint32_t)CARD_N << 16) / (uint32_t)w);

    const int xs = x0 < 0 ? 0 : x0;
    const int xe = x1 > SCR_W ? SCR_W : x1;
    const int ys = y0 < 0 ? 0 : y0;
    const int ye = y1 > SCR_H ? SCR_H : y1;
    if (xs >= xe || ys >= ye) return true;

    uint32_t wrote = 0;
    int32_t gyq = (int32_t)((int64_t)(ys - y0) * step);
    for (int y = ys; y < ye; y++, gyq += step) {
        int gy = gyq >> 16;
        if (gy >= CARD_N) gy = CARD_N - 1;
        const uint16_t bits = mk[gy];
        if (!bits) continue;

        const int row = y * SCR_W;
        uint16_t* zp = g_zb + row;
        uint16_t* xp = g_fb + row;
        uint16_t* mp = g_midAct ? (g_midAct + row) : nullptr;

        // 准心像素归属：仅中心行进入。遮罩位为 0 的像素不会被绘制，也不应被拾取，
        // 因此此处与下方 alpha test 使用同一判据。
        if (y == SCR_H / 2 && xs <= SCR_W / 2 && SCR_W / 2 < xe) {
            int gxc = (int32_t)((int64_t)(SCR_W / 2 - x0) * step) >> 16;
            if (gxc >= CARD_N) gxc = CARD_N - 1;
            if (gxc >= 0 && ((bits >> gxc) & 1) && q16 > zp[SCR_W / 2])
                g_pickMesh = &mesh;
        }

        int rowWrote = 0;
        int32_t gxq = (int32_t)((int64_t)(xs - x0) * step);
        for (int x = xs; x < xe; x++, gxq += step) {
            int gx = gxq >> 16;
            if (gx >= CARD_N) gx = CARD_N - 1;
            if (!((bits >> gx) & 1)) continue;      // ← alpha test: 不写色也不写 z
            if (q16 > zp[x]) {
                zp[x] = q16;
                s_zf[row + x] = 0;
                xp[x] = col;
                if (mp) mp[x] = id;
                rowWrote++;
            }
        }
        g_statPixIter += (uint32_t)(xe - xs);
        if (rowWrote) {
            wrote += (uint32_t)rowWrote;
            if (y < g_spanY0) g_spanY0 = y;
            if (y > g_spanY1) g_spanY1 = y;
            if (xs < g_rowMin[y]) g_rowMin[y] = (int16_t)xs;
            if (xe - 1 > g_rowMax[y]) g_rowMax[y] = (int16_t)(xe - 1);
        }
        g_statSpan++;
    }
    g_statCardPix += wrote;
    return true;
}

// ---------------------------------------------------------------- 网格提交
// 立即模式：剔除 -> 背面剔除 -> 变换 -> 着色 -> 裁剪 -> 光栅化。
// 不使用中间缓冲或三角形排序；重叠三角形由深度缓冲决定可见性。
static R3_HOT void drawMesh(const Mesh& mesh, bool blend, bool knownVisible = false) {
    if (!mesh.vtx || mesh.vcount == 0 || (mesh.vcount % 3) != 0) return;
    if (!knownVisible && !meshVisible(mesh)) return;

    // 顶点投影缓存按件重置（见 project 上方说明）：整帧共用一张表会被大量键冲刷，
    // 单个件通常只有十余到三十余个不同顶点键。
    s_vcGen++;
    // 户外自发光件深度偏置 +2q：使亮窗/灯罩/炉火与其背后的共面墙/窗框区分先后。
    // 偏置由 spanSetup 加到精确深度平面的常数项上（见 makeDepthPlane）。
    // 室内场景（g_litOutdoor = false）该偏置为 0，输出保持不变。
    g_projQBias = (g_litOutdoor && (mesh.room & R3_ROOM_EMISSIVE)) ? 2 : 0;

    const uint8_t alpha = blend ? mesh.alpha : (uint8_t)255;
    const bool    sky   = (mesh.room & R3_ROOM_SKY) != 0;
    const bool    wire  = (g_flags & R3F_WIRE) != 0;
    const bool    gou   = !wire && (g_flags & R3F_GOURAUD) != 0;
    const bool    white = (g_flags & R3F_WHITE) != 0;
    const float   S     = R3_VTX_SCALE;
    const float   ex = g_eyePos.x, ey = g_eyePos.y, ez = g_eyePos.z;

    g_noFogMesh = sky;
    // 三角形级剔除距离与件级使用同一函数计算：结构件得到 1e30，
    // 因此"墙体不被渲染距离剔除"是该判据的自然结果，无需特例。
    g_meshFarZ = sky ? 1e30f : cullFarZ(meshCls(mesh), (float)mesh.rad * S);
    // 单次指针比较，循环内仅增加一个已计算好的 bool
    const bool hl = (&mesh == g_hlMesh);
    g_curMesh = &mesh;      // 光栅那边靠它记"中心像素归谁"

    // 户外增强光照：自发光标记与每件相关点光源位掩码（按包围球粗筛，逐顶点仅计算可达光源）
    const bool outLit   = g_litOutdoor && (g_flags & R3F_LIGHT) != 0;
    const bool emissive = outLit && (mesh.room & R3_ROOM_EMISSIVE) != 0;
    uint16_t lightMask = 0;
    if (outLit && !emissive && g_lightCount > 0) {
        const float lcx = (float)mesh.cx * S, lcy = (float)mesh.cy * S, lcz = (float)mesh.cz * S;
        const float mr  = (float)mesh.rad * S;
        const int nLights = g_lightCount < R3_MAX_LIGHTS ? g_lightCount : R3_MAX_LIGHTS;
        for (int i = 0; i < nLights; i++) {
            const float dx = g_lights[i].x - lcx, dy = g_lights[i].y - lcy, dz = g_lights[i].z - lcz;
            const float rr = g_lights[i].range + mr;
            if (dx * dx + dy * dy + dz * dz < rr * rr) lightMask |= (uint16_t)(1u << i);
        }
    }

    const float* M = g_view.m;
    const MeshVtx* v = mesh.vtx;
    const MeshVtx* vend = v + mesh.vcount;
#if R3_PROF
    uint32_t tl0 = rpCyc();
#endif

    for (; v < vend; v += 3) {
        g_statTriIn++;
        const MeshVtx& v0 = v[0];

        // 世界空间背面剔除。三个顶点法线相同（面法线烘焙），取第一个即可。
        // 在顶点变换前执行，可省去约一半三角形的矩阵乘法。
        float nx = (float)v0.nx, ny = (float)v0.ny, nz = (float)v0.nz;
        float p0x = (float)v0.x * S, p0y = (float)v0.y * S, p0z = (float)v0.z * S;
        if (nx * (ex - p0x) + ny * (ey - p0y) + nz * (ez - p0z) <= 0.0f) continue;
        g_statInView++;

        const MeshVtx& v1 = v[1];
        const MeshVtx& v2 = v[2];
        float p1x = (float)v1.x * S, p1y = (float)v1.y * S, p1z = (float)v1.z * S;
        float p2x = (float)v2.x * S, p2y = (float)v2.y * S, p2z = (float)v2.z * S;

        CVert a, b, c;
        a.x = M[0] * p0x + M[1] * p0y + M[2]  * p0z + M[3];
        a.y = M[4] * p0x + M[5] * p0y + M[6]  * p0z + M[7];
        a.z = M[8] * p0x + M[9] * p0y + M[10] * p0z + M[11];
        b.x = M[0] * p1x + M[1] * p1y + M[2]  * p1z + M[3];
        b.y = M[4] * p1x + M[5] * p1y + M[6]  * p1z + M[7];
        b.z = M[8] * p1x + M[9] * p1y + M[10] * p1z + M[11];
        c.x = M[0] * p2x + M[1] * p2y + M[2]  * p2z + M[3];
        c.y = M[4] * p2x + M[5] * p2y + M[6]  * p2z + M[7];
        c.z = M[8] * p2x + M[9] * p2y + M[10] * p2z + M[11];

        // 近平面：仅当三个顶点全部位于近平面之后时才丢弃。
        float zmin = a.z < b.z ? (a.z < c.z ? a.z : c.z) : (b.z < c.z ? b.z : c.z);
        float zmax = a.z > b.z ? (a.z > c.z ? a.z : c.z) : (b.z > c.z ? b.z : c.z);
        if (zmax < R3_NEAR_Z) continue;

        // 渲染距离：以三个顶点中最近者（zmin）判断，仅当三个顶点均超出距离时丢弃。
        // 对地面、墙面等横跨整个房间的大三角形，若使用最远点判断会错误剔除近处几何。
        // 距离阈值按件尺寸计算（见 farZFor），结构件为 1e30（永不剔除）。
        if (!sky && zmin > g_meshFarZ) continue;

        // ---------------------------------------------------------- 侧面剔除
        // 在投影除法之前，将完全位于屏幕外的三角形丢弃。
        //
        // Xtensa 上一次 1/z 除法由 libgcc 的 __divsf3 实现（约 190 周期），
        // 三个顶点共约 570 周期。侧面剔除只使用乘加判断，可避免对随后被包围盒
        // 剔除的三角形执行投影。
        //
        // 判据与包围盒条件对应（px < 0 等价于 vx + tanX*vz < 0），阈值使用放宽
        // 2 像素的 g_tanXm/g_tanYm，因此只会少剔，不会误剔，逐像素输出不变。
        //
        // 仅当三个顶点均位于近平面之前（!clipped）时 z 才有意义；裁剪路径另行处理。
        const bool clipped = (a.z < R3_NEAR_Z || b.z < R3_NEAR_Z || c.z < R3_NEAR_Z);
        if (!clipped) {
            const float tX = g_tanXm, tY = g_tanYm;
            if (a.x + tX * a.z < 0 && b.x + tX * b.z < 0 && c.x + tX * c.z < 0) continue;
            if (a.x - tX * a.z > 0 && b.x - tX * b.z > 0 && c.x - tX * c.z > 0) continue;
            if (a.y - tY * a.z > 0 && b.y - tY * b.z > 0 && c.y - tY * c.z > 0) continue;
            if (a.y + tY * a.z < 0 && b.y + tY * b.z < 0 && c.y + tY * c.z < 0) continue;
        }

        if (wire) {
            const uint16_t lc = R3_RGB(120, 230, 160);
            int x0, y0, x1_, y1_;
            int32_t zz;
            if (a.z >= R3_NEAR_Z && b.z >= R3_NEAR_Z) {
                project(a, x0, y0, zz); project(b, x1_, y1_, zz);
                drawLine(x0, y0, x1_, y1_, lc);
            }
            if (b.z >= R3_NEAR_Z && c.z >= R3_NEAR_Z) {
                project(b, x0, y0, zz); project(c, x1_, y1_, zz);
                drawLine(x0, y0, x1_, y1_, lc);
            }
            if (c.z >= R3_NEAR_Z && a.z >= R3_NEAR_Z) {
                project(c, x0, y0, zz); project(a, x1_, y1_, zz);
                drawLine(x0, y0, x1_, y1_, lc);
            }
            g_statTri++;
            continue;
        }

        // 顶点色（用于天空盒渐变）：三个顶点各自的反照率
        int ar = v0.r, ag = v0.g, ab = v0.b;
        int br = v1.r, bg = v1.g, bb = v1.b;
        int dr = v2.r, dg = v2.g, db = v2.b;
        if (white) { ar = ag = ab = br = bg = bb = dr = dg = db = 208; }

        // 准心指向该件时，将反照率向琥珀色偏移。高亮件仍参与同一光照与雾计算，
        // 因此在暗处仍保持较暗，仅表现为自身颜色变化，而非覆盖一层纯色。
        if (hl) { hlTint(ar, ag, ab); hlTint(br, bg, bb); hlTint(dr, dg, db); }

        if (outLit) {
            // 户外增强光照：分通道光照（夕阳 + 半球环境 + 边缘光 + 点光源）/ 自发光直出
            if (emissive) {
                const uint16_t col = packRGB(ar, ag, ab);
                if (!clipped) {
                    emitTri(a, b, c, col, alpha);
                } else {
                    CVert in[3] = {a, b, c}, out[4];
                    int n = clipNear(in, out);
                    for (int k = 1; k + 1 < n; k++)
                        emitTri(out[0], out[k], out[k + 1], col, alpha);
                }
            } else if (gou) {
                VCol k0, k1, k2;
#if R3_PROF
                uint32_t ts0 = rpCyc();
#endif
                const ShadeOutN sn = shadeOutPre(nx, ny, nz);
                shadeOutApply(sn, p0x, p0y, p0z, lightMask, ar, ag, ab, k0);
                shadeOutApply(sn, p1x, p1y, p1z, lightMask, br, bg, bb, k1);
                shadeOutApply(sn, p2x, p2y, p2z, lightMask, dr, dg, db, k2);
#if R3_PROF
                RP_ADD(RP_SHADE, ts0);
                ts0 = rpCyc();
#endif
                if (!clipped) {
                    emitTriG(a, b, c, k0, k1, k2, alpha);
                } else {
                    CVert in[3] = {a, b, c}, out[4];
                    VCol cin[3] = {k0, k1, k2}, cout[4];
                    int n = clipNearVG(in, cin, out, cout);
                    for (int k = 1; k + 1 < n; k++)
                        emitTriG(out[0], out[k], out[k + 1], cout[0], cout[k], cout[k + 1], alpha);
                }
#if R3_PROF
                RP_ADD(RP_EMIT, ts0);
#endif
            } else {
                const float ccx = (p0x + p1x + p2x) * (1.0f / 3.0f);
                const float ccy = (p0y + p1y + p2y) * (1.0f / 3.0f);
                const float ccz = (p0z + p1z + p2z) * (1.0f / 3.0f);
                VCol kc;
                const ShadeOutN sn = shadeOutPre(nx, ny, nz);
                shadeOutApply(sn, ccx, ccy, ccz, lightMask, ar, ag, ab, kc);
                const uint16_t col = packRGB(kc.r, kc.g, kc.b);
                if (!clipped) {
                    emitTri(a, b, c, col, alpha);
                } else {
                    CVert in[3] = {a, b, c}, out[4];
                    int n = clipNear(in, out);
                    for (int k = 1; k + 1 < n; k++)
                        emitTri(out[0], out[k], out[k + 1], col, alpha);
                }
            }
            continue;
        }

        if (gou) {
            // 顶点色仅包含"光照 × 反照率"，雾在光栅化像素循环中按真实深度叠加。
            VCol k0, k1, k2;
            const ShadeN sn = shadePre(nx, ny, nz);
            {
                int sh = shadeApply(sn, p0x, p0y, p0z);
                k0.r = shadeChan(ar, sh);
                k0.g = shadeChan(ag, sh);
                k0.b = shadeChan(ab, sh);
            }
            {
                int sh = shadeApply(sn, p1x, p1y, p1z);
                k1.r = shadeChan(br, sh);
                k1.g = shadeChan(bg, sh);
                k1.b = shadeChan(bb, sh);
            }
            {
                int sh = shadeApply(sn, p2x, p2y, p2z);
                k2.r = shadeChan(dr, sh);
                k2.g = shadeChan(dg, sh);
                k2.b = shadeChan(db, sh);
            }
            if (!clipped) {
                emitTriG(a, b, c, k0, k1, k2, alpha);
            } else {
                // 裁剪生成的新顶点没有插值后的颜色，该片退回平面着色。
                uint16_t col = packRGB(k0.r, k0.g, k0.b);
                CVert in[3] = {a, b, c}, out[4];
                int n = clipNear(in, out);
                for (int k = 1; k + 1 < n; k++)
                    emitTri(out[0], out[k], out[k + 1], col, alpha);
            }
        } else {
            // 平面着色：在面中心（三顶点平均）计算一次光照。雾不在此处计算，
            // 同一面内不同像素距离不同，雾浓度不同，见 rasterFlat。
            float ccx = (p0x + p1x + p2x) * (1.0f / 3.0f);
            float ccy = (p0y + p1y + p2y) * (1.0f / 3.0f);
            float ccz = (p0z + p1z + p2z) * (1.0f / 3.0f);
            int sh = shadeScalar(nx, ny, nz, ccx, ccy, ccz);
            uint16_t col = packRGB(shadeChan(ar, sh),
                                   shadeChan(ag, sh),
                                   shadeChan(ab, sh));
            if (!clipped) {
                emitTri(a, b, c, col, alpha);
            } else {
                CVert in[3] = {a, b, c}, out[4];
                int n = clipNear(in, out);
                for (int k = 1; k + 1 < n; k++)
                    emitTri(out[0], out[k], out[k + 1], col, alpha);
            }
        }
    }
#if R3_PROF
    RP_ADD(RP_LOOP, tl0);
#endif
    nextMeshId();
}

// ---------------------------------------------------------------- 描边
// 基于深度与件 id 的边缘检测，作为一次全屏后处理执行。
//
// 判据有两条：
//   * 相邻像素件 id 不同 -> 绘制边线（物体轮廓、物体与背景分界）
//   * 件 id 相同但 1/z 相差 1.75 倍以上 -> 绘制边线（同一件内部的折角）
//
// 仅比较右邻与下邻，每对像素只判定一次，成本减半。
//
// 描边仅处理可能产生边缘的区域：光栅化时记录每行实际写入的 x 范围
// （g_rowMin/g_rowMax），按行扫描该范围并向左右各扩展 1 像素，用于外轮廓。
// 相比无条件全屏扫描（20480 像素），可跳过近处地面外及门洞背景等无写入区域。
// 已补像素位图辅助函数：按位读取/设置，用于记录本趟已补出的像素。
static inline bool pinBit(const uint32_t* b, int x) {
    return ((b[x >> 5] >> (x & 31)) & 1u) != 0;
}
static inline void pinSet(uint32_t* b, int x) {
    b[x >> 5] |= (1u << (x & 31));
}

static R3_HOT void fillOutdoorPinholes() {
    if (!g_fb || !g_zb) return;
    if (g_spanY1 < g_spanY0) return;          // 整帧没有任何写入：深度全为 0，无空洞可补
    uint16_t* const mid = g_midAct;
    // 仅扫描可能邻接非零深度的窗口：本行与上下两行写入范围的并集，再向左右各扩展 1 像素。
    // 窗口外该行及其上下行均无写入像素，零深度像素的四邻全为 0，任何补洞判据均不成立；
    // 补洞结果也限制在原写入范围内，因此与原全屏扫描逐位等价。
    const int yLo = g_spanY0 > 0 ? g_spanY0 - 1 : 0;
    const int yHi = g_spanY1 + 1 < SCR_H ? g_spanY1 + 1 : SCR_H - 1;
    for (int k = 0; k < 3; k++)
        for (int w = 0; w < (SCR_W + 31) / 32; w++) s_pinRow[k][w] = 0;
    for (int y = yLo; y <= yHi; y++) {
        // 滚动 3 行位图：上一行的已补标记位于 upB，本行位于 curB；
        // 下一行尚未扫描，清空旧槽后复用为下一行的 curB。
        const uint32_t* const upB = s_pinRow[(y + 2) % 3];
        uint32_t* const curB = s_pinRow[y % 3];
        uint32_t* const dnB = s_pinRow[(y + 1) % 3];
        for (int w = 0; w < (SCR_W + 31) / 32; w++) dnB[w] = 0;
        int lo = SCR_W, hi = -1;
        for (int yy = y - 1; yy <= y + 1; yy++) {
            if (yy < 0 || yy >= SCR_H) continue;
            if (g_rowMax[yy] >= g_rowMin[yy]) {
                if (g_rowMin[yy] < lo) lo = g_rowMin[yy];
                if (g_rowMax[yy] > hi) hi = g_rowMax[yy];
            }
        }
        if (hi < lo) continue;
        const int xLo = lo > 0 ? lo - 1 : 0;
        const int xHi = hi + 1 < SCR_W ? hi + 1 : SCR_W - 1;
        uint16_t* const zr = g_zb + y * SCR_W;
        uint16_t* const fr = g_fb + y * SCR_W;
        uint16_t* const mr = mid ? mid + y * SCR_W : nullptr;
        for (int x = xLo; x <= xHi; x++) {
            if (zr[x] != 0) continue;          // 已有深度（含本趟已补）的像素不再处理
            const bool up = y > 0, dn = y + 1 < SCR_H, lf = x > 0, rt = x + 1 < SCR_W;
            // 四邻仅接受本趟补洞前已非零的原始像素：已补出的像素不作为邻接实体，
            // 因此结果与扫描顺序无关，不会沿扫描方向级联扩散。
            const bool uz = up && zr[x - SCR_W] != 0 && !pinBit(upB, x);
            const bool dz = dn && zr[x + SCR_W] != 0;   // 下一行尚未处理，必为原始像素
            const bool lz = lf && zr[x - 1] != 0 && !pinBit(curB, x - 1);
            const bool rz = rt && zr[x + 1] != 0 && !pinBit(curB, x + 1);
            const int inb = (int)uz + (int)dz + (int)lz + (int)rz;
            const int oob = (int)!up + (int)!dn + (int)!lf + (int)!rt;
            if (inb < 2 || inb + oob < 3) continue;
            // 统计空洞连通块：最多 4 个空像素；超过则视为较大破洞，不修补
            int comp[4];
            int cn = 1;
            comp[0] = y * SCR_W + x;
            bool tooBig = false;
            for (int qi = 0; qi < cn && !tooBig; qi++) {
                const int po = comp[qi];
                const int px2 = po % SCR_W, py2 = po / SCR_W;
                const int nb[4] = { po - 1, po + 1, po - SCR_W, po + SCR_W };
                const bool ok[4] = { px2 > 0, px2 + 1 < SCR_W, py2 > 0, py2 + 1 < SCR_H };
                for (int k = 0; k < 4; k++) {
                    if (!ok[k] || g_zb[nb[k]] != 0) continue;
                    bool seen = false;
                    for (int qj = 0; qj < cn; qj++) if (comp[qj] == nb[k]) { seen = true; break; }
                    if (seen) continue;
                    if (cn >= 4) { tooBig = true; break; }
                    comp[cn++] = nb[k];
                }
            }
            if (tooBig) continue;
            // 四邻已排除本趟新补像素，此处取得的 bq 与来源像素必为原始像素。
            int best = -1;
            uint16_t bq = 0;
            if (lz && zr[x - 1] > bq) { bq = zr[x - 1]; best = x - 1; }
            if (rz && zr[x + 1] > bq) { bq = zr[x + 1]; best = x + 1; }
            if (uz && zr[x - SCR_W] > bq) { bq = zr[x - SCR_W]; best = x - SCR_W; }
            if (dz && zr[x + SCR_W] > bq) { bq = zr[x + SCR_W]; best = x + SCR_W; }
            if (best < 0) continue;
            zr[x] = bq;
            s_zf[y * SCR_W + x] = s_zf[y * SCR_W + best];
            fr[x] = fr[best];
            if (mr) mr[x] = mr[best];
            pinSet(curB, x);
        }
    }
}

static R3_HOT void outlinePass() {
    if (!g_mid || g_spanY1 < g_spanY0) return;
    const uint16_t LINE = 0x0000;
    // 条件 y <= g_spanY1 && y < SCR_H - 1：最多扫描到 SCR_H - 2
    const int yEnd = (g_spanY1 < SCR_H - 2) ? g_spanY1 : SCR_H - 2;
    for (int y = g_spanY0; y <= yEnd; y++) {
        const int row = y * SCR_W;
        const uint16_t* zp = g_zb + row;
        const uint16_t* ip = g_mid + row;
        uint16_t* fp = g_fb + row;

        // 本行与下一行写入范围的并集。某一行可能整行被深度测试拒绝（范围无效），
        // 此时仅依赖另一行。
        int lo = SCR_W, hi = -1;
        if (g_rowMax[y] >= g_rowMin[y]) { lo = g_rowMin[y]; hi = g_rowMax[y]; }
        const int yn = y + 1;
        if (yn <= g_spanY1 && g_rowMax[yn] >= g_rowMin[yn]) {
            if (g_rowMin[yn] < lo) lo = g_rowMin[yn];
            if (g_rowMax[yn] > hi) hi = g_rowMax[yn];
        }
        if (hi < lo) continue;
        int xs = lo > 0 ? lo - 1 : 0;
        int xe = hi + 1 < SCR_W ? hi + 1 : SCR_W - 1;
        if (xe > SCR_W - 2) xe = SCR_W - 2;

        // 预先计算下一行指针，避免每像素重复执行 row + SCR_W + x 的地址运算
        const uint16_t* z2p = zp + SCR_W;
        const uint16_t* i2p = ip + SCR_W;
        uint16_t* f2p = fp + SCR_W;
        for (int x = xs; x <= xe; x++) {
            const uint16_t ia = ip[x];
            const uint16_t za = zp[x];
            // 将 4 倍/8 倍系数提到邻居判断外，由两个邻居共用
            const int za4 = (int)za << 2, za8 = (int)za << 3;
            {
                const uint16_t ib = ip[x + 1];
                const uint16_t z2 = zp[x + 1];
                bool e;
                if (ia == ib) {
                    // 同一件内部：仅对明显折角描边（1/z 相差 1.75 倍）
                    e = ia && (za4 > (int)z2 * 7 || ((int)z2 << 2) > (int)za * 7);
                } else {
                    // 件不同：深度需发生跳变（1/z 相差 12.5%）
                    e = (za8 > (int)z2 * 9) || (((int)z2 << 3) > (int)za * 9);
                }
                if (e) fp[x + 1] = LINE;
            }
            {
                const uint16_t ib = i2p[x];
                const uint16_t z2 = z2p[x];
                bool e;
                if (ia == ib) {
                    e = ia && (za4 > (int)z2 * 7 || ((int)z2 << 2) > (int)za * 7);
                } else {
                    e = (za8 > (int)z2 * 9) || (((int)z2 << 3) > (int)za * 9);
                }
                if (e) f2p[x] = LINE;
            }
        }
    }
}

// 整场景提交分为两遍：
//   第一遍：[0, opaque) 不透明件，写深度。
//   第二遍：[opaque, count) 半透明件，由远到近，仅做深度测试，不写深度。
// 顺序不可颠倒：玻璃必须在后方所有物体绘制完成后再混合，否则会混入背景色。
// 清单在烘焙时已按 alpha 分组，无需再次遍历全部网格。
enum { R3_MAX_TRANS = 16, R3_MAX_ORDER = 512 };

// 不透明件排序缓冲。置于静态区而非栈上：512 个 float + 512 个 int16 约 3 KB，
// 放在 loop 任务栈上会挤压其他局部变量。
static float   s_ordKey[R3_MAX_ORDER];
static int32_t s_ordIdx[R3_MAX_ORDER];

static R3_HOT void drawScene(const Mesh* meshes, int opaque, int count) {
    // 描边关闭时不写件 id，可省去每帧 40 KB 的写带宽
    g_midAct = (g_flags & R3F_OUTLINE) ? g_mid : nullptr;

    occClear();
    s_occAct = false;   // 由下方按件数决定是否开启

    // ---- 不透明件：由近到远提交，天空盒置于最后。
    //
    // 排序不改变可见像素：深度测试始终选择更近者。仅在两个面深度完全相等的
    // 接缝像素处，胜出者可能不同，但颜色仅在同一位置替换。
    //
    // 收益来自减少重复像素写入：若按数组原序（天空盒在最前）绘制，远处物体会先
    // 铺满像素，近处物体随后覆盖，每个被覆盖的像素都要完整执行"插值 + 雾 + 打包 +
    // 写回"流程。排序后这些像素在深度测试阶段即被拒绝。
    //
    // 使用中心深度而非近端距离：天花板等包围球半径约 10 m 的件，近端距离可能为负，
    // 会被排到最前，形成最差顺序。
    {
        int n = 0;
        const float S = R3_VTX_SCALE;
        // 优先级表的查表基准：meshCls() 通过 &m - g_meshBase 得到件号。
        // 必须在任何 meshVisible/drawMesh 调用前设置，半透明遍同样复用。
        g_meshBase = meshes;
        g_statClsDraw[0] = g_statClsDraw[1] = g_statClsDraw[2] = 0;
        g_statClsCull[0] = g_statClsCull[1] = g_statClsCull[2] = 0;
        g_statClsDist[0] = g_statClsDist[1] = g_statClsDist[2] = 0;
        g_statClsCard[0] = g_statClsCard[1] = g_statClsCard[2] = 0;
        for (int i = 0; i < opaque; i++) {
            if (!meshVisible(meshes[i])) continue;
            if (n >= R3_MAX_ORDER) { drawMesh(meshes[i], false, true); continue; }
            const Mesh& mm = meshes[i];
            float dx = (float)mm.cx * S - g_eyePos.x;
            float dy = (float)mm.cy * S - g_eyePos.y;
            float dz = (float)mm.cz * S - g_eyePos.z;
            s_ordKey[n] = (mm.room & R3_ROOM_SKY)
                              ? 1e30f
                              : dx * g_camFwd.x + dy * g_camFwd.y + dz * g_camFwd.z;
            if (g_litOutdoor && (mm.room & R3_ROOM_EMISSIVE)) s_ordKey[n] += 1000.0f;
            s_ordIdx[n] = i;
            n++;
        }
        // 插入排序，稳定（仅当严格大于时后移），键相等的件保持原序，
        // 保证每次运行与各实现之间的提交顺序一致。
        for (int i = 1; i < n; i++) {
            float k = s_ordKey[i];
            int32_t o = s_ordIdx[i];
            int j = i - 1;
            while (j >= 0 && s_ordKey[j] > k) {
                s_ordKey[j + 1] = s_ordKey[j];
                s_ordIdx[j + 1] = s_ordIdx[j];
                j--;
            }
            s_ordKey[j + 1] = k;
            s_ordIdx[j + 1] = o;
        }
        // 遮挡剔除启用条件：提交件数过少时，节省的面数不足以抵消记账开销（阈值约 150）
        const bool useOcc = g_occOn && occAvail() && (n >= R3_OCC_MIN_ORDER);
        s_occAct = useOcc;
        // 2D LOD 启用条件。线框模式必须使用真实网格，因为卡片没有边线可绘制。
        const bool useCard = g_cardOn && g_cardTblOk && !(g_flags & R3F_WIRE) && g_cardMaxPx > 0.0f;
        // 将"投影半边长 <= g_cardMaxPx"改写为乘法：R*focal/vz <= maxPx
        //   等价于 vz >= R * (focal/maxPx)，判据中不含除法。
        //
        // 各档参数：
        //   结构  不使用卡片（下方 cls != CULL_STRUCT 条件），避免墙体变为方片遮挡门洞
        //   普通  g_cardDist / g_cardMaxPx
        //   小件  距离 × 0.9 / 像素上限 × 1.2（R3_TINY_CARD_D / R3_TINY_CARD_P），更早替换
        const float cardK = useCard ? (g_focal * (1.0f / g_cardMaxPx)) : 0.0f;
        const float tinyPx = g_cardMaxPx * R3_TINY_CARD_P;
        const float tinyK  = useCard ? (g_focal * (1.0f / tinyPx)) : 0.0f;
        const float tinyD  = g_cardDist * R3_TINY_CARD_D;

        for (int i = 0; i < n; i++) {
            const int ci = s_ordIdx[i];
            const Mesh& mm = meshes[ci];
            const int cls = meshCls(mm);
            const bool skip = useOcc && occTest(mm);
            if (skip) {
                g_statOccCull++;
                g_statOccFace += (uint32_t)(mm.vcount / 3);
                continue;
            }
            // 距离判据直接使用排序键：s_ordKey[i] 即该件在视图空间的 z，无需重算。
            // CARD_RAD[ci] == 0 表示烘焙时跳过（墙/地/天花/天空/半透明），使用真实网格。
            if (useCard && cls != CULL_STRUCT && ci < CARD_COUNT && CARD_RAD[ci]) {
                const bool tiny = (cls == CULL_TINY);
                if (s_ordKey[i] > (tiny ? tinyD : g_cardDist) &&
                    s_ordKey[i] >= (float)CARD_RAD[ci] * R3_VTX_SCALE *
                                   (tiny ? tinyK : cardK)) {
                    if (drawCard(mm, ci)) {
                        g_statClsCard[cls]++;
                        continue;
                    }
                    // vz 过近时 drawCard 返回 false，回退到下方的 drawMesh()
                }
            }
            drawMesh(mm, false, true);
        }
        s_occAct = false;
    }

    int idx[R3_MAX_TRANS];
    float d2[R3_MAX_TRANS];
    int m = 0;
    const float S = R3_VTX_SCALE;
    for (int i = opaque; i < count && m < R3_MAX_TRANS; i++) {
        float dx = (float)meshes[i].cx * S - g_eyePos.x;
        float dy = (float)meshes[i].cy * S - g_eyePos.y;
        float dz = (float)meshes[i].cz * S - g_eyePos.z;
        idx[m] = i;
        d2[m] = dx * dx + dy * dy + dz * dz;
        m++;
    }
    // 插入排序，按距离降序（最远先画）；件数较少，无需快速排序
    for (int i = 1; i < m; i++) {
        int ki = idx[i]; float kd = d2[i];
        int j = i - 1;
        while (j >= 0 && d2[j] < kd) {
            idx[j + 1] = idx[j]; d2[j + 1] = d2[j]; j--;
        }
        idx[j + 1] = ki; d2[j + 1] = kd;
    }
    for (int i = 0; i < m; i++) drawMesh(meshes[idx[i]], true);

#if R3_PROF
    uint32_t td0 = rpCyc();
#endif
    if (g_litOutdoor) fillOutdoorPinholes();
#if R3_PROF
    RP_ADD(RP_PIN, td0);
    td0 = rpCyc();
#endif
    if (g_flags & R3F_OUTLINE) outlinePass();
#if R3_PROF
    RP_ADD(RP_OUTLINE, td0);
#endif
}

// ---------------------------------------------------------------- 光晕 / 粒子
// 后处理叠加：不写深度缓冲、不修改件 id 缓冲，在 drawScene()（含描边）之后调用。
// 颜色直接使用字节交换后的 RGB565 分量（5/6/5），采用加法混合并按雾衰减。
static R3_AI inline void add565Pix(int i, int ar, int ag, int ab) {
    const uint16_t v = g_fb[i];
    int r = ((v >> 3) & 31) + ar; if (r > 31) r = 31;
    int g = (((v & 7) << 3) | ((v >> 13) & 7)) + ag; if (g > 63) g = 63;
    int b = ((v >> 8) & 31) + ab; if (b > 31) b = 31;
    g_fb[i] = (uint16_t)((r << 3) | (g >> 3) | ((g & 7) << 13) | (b << 8));
}

// 世界坐标点 -> 视图/屏幕坐标；返回 false 表示位于近平面之后
static R3_AI inline bool fxProject(float wx, float wy, float wz,
                             int& scx, int& scy, int& q, float& vzOut) {
    const float dx = wx - g_eyePos.x, dy = wy - g_eyePos.y, dz = wz - g_eyePos.z;
    const float vz = dx * g_camFwd.x + dy * g_camFwd.y + dz * g_camFwd.z;
    if (vz < R3_NEAR_Z) return false;
    const float vx = dx * g_camRight.x + dy * g_camRight.y + dz * g_camRight.z;
    const float vy = dx * g_camUp.x    + dy * g_camUp.y    + dz * g_camUp.z;
    const float iz = fastRcp(vz);
    scx = (int)(g_cx + vx * g_focal * iz);
    scy = (int)(g_cy - vy * g_focal * iz);
    q = (int)(R3_DEPTH_K * iz);
    if (q < 1) q = 1; else if (q > R3_DEPTH_MAX) q = R3_DEPTH_MAX;
    vzOut = vz;
    return true;
}

// 加法光晕：屏幕空间径向衰减的方形贴片；逐像素深度测试，允许 0.35 m 世界空间
// 深度容差（使灯头/灯泡自身与光晕同深度时不被遮挡，前方更近的墙/车仍按像素遮挡）。
static R3_HOT void drawGlow(float wx, float wy, float wz, float worldR,
                     int r5, int g6, int b5, int strength) {
    if (!g_fb || !g_zb) return;
    int scx, scy, q; float vz;
    if (!fxProject(wx, wy, wz, scx, scy, q, vz)) return;
    int R = (int)(worldR * g_focal * fastRcp(vz) + 0.5f);
    if (R < 1) R = 1;
    if (R > 22) R = 22;
    if (scx + R < 0 || scx - R >= SCR_W || scy + R < 0 || scy - R >= SCR_H) return;
    float vzAllow = vz - 0.35f;
    if (vzAllow < R3_NEAR_Z) vzAllow = R3_NEAR_Z;
    int qTol = (int)(R3_DEPTH_K * fastRcp(vzAllow)) - q + 1;
    if (qTol < 1) qTol = 1;
    if (g_fogOn) {
        const int f = fogAt((uint16_t)q);
        strength = (strength * (256 - f)) >> 8;
        if (strength <= 0) return;
    }
    const int R2 = R * R;
    const int inv = 65536 / R2;
    const int ys = scy - R < 0 ? 0 : scy - R;
    const int ye = scy + R >= SCR_H ? SCR_H - 1 : scy + R;
    const int xs = scx - R < 0 ? 0 : scx - R;
    const int xe = scx + R >= SCR_W ? SCR_W - 1 : scx + R;
    const int qAllow = q + qTol;
    const int pr = r5 * strength, pg = g6 * strength, pb = b5 * strength;
    const uint16_t* const zbp = g_zb;
    const bool fullX = (scx - R >= 0 && scx + R < SCR_W);   // 整圆位于屏幕内（绝大多数情况）
    for (int y = ys; y <= ye; y++) {
        const int dy = y - scy;
        const int rem0 = R2 - dy * dy;
        if (rem0 < 0) continue;                  // 整行在圆外
        const int hw = s_isqrt[rem0];            // floor(sqrt(rem0)): 行内实际覆盖半径
        const int row = y * SCR_W;
        if (fullX) {
            // 以行中心为轴左右对称：同一 |dx| 的衰减只计算一次，由左右两像素共用
            {
                int f = (rem0 * inv) >> 8;
                f = (f * f) >> 8;
                if (zbp[row + scx] <= qAllow)
                    add565Pix(row + scx, (pr * f) >> 16, (pg * f) >> 16, (pb * f) >> 16);
            }
            int rem = rem0;
            for (int dx = 1; dx <= hw; dx++) {
                rem -= 2 * dx - 1;
                int f = (rem * inv) >> 8;        // 0..256 线性衰减
                f = (f * f) >> 8;                // 平方 -> 中心更亮
                const int ar = (pr * f) >> 16, ag = (pg * f) >> 16, ab = (pb * f) >> 16;
                const int i1 = row + scx + dx, i0 = row + scx - dx;
                if (zbp[i1] <= qAllow) add565Pix(i1, ar, ag, ab);
                if (zbp[i0] <= qAllow) add565Pix(i0, ar, ag, ab);
            }
        } else {
            int x0 = scx - hw < xs ? xs : scx - hw;
            int x1 = scx + hw > xe ? xe : scx + hw;
            if (x0 > x1) continue;
            const int dx0 = x0 - scx;
            int rem = rem0 - dx0 * dx0;          // R2 - dd
            int delta = 2 * dx0 + 1;             // rem(x+1) = rem(x) - delta; delta += 2
            for (int x = x0; x <= x1; x++) {
                if (zbp[row + x] <= qAllow) {
                    int f = (rem * inv) >> 8;    // 0..256 线性衰减
                    f = (f * f) >> 8;            // 平方 -> 中心更亮
                    add565Pix(row + x, (pr * f) >> 16, (pg * f) >> 16, (pb * f) >> 16);
                }
                rem -= delta;
                delta += 2;
            }
        }
    }
}

// 粒子点：世界坐标投影为 1~3 像素的加法亮点，通过深度测试（被遮挡时不绘制），不写深度
static R3_HOT void drawParticlePoint(float wx, float wy, float wz, int size,
                              int r5, int g6, int b5, int alpha) {
    if (!g_fb || !g_zb) return;
    int scx, scy, q; float vz;
    if (!fxProject(wx, wy, wz, scx, scy, q, vz)) return;
    if (scx < 0 || scx >= SCR_W || scy < 0 || scy >= SCR_H) return;
    if (g_fogOn) {
        const int f = fogAt((uint16_t)q);
        alpha = (alpha * (256 - f)) >> 8;
        if (alpha <= 0) return;
    }
    const int ar = (r5 * alpha) >> 8;
    const int ag = (g6 * alpha) >> 8;
    const int ab = (b5 * alpha) >> 8;
    if (size <= 1) {
        const int i = scy * SCR_W + scx;
        if (q <= g_zb[i]) return;
        add565Pix(i, ar, ag, ab);
        return;
    }
    for (int dy = 0; dy < size; dy++) {
        const int y = scy + dy;
        if (y >= SCR_H) break;
        for (int dx = 0; dx < size; dx++) {
            const int x = scx + dx;
            if (x >= SCR_W) break;
            const int i = y * SCR_W + x;
            if (q <= g_zb[i]) continue;
            add565Pix(i, ar, ag, ab);
        }
    }
}

// ---------------------------------------------------------------- 2D 辅助（HUD）
static inline void fillRect(int x, int y, int w, int h, uint16_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCR_W) w = SCR_W - x;
    if (y + h > SCR_H) h = SCR_H - y;
    if (w <= 0 || h <= 0) return;
    uint32_t v = ((uint32_t)c << 16) | c;
    for (int j = 0; j < h; j++) {
        uint16_t* row = g_fb + (y + j) * SCR_W;
        if (x & 1) {
            row[x] = c;
            uint32_t* q = (uint32_t*)(row + x + 1);
            int n2 = (w - 1) >> 1;
            while (n2--) *q++ = v;
            if ((w - 1) & 1) *(uint16_t*)q = c;
        } else {
            uint32_t* q = (uint32_t*)(row + x);
            int n2 = w >> 1;
            while (n2--) *q++ = v;
            if (w & 1) *(uint16_t*)q = c;
        }
    }
}

// ---------------------------------------------------------------- 文字
// 仅保留 7 px 字库：128 行高的屏幕上 7 px 字号可正常使用，其他字号仅增加 flash 占用。
// 更换字体时修改 FONT_PX 并重新生成字模数据。
static inline const Font& curFont() { return r3font::g_font[0]; }

static inline int textWidth(const char* s) {
    const Font& f = curFont();
    int n = 0;
    for (; *s; s++) n++;
    if (!n) return 0;
    return n * f.adv - (f.adv - f.w);
}

static void drawChar(int x, int y, char ch, uint16_t col) {
    const Font& f = curFont();
    int idx = -1;
    for (int i = 0; i < r3font::FONT_CHARS; i++) {
        if (r3font::FONT_INDEX[i] == ch) { idx = i; break; }
    }
    if (idx < 0) return;

    const uint16_t* g = f.bits + idx * f.h;
    int y0 = y < 0 ? 0 : y;
    int y1 = y + f.h; if (y1 > SCR_H) y1 = SCR_H;

    for (int row = y0 - y; row < y1 - y; row++) {
        uint16_t bits = g[row];
        if (!bits) continue;
        uint16_t* line = g_fb + (y + row) * SCR_W;
        while (bits) {
            int cx = __builtin_ctz(bits);
            bits &= (uint16_t)(bits - 1);
            int px = x + cx;
            if (px >= 0 && px < SCR_W) line[px] = col;
        }
    }
}

static void drawText(int x, int y, const char* s, uint16_t col) {
    const Font& f = curFont();
    for (; *s; s++) {
        if (*s != ' ') drawChar(x, y, *s, col);
        x += f.adv;
    }
}

static void drawTextCenter(int y, const char* s, uint16_t col) {
    drawText((SCR_W - textWidth(s)) / 2, y, s, col);
}

}  // namespace r3
