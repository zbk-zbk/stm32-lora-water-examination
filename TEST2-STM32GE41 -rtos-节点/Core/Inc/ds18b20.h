#ifndef __DS18B20_H
#define __DS18B20_H  
#include "stm32g4xx_hal.h"
#include "FreeRTOS.h"
/* DS18B20 使用 PB14 单总线，读写前按需切换 GPIO 输入/输出方向。 */
#define DS18B20_IO_IN()  { \
    GPIO_InitTypeDef GPIO_InitStruct = {0}; \
    GPIO_InitStruct.Pin = GPIO_PIN_14; \
    GPIO_InitStruct.Mode = GPIO_MODE_INPUT; \
    GPIO_InitStruct.Pull = GPIO_PULLUP; \
    HAL_GPIO_Init(GPIOB, &GPIO_InitStruct); \
}

#define DS18B20_IO_OUT() { \
    GPIO_InitTypeDef GPIO_InitStruct = {0}; \
    GPIO_InitStruct.Pin = GPIO_PIN_14; \
    GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP; \
    GPIO_InitStruct.Pull = GPIO_PULLUP; \
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW; \
    HAL_GPIO_Init(GPIOB, &GPIO_InitStruct); \
}
#define DS18B20_DQ_OUT(x) HAL_GPIO_WritePin(GPIOB, GPIO_PIN_14, x) /* PB14 数据线输出 */
#define DS18B20_DQ_IN     HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_14)       /* PB14 数据线输入 */

extern short temperature;   /* 当前温度，单位 0.1 摄氏度 */
extern uint16_t tempMax;    /* 温度上限，单位 0.1 摄氏度 */
extern uint16_t tempMin;    /* 温度下限，单位 0.1 摄氏度 */
   	
uint8_t DS18B20_Init(void);            /* 初始化 DS18B20 */
short DS18B20_Get_Temp(void);          /* 读取温度，返回 0.1 摄氏度 */
void DS18B20_Start(void);              /* 启动温度转换 */
void DS18B20_Write_Byte(uint8_t dat);  /* 写入一个字节 */
uint8_t DS18B20_Read_Byte(void);       /* 读取一个字节 */
uint8_t DS18B20_Read_Bit(void);        /* 读取一位数据 */
uint8_t DS18B20_Check(void);           /* 检测传感器应答 */
void DS18B20_Rst(void);                /* 复位单总线 */
#endif















