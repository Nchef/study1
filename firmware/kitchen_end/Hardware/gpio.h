#ifndef __GPIO_H
#define __GPIO_H

#include "stm32f10x.h"

/* ============================================================================
 * 引脚分配（数字量版本）
 *   改硬件只改本文件的宏，.c 里不要出现裸引脚号
 *   MQ-2 DO  -> PA0  上拉输入，检测到烟雾时模块拉低
 *   MQ-9 DO  -> PA1  上拉输入，检测到燃气时模块拉低
 *   BEEP     -> PA3  推挽输出，低电平响
 *   注意：PA0/PA1 是 TTa 类引脚（3.3V 模拟输入脚），不是 5V 容忍脚。
 *         若 MQ 模块用 5V 供电，DO 高电平约 5V，必须串 10k+10k 分压后再进 PA0/PA1，
 *         分压后高电平 2.5V 仍大于 2.0V 输入高门限，逻辑完全不受影响。
 * ==========================================================================*/

/* ---------------- MQ-2 烟雾（数字量 DO） ---------------- */
#define MQ2_PORT            GPIOA
#define MQ2_PIN             GPIO_Pin_0
#define MQ2_CLK             RCC_APB2Periph_GPIOA
#define MQ2_ALARM_LEVEL     0u          /* DO 输出低电平 = 检测到烟雾 */

/* ---------------- MQ-9 燃气（数字量 DO） ---------------- */
#define MQ9_PORT            GPIOA
#define MQ9_PIN             GPIO_Pin_1
#define MQ9_CLK             RCC_APB2Periph_GPIOA
#define MQ9_ALARM_LEVEL     0u          /* DO 输出低电平 = 检测到燃气 */

/* ---------------- 有源蜂鸣器 ---------------- */
#define BEEP_PORT           GPIOA
#define BEEP_PIN            GPIO_Pin_3
#define BEEP_CLK            RCC_APB2Periph_GPIOA
#define BEEP_ON_LEVEL       0u          /* 低电平响 */
#define BEEP_OFF_LEVEL      1u          /* 高电平关 */

void GPIO_Module_Init(void);            /* 初始化 PA0/PA1/PA3 */
uint8_t MQ2_IsAlarm(void);              /* 1 = 有烟雾，0 = 正常 */
uint8_t MQ9_IsAlarm(void);              /* 1 = 有燃气，0 = 正常 */
void Beep_On(void);                     /* 蜂鸣器响 */
void Beep_Off(void);                    /* 蜂鸣器关 */

#endif /* __GPIO_H */
