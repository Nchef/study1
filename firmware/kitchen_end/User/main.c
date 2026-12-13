/* ============================================================================
 * 乡村"一老一小"居家安全监护装置 · 厨房端（数字量 DO 版本）
 *
 * 平台：STM32F103C8T6 + 江协科技标准库工程（非 HAL），基于 4-1 OLED 工程改造
 *
 * 引脚分配
 *   OLED   SCL=PB6  SDA=PB7   （引脚在 Hardware/OLED.c 顶部一行切换）
 *   MQ-2   DO =PA0  上拉输入，低电平 = 检测到烟雾
 *   MQ-9   DO =PA1  上拉输入，低电平 = 检测到燃气
 *   DHT22  DATA=PA2 单总线，模块 VCC 必须 3.3V
 *   蜂鸣器  IO =PA3  推挽输出，低电平响
 *
 * 四个设计原则（答辩时可以直接讲）
 *   1. 主循环绝不阻塞：蜂鸣器"滴滴"用节拍器（比较时间戳）实现，
 *      而不是 Delay_ms(100) 卡在循环里 —— 那样采样和显示都会停摆。
 *   2. 读不到就不显示假数据：DHT22 任何一步失败，屏幕显示 --.-，
 *      而不是保留上一次可能已经过期的温度。
 *   3. 上电屏蔽 5 秒：MQ 加热器刚通电时 DO 会乱跳，屏蔽期内不报警。
 *   4. 气体阈值全部在模块的蓝色电位器上，代码不做浓度判断、不报 ppm。
 *
 * 注意：江协这套 OLED 驱动只有 ShowChar/ShowString/ShowNum/ShowSignedNum/
 *       ShowHexNum/ShowBinNum，**没有 OLED_ShowFloatNum**，本文件因此自己把
 *       "25.6" 这样的定点数拆成字符串再显示，不依赖浮点库，也不改驱动。
 * ==========================================================================*/
#include "stm32f10x.h"      /* 标准库设备头文件 */
#include "Delay.h"          /* 江协 Delay：Delay_ms / Delay_us */
#include "OLED.h"           /* 江协 OLED：OLED_Init / OLED_ShowString */
#include "gpio.h"           /* 本工程：MQ2 / MQ9 / 蜂鸣器 */
#include "dht22.h"          /* 本工程：DHT22 单总线 */
#include "Serial.h"         /* 江协 Serial：Serial_Init / Serial_SendByte / Serial_SendString
                             * 用于把厨房数据通过 USART1(PA9, 9600) 发给 ESP32 客厅端 */

/* ---------------- 时间参数（全部以 10ms 为基本节拍） ---------------- */
#define LOOP_MS             10u         /* 主循环节拍：10ms 一圈 */
#define DHT_PERIOD_MS       2000u       /* DHT22 采样周期，手册要求 >= 2s */
#define BEEP_HALF_MS        100u        /* 蜂鸣器半周期：响 100ms、停 100ms */
#define STATE_REFRESH_MS    300u        /* 状态行刷新周期（软件 I2C 很慢，别刷太勤） */
#define ALARM_MASK_MS       5000u       /* 上电屏蔽 5s：MQ 预热期不误报 */
#define DEBOUNCE_CNT        3u          /* 连续 3 次（30ms）电平一致才认账 */

/* ---------------- 串口上报参数（发给 ESP32 客厅端） ---------------- */
#define ENV_PERIOD_MS       2000u       /* 环境数据上报周期，和 DHT22 采样同步 2s */

/* ---------------- 全局状态 ---------------- */
static uint32_t g_tick;                 /* 软件毫秒时钟，每圈 +10 */
static uint8_t  g_smoke;                /* 消抖后的烟雾状态：1 = 报警 */
static uint8_t  g_gas;                  /* 消抖后的燃气状态：1 = 报警 */
static uint8_t  g_alarm;                /* 综合报警 = 烟雾 || 燃气（屏蔽期内强制 0） */
static uint8_t  g_beep_on;              /* 蜂鸣器当前是否在响，用于节拍翻转 */

/* ----------------------------------------------------------------------------
 * 功能：把 value_x10（定点数，单位 0.1）写成 "25.6" / "-5.6" / "100.0"
 * 参数：dst = 输出缓冲（至少 8 字节）；x10 = 例：256 表示 25.6
 * 返回：写入的字符个数
 * 说明：不用 sprintf，也不碰浮点 —— 单片机里搞字符串最省事、
 *       最不会把 6KB 的浮点库拖进来的办法就是自己拆数。
 * --------------------------------------------------------------------------*/
static uint8_t FmtOneDecimal(char *dst, int16_t x10)
{
    uint16_t mag;                       /* 绝对值 */
    uint16_t whole;                     /* 整数部分 */
    uint8_t  frac;                      /* 十分位 */
    char     tmp[6];                    /* 整数部分倒序暂存，最多 5 位 */
    uint8_t  n;                         /* dst 已写长度 */
    uint8_t  t;                         /* tmp 里的位数 */

    n = 0u;
    t = 0u;

    /* 1. 处理符号，取绝对值。先转 int32 再取负，防止 -32768 溢出 */
    if (x10 < 0)
    {
        dst[n] = '-';
        n++;
        mag = (uint16_t)(-(int32_t)x10);
    }
    else
    {
        mag = (uint16_t)x10;
    }

    /* 2. 拆成整数部分和十分位 */
    whole = (uint16_t)(mag / 10u);
    frac  = (uint8_t)(mag % 10u);

    /* 3. 整数部分逐位取出来（得到的是倒序，所以要再倒回去） */
    do
    {
        tmp[t] = (char)('0' + (char)(whole % 10u));
        t++;
        whole = (uint16_t)(whole / 10u);
    } while ((whole != 0u) && (t < 5u));

    while (t > 0u)
    {
        t--;
        dst[n] = tmp[t];
        n++;
    }

    /* 4. 小数点 + 十分位 */
    dst[n] = '.';
    n++;
    dst[n] = (char)('0' + (char)frac);
    n++;
    dst[n] = '\0';

    return n;
}

/* ----------------------------------------------------------------------------
 * 功能：把厨房环境数据拼成一帧 "$ENV,温度,湿度,MQ2,MQ9*校验\r\n" 发给 ESP32
 * 参数：temp_x10 = 温度 ×10；humi_x10 = 湿度 ×10；
 *       smoke = 烟雾报警(0/1)；gas = 燃气报警(0/1)
 * 说明：帧格式固定为 ASCII 文本，ESP32 端按逗号拆字段 + 校验，简单可靠。
 *       温度可能为负，校验按字节异或，从 '$' 之后到 '*' 之前。
 * --------------------------------------------------------------------------*/
static void SendEnvFrame(int16_t temp_x10, int16_t humi_x10,
                         uint8_t smoke, uint8_t gas)
{
    char    buf[48];                    /* 足够容纳整帧 */
    uint8_t n;
    uint8_t i;
    uint8_t check;

    n = 0u;
    buf[n] = '$';  n++;                 /* 帧头 */
    buf[n] = 'E';  n++;
    buf[n] = 'N';  n++;
    buf[n] = 'V';  n++;
    buf[n] = ',';  n++;

    n = (uint8_t)(n + FmtOneDecimal(&buf[n], temp_x10));   /* 温度，可带负号 */
    buf[n] = ',';  n++;
    n = (uint8_t)(n + FmtOneDecimal(&buf[n], humi_x10));   /* 湿度 */
    buf[n] = ',';  n++;

    buf[n] = (char)('0' + (char)(smoke != 0u ? 1u : 0u));  n++;   /* MQ2 0/1 */
    buf[n] = ',';  n++;
    buf[n] = (char)('0' + (char)(gas   != 0u ? 1u : 0u));  n++;   /* MQ9 0/1 */

    /* 计算校验：从帧头 '$' 之后第一个字符，异或到最后一个数字 */
    check = 0u;
    for (i = 1u; i < n; i++)
    {
        check = (uint8_t)(check ^ (uint8_t)buf[i]);
    }

    buf[n] = '*';  n++;
    /* 校验和转成两个十六进制字符（0~F）。
     * 关键：不能用 '0' + n，因为 n >= 10 时 '0'+10 会得到 ':' 而不是 'A'，
     * ESP32 端 nibbleVal 只认 0-9/A-F，':;<=>?' 会被判非法导致整帧被丢弃。
     * 这里分两段：0~9 用 '0'+n，10~15 用 'A'+(n-10)。 */
    buf[n] = (char)((((check >> 4) & 0x0Fu) < 10u)
                    ? ('0' + ((check >> 4) & 0x0Fu))
                    : ('A' + (((check >> 4) & 0x0Fu) - 10u)));   /* 校验高 4 位 */
    n++;
    buf[n] = (char)(((check & 0x0Fu) < 10u)
                    ? ('0' + (check & 0x0Fu))
                    : ('A' + ((check & 0x0Fu) - 10u)));          /* 校验低 4 位 */
    n++;
    buf[n] = '\r'; n++;
    buf[n] = '\n'; n++;
    buf[n] = '\0';

    Serial_SendString(buf);             /* 一次性发出整帧 */
}

/* ----------------------------------------------------------------------------
 * 功能：拼一整行 16 字符再一次性写屏
 * 参数：row = 行号 1~4；str = 内容（超 16 字符自动截断，不足补空格）
 * 原因：OLED_ShowString 不会自动清旧字符。这一行原来写 "OK"、下一帧写
 *       "ALARM!"，不补空格就会残留成 "ALARM!K"。
 * --------------------------------------------------------------------------*/
static void ShowLine(uint8_t row, const char *str)
{
    char    buf[17];                    /* 16 字符 + 结束符 */
    uint8_t i;

    for (i = 0u; i < 16u; i++)
    {
        buf[i] = ' ';
    }
    buf[16] = '\0';

    for (i = 0u; (i < 16u) && (str[i] != '\0'); i++)
    {
        buf[i] = str[i];
    }

    OLED_ShowString(row, 1, buf);       /* 一次性写满 16 字符，无残影 */
}

/* ----------------------------------------------------------------------------
 * 功能：显示一行 "标签 + 数值 + 单位"，例：Temp: 25.6 C
 * 参数：row = 行号；label = 标签；x10 = 定点数；unit = 单位
 * 说明：整行 16 字符一次写，所以数值从 99.9 变成 9.9 也不会留残影。
 * --------------------------------------------------------------------------*/
static void ShowValue(uint8_t row, const char *label, int16_t x10, const char *unit)
{
    char    buf[17];
    uint8_t n;
    uint8_t i;

    for (i = 0u; i < 16u; i++)
    {
        buf[i] = ' ';
    }
    buf[16] = '\0';

    n = 0u;
    while ((label[n] != '\0') && (n < 16u))     /* 1. 拷标签 */
    {
        buf[n] = label[n];
        n++;
    }
    if (n < 15u)
    {
        buf[n] = ' ';
        n++;
    }
    n = (uint8_t)(n + FmtOneDecimal(&buf[n], x10));   /* 2. 拷数值 */
    if (n < 15u)
    {
        buf[n] = ' ';
        n++;
    }
    i = 0u;                                     /* 3. 拷单位 */
    while ((unit[i] != '\0') && (n < 16u))
    {
        buf[n] = unit[i];
        n++;
        i++;
    }

    OLED_ShowString(row, 1, buf);
}

/* ----------------------------------------------------------------------------
 * 功能：三取二消抖
 * 参数：raw = 本次读到的原始电平；cnt = 计数；stable = 已确认的稳定值
 * 说明：MQ 模块的 DO 在阈值附近会来回抖，直接读会让蜂鸣器"哒哒哒"乱响。
 *       连续 3 次（30ms）一致才更新，响应依然远快于人的感知。
 * --------------------------------------------------------------------------*/
static uint8_t Debounce(uint8_t raw, uint8_t *cnt, uint8_t *stable)
{
    if (raw == *stable)
    {
        *cnt = 0u;                      /* 和当前稳定值一致，计数清零 */
    }
    else
    {
        (*cnt)++;
        if (*cnt >= DEBOUNCE_CNT)       /* 连续 3 次都不一样，才认新值 */
        {
            *stable = raw;
            *cnt = 0u;
        }
    }
    return *stable;
}

/* ----------------------------------------------------------------------------
 * 主函数
 * --------------------------------------------------------------------------*/
int main(void)
{
    DHT22_Data   env;                   /* 本次读到的温湿度 */
    DHT22_Status status;                /* DHT22 读取结果 */
    uint32_t     last_dht;              /* 上次读 DHT22 的时刻 */
    uint32_t     last_beep;             /* 上次翻转蜂鸣器的时刻 */
    uint32_t     last_state;            /* 上次刷新状态行的时刻 */
    uint32_t     last_env;              /* 上次发送 $ENV 帧的时刻 */
    uint8_t      smoke_cnt = 0u;        /* 烟雾消抖计数 */
    uint8_t      gas_cnt   = 0u;        /* 燃气消抖计数 */
    uint8_t      smoke_stable = 0u;     /* 烟雾稳定值 */
    uint8_t      gas_stable   = 0u;     /* 燃气稳定值 */

    /* ---------- 1. 外设初始化（顺序不能乱：OLED 依赖 SysTick 延时） ---------- */
    /* 江协这版 Delay 用 SysTick 查询，没有 Delay_Init()，不要自己乱加调用 */

    OLED_Init();                        /* OLED 初始化（引脚见 OLED.c 顶部宏） */
    OLED_Clear();                       /* 清屏，避免上电显示随机点阵 */
    GPIO_Module_Init();                 /* PA0/PA1 上拉输入，PA3 推挽输出并置高 */
    DHT22_Init();                       /* PA2 上拉输入，总线空闲高电平 */
    Serial_Init();                      /* USART1 PA9 发送，9600，发给 ESP32 */

    /* ---------- 2. 开机固定 UI ---------- */
    ShowLine(1, "Temp: --.- C");
    ShowLine(2, "Humi: --.- %");
    ShowLine(3, "MQ2:OK  MQ9:OK");
    ShowLine(4, "Warming up...");

    g_tick    = 0u;
    g_smoke   = 0u;
    g_gas     = 0u;
    g_alarm   = 0u;
    g_beep_on = 0u;
    Beep_Off();                         /* 明确关闭蜂鸣器 */

    /* ---------- 3. 等 DHT22 上电稳定，读第一次 ---------- */
    Delay_ms(1000);                     /* 手册：上电后 1s 内不要通信 */
    status = DHT22_Read(&env);
    if (status == DHT22_OK)
    {
        ShowValue(1, "Temp:", env.temperature_x10, "C");
        ShowValue(2, "Humi:", env.humidity_x10, "%");
    }
    last_dht   = g_tick;
    last_beep  = g_tick;
    last_state = g_tick;
    last_env   = g_tick;

    /* ---------- 4. 主循环：永远不退出，但绝不阻塞 ---------- */
    while (1)
    {
        /* 4.1 采两路 DO 并消抖（每 10ms 一次，响应 <= 30ms） */
        g_smoke = Debounce(MQ2_IsAlarm(), &smoke_cnt, &smoke_stable);
        g_gas   = Debounce(MQ9_IsAlarm(), &gas_cnt,   &gas_stable);

        /* 4.2 综合报警判定：任一路为 0 就报警；上电前 5 秒强制不报 */
        if (g_tick < ALARM_MASK_MS)
        {
            g_alarm = 0u;
        }
        else
        {
            g_alarm = (uint8_t)((g_smoke != 0u) || (g_gas != 0u));
        }

        /* 4.3 蜂鸣器节拍器：100ms 响、100ms 停，用时间比较代替 Delay
         *     报警解除时把 g_beep_on 清零但不重置 last_beep，
         *     所以下次报警的差值已经超过半周期，会立刻响第一声 */
        if (g_alarm != 0u)
        {
            if ((uint32_t)(g_tick - last_beep) >= BEEP_HALF_MS)
            {
                last_beep = g_tick;
                if (g_beep_on == 0u)
                {
                    g_beep_on = 1u;
                    Beep_On();          /* 低电平响 */
                }
                else
                {
                    g_beep_on = 0u;
                    Beep_Off();         /* 高电平停 */
                }
            }
        }
        else
        {
            if (g_beep_on != 0u)        /* 报警解除，立刻停，不等节拍 */
            {
                g_beep_on = 0u;
            }
            Beep_Off();
        }

        /* 4.4 每 2 秒读一次 DHT22 */
        if ((uint32_t)(g_tick - last_dht) >= DHT_PERIOD_MS)
        {
            last_dht = g_tick;
            status = DHT22_Read(&env);
            if (status == DHT22_OK)
            {
                ShowValue(1, "Temp:", env.temperature_x10, "C");
                ShowValue(2, "Humi:", env.humidity_x10, "%");
            }
            else
            {
                /* 失败就显示 --.-，让人知道要去查线，而不是看一个假温度 */
                ShowLine(1, "Temp: --.- C");
                ShowLine(2, "Humi: --.- %");
            }
        }

        /* 4.4.5 每 2 秒发一次 $ENV 帧给 ESP32 客厅端
         *      温度读不到时发 -99.9（占位），ESP32 据此判断"传感器离线"，
         *      而不至于把上一次的旧温度当成当前值。 */
        if ((uint32_t)(g_tick - last_env) >= ENV_PERIOD_MS)
        {
            last_env = g_tick;
            if (status == DHT22_OK)
            {
                SendEnvFrame(env.temperature_x10, env.humidity_x10,
                             g_smoke, g_gas);
            }
            else
            {
                SendEnvFrame((int16_t)-999, (int16_t)-999, g_smoke, g_gas);
            }
        }

        /* 4.5 状态行刷新：每 300ms 刷一次
         *     （软件 I2C 写 32 个字符要几毫秒，不要每 10ms 刷屏） */
        if ((uint32_t)(g_tick - last_state) >= STATE_REFRESH_MS)
        {
            last_state = g_tick;

            if (g_tick < ALARM_MASK_MS)
            {
                ShowLine(3, "MQ2:--  MQ9:--");      /* 预热期不显示假状态 */
                ShowLine(4, "Warming up...");
            }
            else
            {
                /* 第 3 行：分通道显示，对应区域显示 ALARM! */
                if ((g_smoke != 0u) && (g_gas != 0u))
                {
                    ShowLine(3, "MQ2+MQ9 ALARM!");  /* 14 字符 */
                }
                else if (g_smoke != 0u)
                {
                    ShowLine(3, "MQ2:ALARM!");      /* 10 字符 */
                }
                else if (g_gas != 0u)
                {
                    ShowLine(3, "MQ9:ALARM!");      /* 10 字符 */
                }
                else
                {
                    ShowLine(3, "MQ2:OK  MQ9:OK");  /* 14 字符 */
                }

                /* 第 4 行：总体状态 */
                if (g_alarm != 0u)
                {
                    ShowLine(4, "ALARM! CHECK KIT");/* 16 字符，正好满行 */
                }
                else
                {
                    ShowLine(4, "State: Safe");
                }
            }
        }

        /* 4.6 节拍延时 + 软件时钟推进
         *     DHT22_Read 内部约 6ms 的协议等待没被计入 g_tick，
         *     每 2 秒慢 6ms（0.3%），对采样周期和蜂鸣器毫无影响。 */
        Delay_ms(LOOP_MS);
        g_tick += LOOP_MS;
    }
}
